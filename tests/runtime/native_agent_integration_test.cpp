#include "../../integration/mira/src/tool_alias_provider.hpp"
#include "../support/fake_desktop_environment.hpp"
#include "../support/ipc_io.hpp"
#include "runtime_bridge.hpp"
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <kairo/comm.hpp>
#include <kairo/executor.hpp>
#include <map>
#include <mira/json.hpp>
#include <mira/model_budget.hpp>
#include <mira/model_digest.hpp>
#include <mira/model_provider.hpp>
#include <mira/model_tool.hpp>
#include <mirage/integration/mira_environment_binding.hpp>
#include <mirage/integration/model_catalog.hpp>
#include <mirage/integration/model_layer.hpp>
#include <mirage/runtime/ipc/client.hpp>
#include <mirage/runtime/ipc/endpoint.hpp>
#include <mirage/runtime/ipc/framing.hpp>
#include <mirage/runtime/persistence/session_state.hpp>
#include <mirage/runtime/persistence/settings.hpp>
#include <mirage/runtime/persistence/store.hpp>
#include <mirage/runtime/runtime_service.hpp>
#include <mutex>
#include <poll.h>
#include <sys/stat.h>

// Fail the directory sync after rename, never the temporary file sync.
struct PendingSync {
    std::filesystem::path document;
    std::string message;
    std::shared_ptr<kairo::comm::PhaseGate> pause = {};
};
static std::atomic<std::shared_ptr<const PendingSync>> fail_directory_sync;
extern "C" int __real_fsync(int);
extern "C" int __wrap_fsync(int fd) {
    auto target = fail_directory_sync.load();
    struct stat info {};
    if (target && ::fstat(fd, &info) == 0 && S_ISDIR(info.st_mode)) {
        // A preceding terminal event may still be flushing the same directory.
        std::ifstream input(target->document);
        std::string body{std::istreambuf_iterator<char>{input}, {}};
        if (body.find(target->message) != std::string::npos &&
            fail_directory_sync.compare_exchange_strong(target, nullptr)) {
            if (target->pause) {
                (void)target->pause->advance_to(1);
                (void)target->pause->wait_for(2, std::chrono::seconds{5});
            }
            errno = EIO;
            return -1;
        }
    }
    return __real_fsync(fd);
}

namespace ipc = mirage::runtime::ipc;
namespace integration = mirage::integration;
namespace persistence = mirage::runtime::persistence;
using namespace std::chrono_literals;
class HarnessEnvironment final : public mirage::desktop::DesktopEnvironment {
  public:
    mirage::desktop::EnvironmentInfo info() const override { return {"harness", "test"}; }
};
class Provider final : public mira::IModelProvider {
  public:
    explicit Provider(const mira::ModelProfile &profile) : profile_(profile) {}
    std::atomic<bool> saw_adaptive{false}, saw_disabled{false};
    // MIRA-20261012-001 scripting: the next armed infer calls return a
    // network-stage ModelDeadlineExceeded error instead of a response.
    // deadline_post_write flags the trace as bytes-written, so the pinned
    // supervisor must refuse the automatic resend and the loop recovery
    // budget drives the resend instead.
    std::atomic_int deadline_failures{0};
    std::atomic_bool deadline_retryable{true}, deadline_post_write{false};
    const mira::ModelProfile &profile() const override { return profile_; }
    const mira::TransportTrace &last_trace() const override { return trace_; }
    mira::Result<mira::ModelResponse> infer(const mira::ModelRequest &request,
                                            const mira::OperationContext &context,
                                            const mira::ProviderInferOptions &options) override {
        std::string input_text;
        for (const auto &item : request.input)
            for (const auto &part : item.content)
                if (const auto *text = std::get_if<mira::TextPart>(&part))
                    input_text += text->text + "\n";
        wire.publish(std::move(input_text));
        const int number = ++calls;
        last_input_estimate.store(mira::estimate_input_tokens(request));
        // M9-03 deterministic failure mode: once armed with an absolute call
        // number, that call and every later one return an unrecoverable
        // provider error (retryable=false), so the pinned Continuous loop
        // settles Failed with "model call failed: ..." instead of draining a
        // turn budget that no longer exists.
        if (fail_on_call.load() > 0 && number >= fail_on_call.load()) {
            mira::Error failure;
            failure.code = mira::ErrorCode::Internal;
            failure.retryable = false;
            failure.safe_message = "scripted unrecoverable provider failure";
            return failure;
        }
        const std::string_view expected[] = {
            "retain_social_preference",   "retain_social_relationship", "recall_social_preference",
            "recall_social_relationship", "recall_social_neighbors",    "recall_shared_mentors"};
        only_social_tools.store(request.tools.size() == std::size(expected) &&
                                std::ranges::all_of(expected, [&](auto name) {
                                    return std::ranges::any_of(
                                        request.tools,
                                        [&](const auto &tool) { return tool.wire_name == name; });
                                }));
        last_output_tokens.store(request.generation.max_output_tokens.value_or(0));
        saw_high.store(request.generation.reasoning_effort == mira::ReasoningEffort::High);
        saw_adaptive.store(request.generation.thinking == mira::ThinkingMode::Adaptive);
        saw_disabled.store(request.generation.thinking == mira::ThinkingMode::Disabled);
        bool image = false;
        for (const auto &item : request.input)
            for (const auto &part : item.content) {
                if (const auto *screen = std::get_if<mira::ImagePart>(&part)) {
                    image = true;
                    (void)screen;
                }
            }
        saw_image.store(image);
        if (options.stream && options.preview_sink) {
            options.preview_sink(request.request_id, {});
            options.preview_sink(request.request_id, {"Mira 正在", 0, false});
            options.preview_sink(request.request_id, {"Mira 正在增量回复", 0, false});
        }
        while (hold.load() && !context.cancelled_or_expired(mira::Timestamp::now()))
            (void)::poll(nullptr, 0, 1);
        last_caller_cancelled.store(context.cancelled());
        if (hold.load() && !context.cancelled() && context.expired(mira::Timestamp::now())) {
            // Held until the whole-operation budget expired: the pinned
            // transport surfaces this as a non-retryable stage deadline
            // error, never as a cancelled terminal response, so the loop's
            // recovery budget must not be spent on it (MIRA-20261012-001).
            return mira::make_model_error(mira::ModelDomainCode::ModelDeadlineExceeded,
                                          "model call budget deadline exceeded", false,
                                          context.operation);
        }
        mira::ModelResponse reply;
        reply.contract_version = {1, 0};
        reply.request_id = request.request_id;
        reply.operation_id = request.operation_id;
        reply.profile_id = profile_.id;
        reply.requested_model = profile_.model_selector;
        if (report_usage.load()) {
            reply.usage.quality = usage_quality.load();
            if (!omit_input_usage.load())
                reply.usage.input_tokens =
                    zero_input_usage.load() ? 0 : static_cast<std::uint64_t>(number * 1234);
            reply.usage.output_tokens = 100;
        }
        reply.status = context.cancelled_or_expired(mira::Timestamp::now())
                           ? mira::ModelCompletionStatus::Cancelled
                           : mira::ModelCompletionStatus::Completed;
        if (throw_now.load())
            throw std::runtime_error("scripted failure");
        if (reply.status == mira::ModelCompletionStatus::Cancelled)
            return reply;
        trace_ = mira::TransportTrace{};
        if (deadline_failures.load() > 0 && deadline_failures.fetch_sub(1) > 0) {
            trace_.write_started = trace_.write_completed = deadline_post_write.load();
            return mira::make_model_error(mira::ModelDomainCode::ModelDeadlineExceeded,
                                          "exchange stage deadline exceeded",
                                          deadline_retryable.load(), std::nullopt);
        }
        if (large_thinking.load()) {
            for (int i = 0; i < 4; ++i)
                reply.output.emplace_back(
                    mira::ThinkingPart{std::string(20000, '\1'), "opaque-signature", false});
        } else
            reply.output.emplace_back(
                mira::ThinkingPart{"先核实请求，再执行必要的工具。", "opaque-signature", false});
        reply.output.emplace_back(mira::ThinkingPart{"redacted-secret-payload", "", true});
        if (bad_tool.load()) {
            mira::ToolCallOutput bad;
            bad.provider_call_id.value = "bad";
            bad.provider_name = "not_exposed";
            bad.arguments = mira::parse_json("{}").value();
            bad.arguments_digest = mira::canonical_json_digest(bad.arguments);
            reply.output.emplace_back(std::move(bad));
            return reply;
        }
        if ((number == 1 && tool_first.load()) || force_tool.exchange(false) ||
            always_tool.load() ||
            (remaining_tools.load() > 0 && remaining_tools.fetch_sub(1) > 0)) {
            for (const auto &tool : request.tools)
                if (tool.wire_name == "wait") {
                    mira::ToolCallOutput call;
                    call.provider_call_id.value = "call-" + std::to_string(number);
                    call.tool_id = tool.tool_id;
                    call.provider_name = tool.wire_name;
                    call.arguments = mira::JsonValue{mira::JsonValue::Object{
                        {"duration_ms",
                         mira::JsonValue{static_cast<std::int64_t>(wait_duration.load())}}}};
                    call.arguments_digest = mira::canonical_json_digest(call.arguments);
                    reply.output.emplace_back(std::move(call));
                    return reply;
                }
        }
        if (number > 1)
            for (const auto &item : request.input)
                if (std::any_of(item.content.begin(), item.content.end(), [](const auto &part) {
                        return std::holds_alternative<mira::ToolResultPart>(part);
                    }))
                    saw_tool_result.store(true);
        mira::MessageOutput message;
        mira::OutputTextPart text;
        text.text = old_reply.load() ? "旧末轮专属回复" : "Mira 已完成通用工具调用。";
        message.content.emplace_back(std::move(text));
        reply.output.emplace_back(std::move(message));
        return reply;
    }
    kairo::comm::LatestMailbox<std::string> wire{"test-model-wire"};
    mira::ModelProfile profile_;
    mira::TransportTrace trace_;
    std::atomic_int calls{0};
    std::atomic_bool only_social_tools{false};
    std::atomic<std::uint64_t> last_output_tokens{0};
    std::atomic_bool saw_high{false}, old_reply{false}, last_caller_cancelled{false};
    std::atomic_bool report_usage{true};
    std::atomic<mira::UsageQuality> usage_quality{mira::UsageQuality::ProviderReported};
    std::atomic_bool zero_input_usage{false}, omit_input_usage{false};
    std::atomic<std::uint64_t> last_input_estimate{0};
    std::atomic_int wait_duration{1}, remaining_tools{0};
    std::atomic_int fail_on_call{0}; // 0 = disabled; absolute provider call number
    std::atomic_bool force_tool{false}, large_thinking{false};
    std::atomic_bool hold{false}, tool_first{true}, saw_image{false}, saw_tool_result{false},
        throw_now{false}, always_tool{false}, bad_tool{false};
};
class AliasProbeProvider final : public mira::IModelProvider {
  public:
    explicit AliasProbeProvider(const mira::ModelProfile &profile) : profile_(profile) {}
    const mira::ModelProfile &profile() const override { return profile_; }
    mira::Result<mira::ModelResponse> infer(const mira::ModelRequest &request,
                                            const mira::OperationContext &,
                                            const mira::ProviderInferOptions &) override {
        ++calls;
        const auto window =
            std::find_if(request.tools.begin(), request.tools.end(), [](const auto &tool) {
                return tool.wire_name == "desktop.window.list" ||
                       tool.wire_name == "desktop_window_list";
            });
        const auto &tool = window == request.tools.end() ? request.tools.front() : *window;
        if (calls == 1)
            exposed = tool.wire_name;
        for (const auto &item : request.input)
            for (const auto &part : item.content)
                if (const auto *text = std::get_if<mira::TextPart>(&part); text && calls == 1)
                    first_text += text->text + "\n";
                else if (const auto *call = std::get_if<mira::ToolCallPart>(&part))
                    replay = call->wire_name;
                else if (std::holds_alternative<mira::ToolResultPart>(part))
                    saw_result = true;
        mira::ModelResponse response;
        response.request_id = request.request_id;
        response.operation_id = request.operation_id;
        response.profile_id = profile_.id;
        response.status = mira::ModelCompletionStatus::Completed;
        if (finish_after_call && calls > 1) {
            mira::MessageOutput message;
            message.content.emplace_back(
                mira::OutputTextPart{"Alias roundtrip complete.", std::nullopt});
            response.output.emplace_back(std::move(message));
            return response;
        }
        mira::ToolCallOutput call;
        call.provider_call_id.value = "alias-probe";
        call.tool_id = tool.tool_id;
        call.provider_name = exposed;
        call.arguments = mira::JsonValue{mira::JsonValue::Object{}};
        call.arguments_digest = mira::canonical_json_digest(call.arguments);
        response.output.emplace_back(std::move(call));
        return response;
    }
    mira::ModelProfile profile_;
    int calls = 0;
    bool finish_after_call = false;
    std::string exposed, replay, first_text;
    bool saw_result = false;
};
std::optional<ipc::DialogTurnEntry> wait_turn(ipc::IpcClient &client, const std::string &session,
                                              std::chrono::milliseconds call_budget = 2s,
                                              int history_limit = 40) {
    const auto end = std::chrono::steady_clock::now() + 8s;
    while (std::chrono::steady_clock::now() < end) {
        const auto response =
            client.call(ipc::ChatHistoryRequest{session, history_limit}, call_budget);
        if (response.ok)
            if (const auto *history = std::get_if<ipc::DialogHistory>(&response.payload))
                if (!history->turns.empty() && history->turns.back().status != "pending")
                    return history->turns.back();
        (void)::poll(nullptr, 0, 1);
    }
    return {};
}
// Reserve the store's exclusive temporary path without renaming a live state directory.
// A completed turn may still be finishing its durable save; wait for that file to leave.
bool reserve_save_blocker(const std::filesystem::path &path) {
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (std::chrono::steady_clock::now() < deadline) {
        std::error_code error;
        if (std::filesystem::create_directory(path, error))
            return true;
        (void)::poll(nullptr, 0, 1);
    }
    return false;
}
// Hold the primary connection's ACK past the actual UI deadline. The only
// follow-up allowed on the second connection is a body-free receipt lookup.
bool recover_chat_ack(const std::string &path, bool retained) {
    std::string diagnostic;
    auto listener = ipc::IpcListener::bind(path, diagnostic);
    if (!listener.valid())
        return false;
    mirage::native_ui::RuntimeBridge bridge([] {}, path);
    ipc::IpcStream peers[2];
    for (auto &peer : peers) {
        if (!mirage::testing::poll_fd(listener.handle(), POLLIN, 2s))
            return false;
        peer = listener.accept(diagnostic);
        if (!peer.valid())
            return false;
    }
    auto deadline = std::chrono::steady_clock::now() + 2s;
    while (!bridge.connected() && std::chrono::steady_clock::now() < deadline)
        (void)::poll(nullptr, 0, 1);
    const ipc::SessionChatRequest chat{"test-session", "private draft", "read_only"};
    if (!bridge.call(chat, "send", 7))
        return false;
    pollfd ready[] = {{static_cast<int>(peers[0].handle()), POLLIN, 0},
                      {static_cast<int>(peers[1].handle()), POLLIN, 0}};
    if (::poll(ready, 2, 2000) != 1)
        return false;
    const int primary = (ready[0].revents & POLLIN) ? 0 : 1;
    std::string pending, lookup;
    const auto sent =
        ipc::decode_request(mirage::testing::read_frame(peers[primary], pending, 2s).message);
    const auto *submission = std::get_if<ipc::SessionChatRequest>(&sent.body);
    if (!sent.ok || !submission || submission->message_id != chat.message_id)
        return false;
    auto &secondary = peers[1 - primary];
    const auto frame = mirage::testing::read_frame(secondary, lookup, 7s);
    const auto query = ipc::decode_request(frame.message);
    const auto *receipt = std::get_if<ipc::ChatReceiptRequest>(&query.body);
    if (!query.ok || !receipt || receipt->session_id != chat.session_id ||
        receipt->message_id != chat.message_id ||
        frame.message.find(chat.text) != std::string::npos)
        return false;
    ipc::Response response;
    response.id = query.id;
    response.ok = retained;
    if (retained)
        response.payload = ipc::DialogTurnAccepted{"original"};
    else
        response.error = {"not_found", "not retained"};
    if (!mirage::testing::write_all(secondary, ipc::make_frame(ipc::encode_response(response)), 2s))
        return false;
    deadline = std::chrono::steady_clock::now() + 2s;
    mirage::native_ui::RuntimeMessage message;
    while (std::chrono::steady_clock::now() < deadline) {
        if (bridge.receive(message) && message.tag == "send") {
            const auto *ack = std::get_if<ipc::DialogTurnAccepted>(&message.response.payload);
            return message.local_id == 7 && message.response.ok == retained &&
                   (retained ? ack && ack->turn_id == "original"
                             : message.response.error.code == "chat_ack_unknown");
        }
        (void)::poll(nullptr, 0, 1);
    }
    return false;
}

int main(int argc, char **argv) {
    if (argc == 2 && std::string(argv[1]) == "--probe-live") {
        auto read = [](const char *name) {
            const auto *v = std::getenv(name);
            return v ? std::string(v) : std::string{};
        };
        integration::ModelLayerConfig live;
        live.enabled = true;
        live.endpoint_origin = read("MIRAGE_PROBE_ORIGIN");
        live.api_prefix = read("MIRAGE_PROBE_PREFIX");
        live.model_selector = read("MIRAGE_PROBE_MODEL");
        live.dialect = read("MIRAGE_PROBE_DIALECT");
        live.credential_env = "MIRAGE_PROBE_KEY";
        live.request_deadline = 60s;
        kairo::Executor owner;
        kairo::ExecutorConfig limits;
        limits.min_threads = limits.max_threads = 4;
        limits.queue_capacity = 16;
        if (!owner.initialize(limits))
            return 1;
        integration::DialogCompletion result;
        {
            integration::ModelLayer model(owner, live);
            mira::OperationContext context;
            context.operation = mira::OperationId::generate();
            context.started_at = mira::Timestamp::now();
            context.deadline = std::chrono::steady_clock::now() + 60s;
            std::size_t updates = 0, largest = 0;
            bool before_terminal = false;
            result = model.complete_turn(
                mirage::integration::DesktopAccess::Full, read("MIRAGE_PROBE_PROMPT"), context,
                read("MIRAGE_PROBE_REASONING"), [&](const auto &, const auto &text, bool) {
                    if (!text.empty()) {
                        ++updates;
                        largest = std::max(largest, text.size());
                        before_terminal = true;
                    }
                });
            std::printf("stream_updates=%zu largest_snapshot=%zu delivered_before_return=%d\n",
                        updates, largest, before_terminal);
            model.shutdown();
        }
        owner.shutdown(true);
        std::printf("ok=%d steps=%lu tools=%lu\n", result.ok, result.model_steps,
                    result.tool_calls);
        std::printf("%s\n", result.ok ? result.reply_text.c_str() : result.error.c_str());
        return result.ok ? 0 : 1;
    }
    // M6-26: Messages is a real pinned dialect; composer options come from
    // explicit model capabilities rather than a settings-page enable switch.
    {
        integration::ModelLayerConfig config;
        config.enabled = true;
        config.model_selector = "fixture";
        config.endpoint_origin = "https://api.example.test";
        config.dialect = "anthropic.messages.v1";
        std::string error;
        MIRAGE_CHECK(config.valid(error));
        config.harness_deadline = 0ms;
        MIRAGE_CHECK(!config.valid(error));
        config.harness_deadline = 600001ms;
        MIRAGE_CHECK(!config.valid(error));
        config.harness_deadline = 10min;
        MIRAGE_CHECK(config.valid(error));
        config.supports_reasoning = true;
        MIRAGE_CHECK(config.valid(error));
        MIRAGE_CHECK(integration::reasoning_options(config.dialect, "MiniMax-M3").size() == 3);
        const auto flash =
            integration::reasoning_options(config.dialect, "MiniMax-M3.1-Flash-Preview");
        MIRAGE_CHECK(flash.size() == 6 && flash.back().value == "max");
        MIRAGE_CHECK(std::none_of(flash.begin(), flash.end(),
                                  [](const auto &option) { return option.value == "none"; }));
        MIRAGE_CHECK(integration::reasoning_options(config.dialect, "unknown", true).size() == 1);
        config.supports_reasoning = false;
        config.dialect = "unknown.messages";
        MIRAGE_CHECK(!config.valid(error));
    }
    // Exercise the production transport admission path, without any network
    // request or credentials. Provider fixtures do not start blocking workers.
    {
        kairo::Executor owner;
        kairo::ExecutorConfig limits;
        limits.min_threads = limits.max_threads = 2;
        MIRAGE_CHECK(owner.initialize(limits));
        integration::ModelLayerConfig live;
        live.enabled = true;
        live.endpoint_origin = "http://example.com";
        live.model_selector = "transport-lifecycle-fixture";
        {
            integration::ModelLayer active(owner, live);
            MIRAGE_CHECK(active.running());
            for (int i = 0; i < 3; ++i) {
                integration::ModelLayer replacement(owner, live);
                MIRAGE_CHECK(replacement.running());
                replacement.shutdown();
                MIRAGE_CHECK(!replacement.running() && active.running());
            }
            active.shutdown();
            MIRAGE_CHECK(!active.running());
        }
        owner.shutdown(true);
    }
    // M6-41: exercise ModelLayer's production selection and the real Mira
    // loop/registry boundary, including assistant replay and canonical UI records.
    {
        kairo::Executor owner;
        kairo::ExecutorConfig limits;
        limits.min_threads = limits.max_threads = 2;
        MIRAGE_CHECK(owner.initialize(limits));
        for (const auto &[dialect, origin, prefix, expected] :
             std::vector<std::tuple<std::string, std::string, std::string, std::string>>{
                 {"openai.chat-completions.v1", "https://huablog.org", "/v1",
                  "desktop_window_list"},
                 {"openai.chat-completions.v1", "https://other.example", "/custom",
                  "desktop_window_list"},
                 {"anthropic.messages.v1", "https://api.deepseek.com", "/anthropic",
                  "desktop_window_list"},
                 {"anthropic.messages.v1", "https://other.example", "/v1", "desktop_window_list"},
                 {"anthropic.messages.v1", "https://api.anthropic.com", "/v1",
                  "desktop_window_list"},
                 {"openai.responses.v1", "https://api.openai.com", "/v1", "desktop_window_list"},
                 {"openai.responses.v1", "https://huablog.org", "/v1", "desktop_window_list"}}) {
            integration::ModelLayerConfig layer_config;
            layer_config.enabled = true;
            layer_config.dialect = dialect;
            layer_config.endpoint_origin = origin;
            layer_config.api_prefix = prefix;
            layer_config.model_selector = "alias-fixture";
            std::shared_ptr<AliasProbeProvider> delegate;
            integration::ModelProviderOverride factory([&](const auto &profile) {
                delegate = std::make_shared<AliasProbeProvider>(profile);
                delegate->finish_after_call = true;
                return delegate;
            });
            integration::DesktopToolContext tools;
            tools.environment = std::make_shared<mirage::testing::FakeDesktopEnvironment>();
            tools.gate = [](const auto &, const auto &, const auto &) { return true; };
            integration::ModelLayer layer(owner, layer_config, &factory, tools);
            mira::OperationContext context;
            context.operation = mira::OperationId::generate();
            context.started_at = mira::Timestamp::now();
            context.deadline = std::chrono::steady_clock::now() + 5s;
            const auto result =
                owner
                    .submit_auto([&] {
                        const std::array<mirage::integration::DialogHistoryTurn, 1> history{
                            {{1, "Earlier literal desktop.window.list", "previous"}}};
                        return layer.complete_turn(mirage::integration::DesktopAccess::Full,
                                                   "User literal desktop.window.list", context, {},
                                                   {}, {}, {}, {}, {}, {}, history);
                    })
                    .get();
            MIRAGE_CHECK(result.ok && result.model_steps == 2 && result.tool_calls == 1);
            MIRAGE_CHECK(delegate->exposed == expected && delegate->replay == expected &&
                         delegate->saw_result);
            MIRAGE_CHECK(delegate->first_text.find("Earlier literal desktop.window.list") !=
                             std::string::npos &&
                         delegate->first_text.find("User literal desktop.window.list") !=
                             std::string::npos);
            const auto list_begin =
                delegate->first_text.find("Available tools for THIS turn (closed set):");
            MIRAGE_CHECK(list_begin != std::string::npos);
            if (list_begin != std::string::npos) {
                const auto list = delegate->first_text.substr(
                    list_begin, delegate->first_text.find('\n', list_begin) - list_begin);
                MIRAGE_CHECK(list.find("desktop_window_list") != std::string::npos &&
                             list.find("desktop.window.list") == std::string::npos);
            }
            MIRAGE_CHECK(
                std::any_of(result.parts.begin(), result.parts.end(), [](const auto &part) {
                    return part.kind == "tool" && part.name == "desktop.window.list" &&
                           part.status == "complete";
                }));
            layer.shutdown();
        }
        owner.shutdown(true);
    }
    mirage::testing::TempDir dir;
    MIRAGE_CHECK(recover_chat_ack((dir.root() / "ack.sock").string(), true));
    MIRAGE_CHECK(recover_chat_ack((dir.root() / "unknown.sock").string(), false));
    auto environment = std::make_shared<HarnessEnvironment>();
    auto binding = std::make_shared<integration::MiraEnvironmentBinding>(environment);
    std::shared_ptr<Provider> provider;
    mirage::runtime::ServiceConfig config;
    config.socket_path = (dir.root() / "service.sock").string();
    config.settings_directory = dir.root() / "settings";
    config.model.request_deadline = 1s;
    // Ceiling, not a timing assertion: the main fixture's budget paths (a
    // scripted 17-call provider failure, the held-turn busy probes) only need
    // the ceiling far above their own bounded work. 3s clipped them under
    // ASAN load; 10s keeps a bounded ceiling with sanitizer headroom
    // (dedicated timeout scenarios below configure their own shorter
    // deadlines).
    config.model.harness_deadline = 10s;
    config.model.max_output_tokens = 512;
    config.persist_recovery_state = false;
    config.persist_session_state = true;
    config.session_state_directory = dir.root() / "session-state";
    std::mutex key_mutex;
    std::map<std::string, std::string> keys;
    std::atomic_bool key_write_failure{false}, key_remove_failure{false};
    config.credential_write = [&](const std::string &reference, const std::string &value) {
        std::lock_guard lock(key_mutex);
        if ((key_write_failure.load() && !value.empty()) ||
            (key_remove_failure.load() && value.empty()))
            return mirage::runtime::CredentialWriteResult{false, "fixture keyring unavailable"};
        if (value.empty())
            keys.erase(reference);
        else
            keys[reference] = value;
        return mirage::runtime::CredentialWriteResult{true, {}};
    };
    config.model.credential_lookup =
        [&](const std::string &reference) -> std::optional<std::string> {
        std::lock_guard lock(key_mutex);
        const auto found = keys.find(reference);
        return found == keys.end() ? std::optional<std::string>{}
                                   : std::optional<std::string>{found->second};
    };

    persistence::LocalSettings initial;
    initial.read_roots = {"/example/read-only"};
    MIRAGE_CHECK(persistence::LocalStateStore(config.settings_directory, "service.json", 65536)
                     .save(persistence::encode_settings(initial))
                     .ok);
    config.model_provider_override = std::make_shared<integration::ModelProviderOverride>(
        [&provider](const mira::ModelProfile &profile) {
            provider = std::make_shared<Provider>(profile);
            return provider;
        });
    // Explicit manual GUI fixture; production binaries never expose this provider.
    if (argc == 2 && std::string(argv[1]) == "--serve-fixture") {
        config.socket_path = ipc::default_socket_path();
        config.model.enabled = true;
        config.model.model_selector = "UI-test-fixture";
        config.model.endpoint_origin = "https://fixture.example";
        config.model.request_deadline = 5s;
        mirage::runtime::RuntimeService fixture_service(config);
        if (!fixture_service.start(binding).ok)
            return 1;
        return fixture_service.run().clean ? 0 : 1;
    }
    // Whole-task expiry reaches the caller cancellation probe even when a
    // model call still has time. Shut down this owner before the main fixture.
    {
        auto deadline_config = config;
        deadline_config.socket_path = (dir.root() / "deadline.sock").string();
        deadline_config.persist_settings = deadline_config.persist_session_state = false;
        deadline_config.model.enabled = true;
        deadline_config.model.model_selector = "MiniMax-M3";
        deadline_config.model.dialect = "anthropic.messages.v1";
        deadline_config.model.endpoint_origin = "https://fixture.example";
        deadline_config.model.request_deadline = 1s;
        deadline_config.model.harness_deadline = 250ms;
        std::shared_ptr<Provider> deadline_provider;
        deadline_config.model_provider_override =
            std::make_shared<integration::ModelProviderOverride>([&](const auto &profile) {
                deadline_provider = std::make_shared<Provider>(profile);
                deadline_provider->hold.store(true);
                return deadline_provider;
            });
        mirage::runtime::RuntimeService deadline_service(deadline_config);
        MIRAGE_CHECK(deadline_service.start(binding).ok);
        ipc::IpcClient deadline_client(deadline_config.socket_path);
        const auto deadline_session =
            std::get<ipc::SessionList>(deadline_client.call(ipc::ListSessionsRequest{}, 2s).payload)
                .sessions.front()
                .id;
        MIRAGE_CHECK(
            deadline_client
                .call(ipc::SessionChatRequest{deadline_session, "整任务超时", "default"}, 2s)
                .ok);
        const auto expired = wait_turn(deadline_client, deadline_session);
        MIRAGE_CHECK(expired && expired->status == "failed" &&
                     expired->error.find("cancelled") != std::string::npos &&
                     deadline_provider->last_caller_cancelled.load());
        MIRAGE_CHECK(expired && expired->timings.inference.calls >= 1 &&
                     expired->timings.inference.duration_ms > 0);
        deadline_service.request_shutdown();
        MIRAGE_CHECK(deadline_service.run().clean);
    }
    // MIRA-20261012-001 regression harness: profile transport deadlines and
    // stage-deadline recovery semantics, isolated on a dedicated fixture
    // service. request_deadline sits above the 60s first-byte ceiling so the
    // profile clamp is observable (first_byte 60s, total 90s).
    {
        mirage::testing::TempDir recovery_dir;
        auto recovery_config = config;
        recovery_config.socket_path = (recovery_dir.root() / "recovery.sock").string();
        recovery_config.settings_directory = recovery_dir.root() / "settings";
        recovery_config.session_state_directory = recovery_dir.root() / "session-state";
        recovery_config.persist_settings = recovery_config.persist_session_state = false;
        recovery_config.model.enabled = true;
        recovery_config.model.model_selector = "deadline-recovery-fixture";
        recovery_config.model.dialect = "openai.responses.v1";
        recovery_config.model.endpoint_origin = "https://fixture.example";
        recovery_config.model.max_output_tokens = 512;
        recovery_config.model.request_deadline = 90s;
        recovery_config.model.harness_deadline = 30s;
        std::shared_ptr<Provider> recovery_provider;
        recovery_config.model_provider_override =
            std::make_shared<integration::ModelProviderOverride>(
                [&](const mira::ModelProfile &profile) {
                    recovery_provider = std::make_shared<Provider>(profile);
                    recovery_provider->tool_first.store(false);
                    return recovery_provider;
                });
        mirage::runtime::RuntimeService recovery_service(recovery_config);
        MIRAGE_CHECK(recovery_service.start(binding).ok);
        ipc::IpcClient recovery_client(recovery_config.socket_path);
        const auto recovery_open = recovery_client.call(ipc::OpenSessionRequest{}, 2s);
        MIRAGE_CHECK(recovery_open.ok);
        const std::string recovery_session =
            std::get<ipc::SessionOpened>(recovery_open.payload).session_id;
        // Profile deadlines: TLS and write stages widened to 20s/30s, total
        // tracking the request deadline, first_byte clamped by the 60s ceiling.
        MIRAGE_CHECK(
            recovery_provider &&
            recovery_provider->profile_.deadlines.tls == std::chrono::milliseconds{20'000} &&
            recovery_provider->profile_.deadlines.write == std::chrono::milliseconds{30'000} &&
            recovery_provider->profile_.deadlines.total == recovery_config.model.request_deadline &&
            recovery_provider->profile_.deadlines.first_byte ==
                std::min<std::chrono::milliseconds>(recovery_config.model.request_deadline, 60s) &&
            recovery_provider->profile_.deadlines.first_byte == std::chrono::milliseconds{60'000});
        // One retryable stage-deadline failure is resent by the pinned
        // supervisor's pre-write table; the turn completes on the retry
        // instead of dying on the first stall.
        recovery_provider->deadline_failures.store(1);
        recovery_provider->deadline_retryable.store(true);
        const auto retry_base = recovery_provider->calls.load();
        MIRAGE_CHECK(
            recovery_client
                .call(ipc::SessionChatRequest{recovery_session, "可重试阶段超时", "default"}, 2s)
                .ok);
        const auto retried = wait_turn(recovery_client, recovery_session);
        MIRAGE_CHECK(retried && retried->status == "ok" &&
                     retried->reply_text == "Mira 已完成通用工具调用。" &&
                     recovery_provider->calls.load() - retry_base == 2);
        // A non-retryable stage deadline still fails the turn immediately on
        // the first failure, with the provider's safe message surfaced.
        recovery_provider->deadline_failures.store(1);
        recovery_provider->deadline_retryable.store(false);
        const auto fatal_base = recovery_provider->calls.load();
        MIRAGE_CHECK(
            recovery_client
                .call(ipc::SessionChatRequest{recovery_session, "不可重试阶段超时", "default"}, 2s)
                .ok);
        const auto fatal = wait_turn(recovery_client, recovery_session);
        MIRAGE_CHECK(fatal && fatal->status == "failed" &&
                     fatal->error.find("exchange stage deadline exceeded") != std::string::npos &&
                     recovery_provider->calls.load() - fatal_base == 1);
        MIRAGE_CHECK(fatal && fatal->timings.inference.calls == 1);
        // The pinned circuit breaker counts consecutive provider failures
        // across turns; settle one clean turn so the post-write cases below
        // start from a circuit that still admits requests.
        const auto settle_base = recovery_provider->calls.load();
        MIRAGE_CHECK(
            recovery_client
                .call(ipc::SessionChatRequest{recovery_session, "恢复前清零", "default"}, 2s)
                .ok);
        const auto settled = wait_turn(recovery_client, recovery_session);
        MIRAGE_CHECK(settled && settled->status == "ok" &&
                     recovery_provider->calls.load() - settle_base == 1);
        // Bytes already written: the supervisor refuses an automatic resend,
        // so the loop's bounded recovery budget drives the resend. Two
        // post-write stage stalls recover; the third completion answers.
        recovery_provider->deadline_failures.store(2);
        recovery_provider->deadline_retryable.store(true);
        recovery_provider->deadline_post_write.store(true);
        const auto recover_base = recovery_provider->calls.load();
        MIRAGE_CHECK(
            recovery_client
                .call(ipc::SessionChatRequest{recovery_session, "恢复预算内重试", "default"}, 2s)
                .ok);
        const auto recovered_turn = wait_turn(recovery_client, recovery_session);
        MIRAGE_CHECK(recovered_turn && recovered_turn->status == "ok" &&
                     recovery_provider->calls.load() - recover_base == 3);
        // The recovery budget is bounded: the third post-write deadline
        // failure (budget 2) fails the turn after exactly two recoveries.
        recovery_provider->deadline_failures.store(3);
        const auto exhausted_base = recovery_provider->calls.load();
        MIRAGE_CHECK(
            recovery_client
                .call(ipc::SessionChatRequest{recovery_session, "恢复预算耗尽", "default"}, 2s)
                .ok);
        const auto exhausted = wait_turn(recovery_client, recovery_session);
        MIRAGE_CHECK(exhausted && exhausted->status == "failed" &&
                     exhausted->error.find("exchange stage deadline exceeded") !=
                         std::string::npos &&
                     recovery_provider->calls.load() - exhausted_base == 3);
        recovery_provider->deadline_post_write.store(false);
        recovery_service.request_shutdown();
        MIRAGE_CHECK(recovery_service.run().clean);
    }
    mirage::runtime::RuntimeService service(config);
    MIRAGE_CHECK(service.start(binding).ok);
    ipc::IpcClient client(config.socket_path);
    const auto first_sessions = client.call(ipc::ListSessionsRequest{}, 2s);
    const auto primary_session =
        std::get<ipc::SessionList>(first_sessions.payload).sessions.front().id;
    persistence::LocalSettings settings;
    settings.model = persistence::ModelSettings{
        true,  "openai.responses.v1", "Agent fixture",  "https://fixture.example",
        "/v1", "test-model",          "MIRAGE_API_KEY", 32768};
    const auto serialized = persistence::encode_settings(settings);
    MIRAGE_CHECK(persistence::decode_settings(serialized).settings.model->context_window_tokens ==
                 32768);
    MIRAGE_CHECK(
        !persistence::decode_settings(R"({"schema":1,"model":{"context_window_tokens":-1}})").ok);
    MIRAGE_CHECK(
        !persistence::decode_settings(R"({"schema":1,"model":{"context_window_tokens":2000001}})")
             .ok);
    MIRAGE_CHECK(
        !persistence::decode_settings(R"({"schema":1,"model":{"context_window_tokens":"32768"}})")
             .ok);
    MIRAGE_CHECK(
        !ipc::decode_request(
             R"({"v":1,"id":9,"op":"session.chat","session_id":"session","text":"goal","agent":true})")
             .ok);
    const auto restricted = ipc::decode_request(
        R"({"v":1,"id":9,"op":"session.chat","session_id":"session","text":"goal","message_id":"abcdabcdabcdabcdabcdabcdabcdabcd"})");
    MIRAGE_CHECK(restricted.ok &&
                 std::get<ipc::SessionChatRequest>(restricted.body).access == "chat_only");
    const auto roundtrip = ipc::decode_request(
        ipc::encode_request(9, ipc::SessionChatRequest{"session", "goal", "default"}));
    MIRAGE_CHECK(roundtrip.ok &&
                 std::get<ipc::SessionChatRequest>(roundtrip.body).access == "default");
    auto set = client.call(ipc::SetModelRequest{serialized}, 2s);
    MIRAGE_CHECK(set.ok && std::holds_alternative<ipc::ModelConfiguration>(set.payload));
    initial.model = settings.model;
    initial.model->api_key_configured = true;
    const auto expected_saved = persistence::encode_settings(initial);
    const auto loaded =
        persistence::LocalStateStore(config.settings_directory, "service.json", 65536).load();
    MIRAGE_CHECK(loaded.status == persistence::LoadStatus::Loaded && loaded.body == expected_saved);
    auto invalid = settings;
    invalid.model->dialect = "invalid";
    MIRAGE_CHECK(!client.call(ipc::SetModelRequest{persistence::encode_settings(invalid)}, 2s).ok);
    invalid = settings;
    invalid.model->credential_env = "secret with spaces";
    MIRAGE_CHECK(!client.call(ipc::SetModelRequest{persistence::encode_settings(invalid)}, 2s).ok);
    invalid = settings;
    invalid.model->endpoint_origin = "https://fixture.example/v1";
    MIRAGE_CHECK(!client.call(ipc::SetModelRequest{persistence::encode_settings(invalid)}, 2s).ok);
    MIRAGE_CHECK(persistence::LocalStateStore(config.settings_directory, "service.json", 65536)
                     .load()
                     .body == expected_saved);
    auto opened = client.call(ipc::OpenSessionRequest{}, 2s);
    MIRAGE_CHECK(opened.ok);
    const std::string session = std::get<ipc::SessionOpened>(opened.payload).session_id;
    MIRAGE_CHECK(client.call(ipc::SessionChatRequest{session, "解释一个概念", "default"}, 2s).ok);
    auto turn = wait_turn(client, session);
    MIRAGE_CHECK(turn && turn->status == "ok");
    if (turn) {
        MIRAGE_CHECK(turn->reply_text == "Mira 已完成通用工具调用。");
        MIRAGE_CHECK(turn->parts.size() == 4 && turn->parts[0].kind == "thinking" &&
                     turn->parts[1].kind == "tool" && turn->parts[2].kind == "thinking");
        MIRAGE_CHECK(turn->parts.back().id == mirage::conversation::terminal_reply_id);
        MIRAGE_CHECK(turn->parts[1].name == "wait" && turn->parts[1].status == "complete" &&
                     turn->parts[1].input.find("duration_ms") != std::string::npos &&
                     !turn->parts[1].output.empty() && turn->process_sequence >= 4);
        MIRAGE_CHECK(mirage::conversation::encode_parts(turn->parts).find("opaque-signature") ==
                     std::string::npos);
        MIRAGE_CHECK(mirage::conversation::encode_parts(turn->parts).find("redacted-secret") ==
                     std::string::npos);
    }
    MIRAGE_CHECK(provider->calls.load() == 2 && !provider->saw_image.load() &&
                 provider->saw_tool_result.load());
    MIRAGE_CHECK(provider->profile_.capabilities.limits.max_context_tokens == 32768);
    // MIRA-20261012-001: the widened TLS/write stage deadlines ride every
    // applied configuration; total tracks the request deadline and first_byte
    // stays its minimum with the 60s ceiling (1s request deadline here).
    MIRAGE_CHECK(provider->profile_.deadlines.total == config.model.request_deadline &&
                 provider->profile_.deadlines.first_byte ==
                     std::min<std::chrono::milliseconds>(config.model.request_deadline, 60s) &&
                 provider->profile_.deadlines.tls == std::chrono::milliseconds{20'000} &&
                 provider->profile_.deadlines.write == std::chrono::milliseconds{30'000});
    MIRAGE_CHECK(turn && turn->context_usage && turn->context_usage->input_tokens == 2468 &&
                 !turn->context_usage->estimated);
    MIRAGE_CHECK(turn && turn->context_usage && turn->context_usage->window_tokens == 32768);
    if (turn) {
        ipc::ChatTurnUpdatedEvent update;
        update.session_id = session;
        update.turn_id = turn->turn_id;
        update.status = "ok";
        update.user_text = turn->user_text;
        update.reply_text = turn->reply_text;
        update.has_reply = true;
        update.sequence = turn->sequence;
        update.context_usage = turn->context_usage;
        update.parts = turn->parts;
        update.process_sequence = turn->process_sequence;
        ipc::Event envelope;
        envelope.seq = 1;
        envelope.payload = update;
        const auto json = ipc::encode_event(envelope);
        const auto decoded = ipc::decode_event(json);
        MIRAGE_CHECK(decoded.ok &&
                     std::get<ipc::ChatTurnUpdatedEvent>(decoded.event.payload).parts ==
                         turn->parts);
        MIRAGE_CHECK(decoded.ok && std::get<ipc::ChatTurnUpdatedEvent>(decoded.event.payload)
                                           .context_usage->input_tokens == 2468);
        auto corrupt = json;
        const auto at = corrupt.find("\"input_tokens\":2468");
        MIRAGE_CHECK(at != std::string::npos);
        if (at != std::string::npos) {
            corrupt.replace(at, std::string("\"input_tokens\":2468").size(), "\"input_tokens\":-1");
            MIRAGE_CHECK(!ipc::decode_event(corrupt).ok);
        }
        update.context_usage.reset();
        envelope.payload = update;
        MIRAGE_CHECK(ipc::decode_event(ipc::encode_event(envelope)).ok);
    }
    provider->old_reply.store(true);
    provider->report_usage.store(false);
    MIRAGE_CHECK(client.call(ipc::SessionChatRequest{session, "缺失Token用量", "default"}, 2s).ok);
    const auto missing_usage = wait_turn(client, session);
    MIRAGE_CHECK(missing_usage && missing_usage->status == "ok" && missing_usage->context_usage &&
                 missing_usage->context_usage->estimated &&
                 missing_usage->context_usage->input_tokens ==
                     provider->last_input_estimate.load() &&
                 missing_usage->context_usage->input_tokens > 0);
    // DEC-039: replace the last settled pair, preserving earlier context.
    provider->old_reply.store(false);
    const auto obsolete = missing_usage->turn_id;
    const auto invalid_replacement = client.call(
        ipc::SessionChatRequest{session, "不会入库", "read_only", "", "not-the-latest"}, 2s);
    MIRAGE_CHECK(!invalid_replacement.ok && invalid_replacement.error.code == "invalid_state");
    const auto unchanged = client.call(ipc::ChatHistoryRequest{session, 40}, 2s);
    MIRAGE_CHECK(std::get<ipc::DialogHistory>(unchanged.payload).turns.back().turn_id == obsolete);
    const ipc::SessionChatRequest revision{session, "修改后的输入", "read_only", "", obsolete};
    const auto replacement = client.call(revision, 2s);
    MIRAGE_CHECK(replacement.ok &&
                 std::get<ipc::DialogTurnAccepted>(replacement.payload).replaces_turn_id ==
                     obsolete);
    auto replaced = wait_turn(client, session);
    MIRAGE_CHECK(replaced && replaced->status == "ok" && replaced->turn_id != obsolete);
    const auto retry = client.call(revision, 2s);
    MIRAGE_CHECK(retry.ok &&
                 std::get<ipc::DialogTurnAccepted>(retry.payload).turn_id == replaced->turn_id &&
                 std::get<ipc::DialogTurnAccepted>(retry.payload).replaces_turn_id == obsolete);
    for (auto field :
         {&ipc::SessionChatRequest::text, &ipc::SessionChatRequest::access,
          &ipc::SessionChatRequest::reasoning, &ipc::SessionChatRequest::replace_turn_id}) {
        auto conflict = revision;
        conflict.*field = field == &ipc::SessionChatRequest::access ? "default" : "high";
        const auto rejected = client.call(conflict, 2s);
        MIRAGE_CHECK(!rejected.ok && rejected.error.code == "invalid_argument" &&
                     rejected.error.message == "chat message identity conflict");
    }
    std::string wire;
    MIRAGE_CHECK(provider->wire.try_load(wire));
    MIRAGE_CHECK(wire.find("修改后的输入") != std::string::npos &&
                 wire.find("缺失Token用量") == std::string::npos &&
                 wire.find("旧末轮专属回复") == std::string::npos &&
                 wire.find("解释一个概念") != std::string::npos);
    const auto replacement_history = client.call(ipc::ChatHistoryRequest{session, 40}, 2s);
    MIRAGE_CHECK(std::get<ipc::DialogHistory>(replacement_history.payload).turns.size() == 2);
    MIRAGE_CHECK(
        !client.call(ipc::SessionChatRequest{session, "过期编辑", "default", "", obsolete}, 2s).ok);
    // Fail persistence before acknowledgement: old context remains intact.
    const auto save_blocker =
        config.session_state_directory /
        ("session-state.json.tmp." + std::to_string(static_cast<long>(::getpid())));
    const auto admission_blocker =
        config.session_state_directory / "sessions" /
        (session + ".json.tmp." + std::to_string(static_cast<long>(::getpid())));
    const bool replacement_blocked = reserve_save_blocker(admission_blocker);
    MIRAGE_CHECK(replacement_blocked);
    if (!replacement_blocked)
        return mirage::testing::finish("native_agent_integration_test");
    const auto before_refusal = provider->calls.load();
    const auto persist_refused = client.call(
        ipc::SessionChatRequest{session, "不应替换", "read_only", "", replaced->turn_id}, 2s);
    MIRAGE_CHECK(!persist_refused.ok && persist_refused.error.code == "unavailable");
    const ipc::SessionChatRequest blocked_append{session, "不应追加", "read_only"};
    const auto append_refused = client.call(blocked_append, 2s);
    MIRAGE_CHECK(
        client.call(ipc::ChatReceiptRequest{session, blocked_append.message_id}, 2s).error.code ==
        "not_found");
    MIRAGE_CHECK(!append_refused.ok && append_refused.error.code == "unavailable");
    MIRAGE_CHECK(std::filesystem::remove(admission_blocker));
    MIRAGE_CHECK(provider->calls.load() == before_refusal);
    const auto after_failure = client.call(ipc::ChatHistoryRequest{session, 40}, 2s);
    MIRAGE_CHECK(std::get<ipc::DialogHistory>(after_failure.payload).turns.back().turn_id ==
                 replaced->turn_id);
    // Replacing a turn cannot restore an active or superseded task.
    provider->hold.store(true);
    const auto active_revision = client.call(
        ipc::SessionChatRequest{session, "活动修改", "read_only", "", replaced->turn_id}, 2s);
    MIRAGE_CHECK(active_revision.ok);
    MIRAGE_CHECK(
        client.call(ipc::ChatReceiptRequest{session, revision.message_id}, 2s).error.code ==
        "not_found");
    const auto pending_disk = persistence::SessionStateStore(config.session_state_directory).load();
    const auto pending_session =
        std::find_if(pending_disk.state.sessions.begin(), pending_disk.state.sessions.end(),
                     [&](const auto &stored) { return stored.id == session; });
    MIRAGE_CHECK(pending_disk.ok && pending_session != pending_disk.state.sessions.end());
    if (pending_session != pending_disk.state.sessions.end() && active_revision.ok) {
        const auto &turns = pending_session->chat_turns;
        MIRAGE_CHECK(turns.size() == 2 &&
                     turns.back().turn_id ==
                         std::get<ipc::DialogTurnAccepted>(active_revision.payload).turn_id &&
                     turns.back().user_text == "活动修改" && turns.back().status == "failed" &&
                     turns.back().sequence == replaced->sequence + 1 && turns.back().parts.empty());
    }
    MIRAGE_CHECK(
        !client
             .call(ipc::SessionChatRequest{session, "并发修改", "read_only", "", replaced->turn_id},
                   2s)
             .ok);
    MIRAGE_CHECK(client.call(ipc::CancelChatRequest{session}, 2s).ok);
    MIRAGE_CHECK(wait_turn(client, session)->status == "failed");
    provider->hold.store(false);
    provider->report_usage.store(true);
    // The published input is already visible. Retain one failed receipt, even
    // if the caller retries the same message after a storage error.
    const auto before_uncertain = provider->calls.load();
    const ipc::SessionChatRequest uncertain{session, "核对收件状态", "read_only"};
    fail_directory_sync.store(std::make_shared<const PendingSync>(
        config.session_state_directory / "sessions" / (session + ".json"), uncertain.message_id));
    const auto lost_sync = client.call(uncertain, 2s);
    MIRAGE_CHECK(!lost_sync.ok && lost_sync.error.code == "unavailable" &&
                 !fail_directory_sync.load());
    const auto retained_receipt =
        client.call(ipc::ChatReceiptRequest{session, uncertain.message_id}, 2s);
    const auto retained_retry = client.call(uncertain, 2s);
    const auto retained_turn = wait_turn(client, session);
    MIRAGE_CHECK(retained_receipt.ok && retained_retry.ok && retained_turn &&
                 retained_turn->status == "failed" &&
                 retained_turn->error.find("reconciliation") != std::string::npos &&
                 std::get<ipc::DialogTurnAccepted>(retained_receipt.payload).turn_id ==
                     retained_turn->turn_id &&
                 std::get<ipc::DialogTurnAccepted>(retained_retry.payload).turn_id ==
                     retained_turn->turn_id &&
                 provider->calls.load() == before_uncertain);
    const auto retained_state =
        persistence::SessionStateStore(config.session_state_directory).load();
    MIRAGE_CHECK(retained_state.ok && retained_turn &&
                 std::any_of(retained_state.state.sessions.begin(),
                             retained_state.state.sessions.end(), [&](const auto &entry) {
                                 return entry.id == session && !entry.chat_turns.empty() &&
                                        entry.chat_turns.back().turn_id == retained_turn->turn_id &&
                                        entry.chat_turns.back().status == "failed";
                             }));
    // Fail only the terminal save, after admission and a real wait tool call.
    for (const bool after_rename : {false, true}) {
        provider->hold.store(true);
        provider->force_tool.store(true);
        const auto before = provider->calls.load();
        const ipc::SessionChatRequest request{session, "核对工具结果", "default"};
        const auto ack = client.call(request, 2s);
        MIRAGE_CHECK(ack.ok);
        const auto gate = std::make_shared<kairo::comm::PhaseGate>("terminal-sync");
        if (after_rename) {
            fail_directory_sync.store(std::make_shared<const PendingSync>(
                config.session_state_directory / "sessions" / (session + ".json"),
                request.message_id, gate));
        } else {
            MIRAGE_CHECK(reserve_save_blocker(admission_blocker));
        }
        provider->hold.store(false);
        if (after_rename) {
            MIRAGE_CHECK(gate->wait_for(1, 3s));
            const auto snapshot = client.call(ipc::ChatHistoryRequest{session, 1}, 2s);
            MIRAGE_CHECK(snapshot.ok &&
                         std::get<ipc::DialogHistory>(snapshot.payload).turns.back().status ==
                             "pending");
            const auto late_cancel = client.call(ipc::CancelChatRequest{session}, 2s);
            MIRAGE_CHECK(!late_cancel.ok && late_cancel.error.code == "invalid_state");
            const auto receipt =
                client.call(ipc::ChatReceiptRequest{session, request.message_id}, 2s);
            MIRAGE_CHECK(ack.ok && receipt.ok &&
                         std::get<ipc::DialogTurnAccepted>(receipt.payload).turn_id ==
                             std::get<ipc::DialogTurnAccepted>(ack.payload).turn_id);
            (void)gate->advance_to(2);
        }
        const auto result = wait_turn(client, session);
        MIRAGE_CHECK(result && result->status == "failed" && result->reply_text.empty() &&
                     result->error.find("verify") != std::string::npos);
        if (!after_rename)
            MIRAGE_CHECK(std::filesystem::remove(admission_blocker));
        const auto terminal_retry = client.call(request, 2s);
        MIRAGE_CHECK(ack.ok && terminal_retry.ok && result &&
                     std::get<ipc::DialogTurnAccepted>(ack.payload).turn_id == result->turn_id &&
                     std::get<ipc::DialogTurnAccepted>(terminal_retry.payload).turn_id ==
                         result->turn_id &&
                     provider->calls.load() == before + 2);
    }
    provider->bad_tool.store(true);
    MIRAGE_CHECK(client.call(ipc::SessionChatRequest{session, "非法提案", "default"}, 2s).ok);
    turn = wait_turn(client, session);
    MIRAGE_CHECK(turn && turn->status == "failed");
    // DEC-043 unified aliasing: an undeclared returned tool name is rejected
    // at the adapter boundary as a non-retryable protocol error, so the turn
    // fails without ever forming an executable proposal or tool part.
    MIRAGE_CHECK(turn && turn->error.find("未声明的工具名称") != std::string::npos &&
                 std::none_of(turn->parts.begin(), turn->parts.end(),
                              [](const auto &part) { return part.kind == "tool"; }));
    provider->bad_tool.store(false);
    provider->hold.store(true);
    MIRAGE_CHECK(client.call(ipc::SessionChatRequest{session, "等待停止", "default"}, 2s).ok);
    const auto busy = client.call(ipc::SetModelRequest{serialized}, 2s);
    MIRAGE_CHECK(!busy.ok && busy.error.code == "invalid_state");
    const auto active_delete = client.call(ipc::DeleteSessionRequest{session}, 2s);
    MIRAGE_CHECK(!active_delete.ok && active_delete.error.code == "invalid_state");
    MIRAGE_CHECK(client.call(ipc::CancelChatRequest{session}, 2s).ok);
    turn = wait_turn(client, session);
    MIRAGE_CHECK(turn && turn->status == "failed");
    provider->hold.store(false);
    provider->throw_now.store(true);
    MIRAGE_CHECK(client.call(ipc::SessionChatRequest{session, "错误路径", "default"}, 2s).ok);
    turn = wait_turn(client, session);
    MIRAGE_CHECK(turn && turn->status == "failed");
    provider->throw_now.store(false);
    // The failure scenarios above (adapter-rejected proposals, cancelled
    // in-flight calls) can trip the pinned gateway's provider circuit with
    // three consecutive failures. The pinned ProviderCircuit never leaves
    // OpenCircuit on a timer - the configured cooldown is not implemented
    // (MIRA-20261012-002) - so the only recovery is a fresh ModelLayer:
    // re-apply the model settings, which rebuilds the layer and its gateway
    // with clean circuits (the override factory rebinds `provider`). The
    // bounded probe loop still re-checks admission so the budget and
    // per-call scenarios below start from a closed circuit regardless of
    // sanitizer-load timing.
    MIRAGE_CHECK(client.call(ipc::SetModelRequest{serialized}, 2s).ok);
    provider->tool_first.store(false);
    for (int probe = 0; probe < 30; ++probe) {
        if (probe)
            (void)::poll(nullptr, 0, 1000);
        MIRAGE_CHECK(client.call(ipc::SessionChatRequest{session, "熔断探针", "default"}, 2s).ok);
        const auto probe_turn = wait_turn(client, session);
        std::cerr << "circuit probe " << probe << ": "
                  << (probe_turn ? probe_turn->status : std::string("none"))
                  << (probe_turn && probe_turn->status != "ok"
                          ? " error='" + probe_turn->error + "'"
                          : "")
                  << "\n";
        if (probe_turn && probe_turn->status == "ok")
            break;
    }
    // M9-03: Continuous mode never drains a turn budget, so the budget path
    // is bounded by a deterministic provider failure instead: 16 always-tool
    // rounds execute (past the retired 16-turn finite cap), then call 17
    // returns an unrecoverable error and the turn fails with the pinned
    // "model call failed" summary.
    provider->always_tool.store(true);
    provider->fail_on_call.store(provider->calls.load() + 17);
    const auto before_budget = provider->calls.load();
    MIRAGE_CHECK(client.call(ipc::SessionChatRequest{session, "预算路径", "default"}, 2s).ok);
    turn = wait_turn(client, session);
    if (!turn || turn->status != "failed" ||
        turn->error.find("model call failed") == std::string::npos)
        std::cerr << "budget-path diagnostic: status="
                  << (turn ? turn->status : std::string("missing"))
                  << " error=" << (turn ? turn->error : std::string("-"))
                  << " calls=" << (provider->calls.load() - before_budget) << "\n";
    MIRAGE_CHECK(turn && turn->status == "failed" &&
                 turn->error.find("model call failed") != std::string::npos);
    MIRAGE_CHECK(provider->calls.load() - before_budget == 17);
    provider->always_tool.store(false);
    provider->fail_on_call.store(0);
    provider->hold.store(true);
    const auto per_call_started = std::chrono::steady_clock::now();
    const auto per_call_count = provider->calls.load();
    MIRAGE_CHECK(
        client.call(ipc::SessionChatRequest{session, "单次模型超时路径", "default"}, 2s).ok);
    turn = wait_turn(client, session);
    MIRAGE_CHECK(
        turn && turn->status == "failed" && !turn->error.empty() &&
        !provider->last_caller_cancelled.load() && provider->calls.load() - per_call_count == 1 &&
        std::chrono::steady_clock::now() - per_call_started >= config.model.request_deadline);
    provider->hold.store(false);
    MIRAGE_CHECK(
        !client.call(ipc::SessionChatRequest{session, "unsupported", "default", "high"}, 2s).ok);
    MIRAGE_CHECK(
        !ipc::decode_request(
             R"({"v":1,"id":1,"op":"session.chat","session_id":"a","text":"b","access":"full"})")
             .ok);
    MIRAGE_CHECK(
        !ipc::decode_request(
             R"({"v":1,"id":1,"op":"session.chat","session_id":"a","text":"b","reasoning":"ultra"})")
             .ok);
    settings.model->supports_reasoning = true;
    settings.models = {*settings.model, *settings.model};
    settings.models.back().display_name = "Other fixture";
    settings.models.back().model_selector = "second-model";
    MIRAGE_CHECK(client.call(ipc::SetModelRequest{persistence::encode_settings(settings)}, 2s).ok);
    const auto catalog_response = client.call(ipc::GetModelRequest{}, 2s);
    const auto catalog = persistence::decode_settings(
        std::get<ipc::ModelConfiguration>(catalog_response.payload).settings_json);
    MIRAGE_CHECK(catalog.ok && catalog.settings.models.size() == 2 &&
                 catalog.settings.model->supports_reasoning);
    const auto saved_catalog = persistence::decode_settings(
        persistence::LocalStateStore(config.settings_directory, "service.json", 65536).load().body);
    MIRAGE_CHECK(saved_catalog.ok && saved_catalog.settings.models.size() == 2 &&
                 saved_catalog.settings.permission_rules == initial.permission_rules);
    provider->tool_first.store(false);
    MIRAGE_CHECK(client
                     .call(ipc::SessionChatRequest{session, "text attachment: deliberate content",
                                                   "read_only", "high"},
                           2s)
                     .ok);
    turn = wait_turn(client, session);
    MIRAGE_CHECK(turn && turn->status == "ok" && provider->only_social_tools.load() &&
                 provider->saw_high.load());
    // DEC-080: the service enforces dialog mode even against agent=true.
    MIRAGE_CHECK(
        client.call(ipc::SessionChatRequest{session, "纯对话权限验证", "chat_only"}, 2s).ok);
    turn = wait_turn(client, session);
    MIRAGE_CHECK(turn && turn->status == "ok" && provider->only_social_tools.load() &&
                 !provider->saw_image.load());
    auto duplicates = settings;
    duplicates.models.back().display_name = duplicates.models.front().display_name;
    MIRAGE_CHECK(!persistence::decode_settings(persistence::encode_settings(duplicates)).ok);
    MIRAGE_CHECK(
        !client.call(ipc::SetModelRequest{persistence::encode_settings(duplicates)}, 2s).ok);
    auto many = settings;
    many.models.resize(13);
    MIRAGE_CHECK(!persistence::decode_settings(persistence::encode_settings(many)).ok);
    // Real subscription + UI bridge responses, independent of EUI/Chromium.
    std::atomic_int wakes{0};
    mirage::native_ui::RuntimeBridge bridge([&wakes] { ++wakes; }, config.socket_path);
    auto deadline = std::chrono::steady_clock::now() + 4s;
    mirage::native_ui::RuntimeMessage message;
    bool connected = false;
    while (std::chrono::steady_clock::now() < deadline && !connected) {
        if (bridge.receive(message))
            connected = message.kind == mirage::native_ui::RuntimeMessage::Kind::Connected;
        (void)::poll(nullptr, 0, 1);
    }
    MIRAGE_CHECK(connected);
    MIRAGE_CHECK(bridge.call(ipc::SubscribeEventsRequest{true}, "subscribe"));
    bool subscribed = false;
    deadline = std::chrono::steady_clock::now() + 4s;
    while (std::chrono::steady_clock::now() < deadline && !subscribed) {
        while (bridge.receive(message))
            if (message.tag == "subscribe" && message.response.ok)
                subscribed = true;
        (void)::poll(nullptr, 0, 1);
    }
    MIRAGE_CHECK(subscribed);
    // A pre-preview subscriber receives canonical events without unknown preview frames.
    mirage::native_ui::RuntimeBridge legacy([] {}, config.socket_path);
    bool legacy_ready = false;
    deadline = std::chrono::steady_clock::now() + 4s;
    while (std::chrono::steady_clock::now() < deadline && !legacy_ready) {
        while (legacy.receive(message))
            legacy_ready |= message.kind == mirage::native_ui::RuntimeMessage::Kind::Connected;
        (void)::poll(nullptr, 0, 1);
    }
    MIRAGE_CHECK(legacy_ready);
    MIRAGE_CHECK(legacy.call(ipc::SubscribeEventsRequest{}, "legacy.subscribe"));
    legacy_ready = false;
    deadline = std::chrono::steady_clock::now() + 4s;
    while (std::chrono::steady_clock::now() < deadline && !legacy_ready) {
        while (legacy.receive(message))
            legacy_ready |= message.tag == "legacy.subscribe" && message.response.ok;
        (void)::poll(nullptr, 0, 1);
    }
    MIRAGE_CHECK(legacy_ready);
    const auto attachment_path = (dir.root() / "attachment.txt").string();
    {
        std::ofstream file(attachment_path);
        file << "真实文本附件";
    }
    MIRAGE_CHECK(bridge.load_attachment(attachment_path, 7));
    bool attachment_loaded = false;
    deadline = std::chrono::steady_clock::now() + 2s;
    while (std::chrono::steady_clock::now() < deadline && !attachment_loaded) {
        while (bridge.receive(message))
            if (message.kind == mirage::native_ui::RuntimeMessage::Kind::Attachment)
                attachment_loaded = message.local_id == 7 && message.attachment.attachment &&
                                    message.attachment.attachment->text == "真实文本附件";
        (void)::poll(nullptr, 0, 1);
    }
    MIRAGE_CHECK(attachment_loaded);

    // Frontend startup submits these together; the persistent client is single-outstanding.
    MIRAGE_CHECK(bridge.call(ipc::ListSessionsRequest{}, "burst.sessions"));
    MIRAGE_CHECK(bridge.call(ipc::GetModelRequest{}, "burst.model"));
    int burst_ok = 0;
    deadline = std::chrono::steady_clock::now() + 4s;
    while (std::chrono::steady_clock::now() < deadline && burst_ok < 2) {
        while (bridge.receive(message))
            if (message.tag.starts_with("burst.") && message.response.ok)
                ++burst_ok;
        (void)::poll(nullptr, 0, 1);
    }
    MIRAGE_CHECK(burst_ok == 2 && bridge.connected());
    const auto wake_before_activity = wakes.load();
    bridge.set_activity(true);
    deadline = std::chrono::steady_clock::now() + 500ms;
    while (std::chrono::steady_clock::now() < deadline && wakes.load() <= wake_before_activity)
        (void)::poll(nullptr, 0, 1);
    MIRAGE_CHECK(wakes.load() > wake_before_activity);
    bridge.set_activity(false);
    provider->hold.store(true);
    const ipc::SessionChatRequest initial_submission{session, "真实事件", "default"};
    MIRAGE_CHECK(bridge.call(initial_submission, "send", 7));
    bool got_event = false, got_ack = false, got_preview = false;
    deadline = std::chrono::steady_clock::now() + 4s;
    while (std::chrono::steady_clock::now() < deadline && (!got_preview || !got_ack)) {
        while (bridge.receive(message)) {
            if (message.event &&
                std::holds_alternative<ipc::ChatTurnUpdatedEvent>(message.event->payload))
                got_event = true;
            if (message.event)
                if (const auto *preview =
                        std::get_if<ipc::ChatPreviewEvent>(&message.event->payload))
                    got_preview = got_preview || preview->text == "Mira 正在增量回复";
            if (message.tag == "send" && message.response.ok)
                got_ack = true;
        }
        (void)::poll(nullptr, 0, 1);
    }
    MIRAGE_CHECK(got_preview && got_ack);
    const auto pending_history = client.call(ipc::ChatHistoryRequest{session, 40}, 2s);
    MIRAGE_CHECK(pending_history.ok);
    if (pending_history.ok) {
        const auto &pending = std::get<ipc::DialogHistory>(pending_history.payload).turns.back();
        MIRAGE_CHECK(pending.status == "pending" && pending.reply_text.empty() &&
                     !pending.context_usage);
    }
    provider->hold.store(false);
    got_event = false;
    deadline = std::chrono::steady_clock::now() + 4s;
    while (std::chrono::steady_clock::now() < deadline && !got_event) {
        while (bridge.receive(message))
            if (message.event)
                if (const auto *turn_event =
                        std::get_if<ipc::ChatTurnUpdatedEvent>(&message.event->payload))
                    got_event = turn_event->status == "ok";
        (void)::poll(nullptr, 0, 1);
    }
    MIRAGE_CHECK(got_event && wakes.load() > 0);
    bool legacy_terminal = false;
    bool legacy_preview = false;
    deadline = std::chrono::steady_clock::now() + 4s;
    while (std::chrono::steady_clock::now() < deadline && !legacy_terminal) {
        while (legacy.receive(message)) {
            if (message.event) {
                legacy_preview |=
                    std::holds_alternative<ipc::ChatPreviewEvent>(message.event->payload);
                if (const auto *legacy_turn =
                        std::get_if<ipc::ChatTurnUpdatedEvent>(&message.event->payload))
                    legacy_terminal |= legacy_turn->status == "ok";
            }
        }
        (void)::poll(nullptr, 0, 1);
    }
    MIRAGE_CHECK(legacy_terminal && !legacy_preview);
    // DEC-049: actual wait handler progress crosses Topic + IPC + frontend bridge.
    for (const bool cancel_tool : {false, true}) {
        provider->wait_duration.store(cancel_tool ? 10000 : 60);
        provider->force_tool.store(true);
        const std::string prompt = cancel_tool ? "取消执行中的工具" : "验证工具过程事件";
        MIRAGE_CHECK(client.call(ipc::SessionChatRequest{session, prompt, "default"}, 2s).ok);
        bool running = false, terminal = false, complete = false, waiting = false;
        std::string call_id;
        std::uint64_t process_sequence = 0;
        deadline = std::chrono::steady_clock::now() + 3s;
        while (std::chrono::steady_clock::now() < deadline && !terminal) {
            while (bridge.receive(message)) {
                if (!message.event)
                    continue;
                const auto *update =
                    std::get_if<ipc::ChatTurnUpdatedEvent>(&message.event->payload);
                if (!update || update->user_text != prompt)
                    continue;
                if (update->process_sequence) {
                    MIRAGE_CHECK(update->process_sequence > process_sequence);
                    process_sequence = update->process_sequence;
                }
                for (const auto &part : update->parts) {
                    if (part.kind != "tool")
                        continue;
                    if (call_id.empty())
                        call_id = part.id;
                    MIRAGE_CHECK(call_id == part.id);
                    waiting |= part.status == "pending";
                    complete |= part.status == "complete";
                    if (part.status == "running" && !running) {
                        running = true;
                        if (cancel_tool)
                            MIRAGE_CHECK(client.call(ipc::CancelChatRequest{session}, 2s).ok);
                    }
                }
                terminal |= update->status != "pending";
            }
            (void)::poll(nullptr, 0, 1);
        }
        MIRAGE_CHECK(waiting && running && terminal && (cancel_tool || complete));
        const auto result = wait_turn(client, session);
        MIRAGE_CHECK(result && result->status == (cancel_tool ? "failed" : "ok"));
        if (result) {
            const auto tool = std::find_if(result->parts.begin(), result->parts.end(),
                                           [](const auto &part) { return part.kind == "tool"; });
            MIRAGE_CHECK(tool != result->parts.end() && tool->id == call_id &&
                         tool->status == (cancel_tool ? "cancelled" : "complete"));
        }
    }
    provider->wait_duration.store(1);
    MIRAGE_CHECK(
        client.call(ipc::SessionChatRequest{session, "取消后继续会话", "read_only"}, 2s).ok);
    MIRAGE_CHECK(wait_turn(client, session)->status == "ok");
    // Intentionally stop draining the UI inbox: overflow must be observable and recoverable.
    const auto overflow_deadline = std::chrono::steady_clock::now() + 12s;
    const auto submit = [&](const ipc::Request &request, const char *tag, std::uint64_t id = 0) {
        while (std::chrono::steady_clock::now() < overflow_deadline) {
            if (bridge.call(request, tag, id))
                return true;
            (void)::poll(nullptr, 0, 1);
        }
        return false;
    };
    for (int item = 0; item < 168; ++item)
        MIRAGE_CHECK(submit(ipc::GetModelRequest{}, "overflow"));
    MIRAGE_CHECK(bridge.take_gap());
    // Keep the ordinary inbox full. All calls below share the serial context.
    // Admitting another full batch forces every preceding receipt to have been
    // posted before the UI reads anything, independent of worker timing.
    constexpr std::uint64_t capacity = 16;
    for (std::uint64_t id = 0; id < capacity; ++id)
        MIRAGE_CHECK(submit(initial_submission, "send", id));
    for (std::uint64_t id = 0; id < capacity; ++id)
        MIRAGE_CHECK(submit(ipc::GetModelRequest{}, "overflow"));
    MIRAGE_CHECK(!bridge.call(initial_submission, "send", capacity));
    for (std::uint64_t id = 0; id < capacity; ++id) {
        MIRAGE_CHECK(bridge.receive(message));
        MIRAGE_CHECK(message.tag == "send" && message.local_id == id && message.response.ok &&
                     std::holds_alternative<ipc::DialogTurnAccepted>(message.response.payload));
    }
    while (bridge.receive(message)) {
    }
    bool recovery_admitted = false;
    bool recovered = false;
    deadline = std::chrono::steady_clock::now() + 4s;
    while (std::chrono::steady_clock::now() < deadline && !recovery_admitted) {
        while (bridge.receive(message)) {
        }
        recovery_admitted = bridge.call(ipc::GetModelRequest{}, "recover");
        if (!recovery_admitted)
            (void)::poll(nullptr, 0, 1);
    }
    MIRAGE_CHECK(recovery_admitted);
    while (std::chrono::steady_clock::now() < deadline && !recovered) {
        while (bridge.receive(message))
            if (message.tag == "recover" && message.response.ok)
                recovered = true;
        (void)::poll(nullptr, 0, 1);
    }
    MIRAGE_CHECK(recovered && bridge.connected());
    bridge.shutdown();
    MIRAGE_CHECK(!bridge.load_attachment(attachment_path, 7));
    turn = wait_turn(client, session);
    MIRAGE_CHECK(turn && turn->status == "ok");
    legacy.shutdown();
    // Write-only keys: keys live in the injected OS store, never settings/get.
    const auto key_packet = ipc::SetModelRequest{serialized, "mirage-synthetic-api-key"};
    const auto key_roundtrip = ipc::decode_request(ipc::encode_request(18, key_packet));
    MIRAGE_CHECK(key_roundtrip.ok &&
                 std::get<ipc::SetModelRequest>(key_roundtrip.body).api_key == key_packet.api_key);
    MIRAGE_CHECK(!ipc::decode_request(
                      R"({"v":1,"id":1,"op":"model.set","settings":"{}","api_key":"bad key"})")
                      .ok);
    const ipc::ListModelsRequest list_packet{"provider-test", "https://api.example.com", "/v1",
                                             "openai.responses.v1", "synthetic-key"};
    const auto list_roundtrip = ipc::decode_request(ipc::encode_request(19, list_packet));
    MIRAGE_CHECK(list_roundtrip.ok &&
                 std::get<ipc::ListModelsRequest>(list_roundtrip.body).api_key ==
                     list_packet.api_key);
    MIRAGE_CHECK(
        !ipc::decode_request(
             R"({"v":1,"id":19,"op":"model.list","provider_id":"p","endpoint_origin":"https://example.com","api_prefix":"/v1","dialect":"openai.responses.v1","api_key":"bad key"})")
             .ok);
    const auto list_response = ipc::decode_response(ipc::encode_response(ipc::Response{
        .ok = true, .id = 19, .payload = ipc::ModelList{{"alpha", "beta"}}, .error = {}}));
    MIRAGE_CHECK(list_response.ok && list_response.response.ok &&
                 std::get<ipc::ModelList>(list_response.response.payload).ids.size() == 2);
    const auto missing_key = client.call(
        ipc::ListModelsRequest{
            "unsaved", "https://api.example.com", "/v1", "openai.responses.v1", {}},
        2s);
    MIRAGE_CHECK(!missing_key.ok && missing_key.error.code == "invalid_argument");
    // Opt-in live smoke only: public directory, synthetic Key, no inference or spend.
    if (std::getenv("MIRAGE_CATALOG_SMOKE")) {
        const auto live_catalog = client.call(
            ipc::ListModelsRequest{"public-catalog", "https://openrouter.ai", "/api/v1",
                                   "openai.chat-completions.v1", "synthetic-catalog-key"},
            25s);
        if (!live_catalog.ok)
            std::fprintf(stderr, "catalog smoke: %s: %s\n", live_catalog.error.code.c_str(),
                         live_catalog.error.message.c_str());
        MIRAGE_CHECK(live_catalog.ok);
        MIRAGE_CHECK(std::holds_alternative<ipc::ModelList>(live_catalog.payload));
        if (live_catalog.ok && std::holds_alternative<ipc::ModelList>(live_catalog.payload)) {
            const auto &ids = std::get<ipc::ModelList>(live_catalog.payload).ids;
            MIRAGE_CHECK(!ids.empty() && ids.size() <= 256);
        }
    }
    const auto openai_catalog = integration::parse_model_catalog(
        R"({"data":[{"id":"alpha"},{"id":"alpha"},{"id":"beta"},{"id":""},{"id":"bad\nname"}]})");
    MIRAGE_CHECK(openai_catalog.ok() &&
                 openai_catalog.ids == std::vector<std::string>({"alpha", "beta"}));
    const auto alternate_catalog =
        integration::parse_model_catalog(R"({"models":[{"slug":"glm-5"},{"id":"fallback"},7]})");
    MIRAGE_CHECK(alternate_catalog.ok() &&
                 alternate_catalog.ids == std::vector<std::string>({"glm-5", "fallback"}));
    MIRAGE_CHECK(!integration::parse_model_catalog(R"({"error":"unavailable"})").ok());
    integration::ModelCatalogQuery deepseek_catalog;
    deepseek_catalog.endpoint_origin = "https://api.deepseek.com";
    deepseek_catalog.api_prefix = "/anthropic/v1";
    deepseek_catalog.dialect = "anthropic.messages.v1";
    MIRAGE_CHECK(integration::model_catalog_urls(deepseek_catalog) ==
                 std::vector<std::string>({"https://api.deepseek.com/anthropic/models",
                                           "https://api.deepseek.com/v1/models"}));
    const auto deepseek_catalog_urls = integration::model_catalog_urls(deepseek_catalog);
    deepseek_catalog.api_prefix = "/anthropic";
    MIRAGE_CHECK(integration::model_catalog_urls(deepseek_catalog) == deepseek_catalog_urls);
    deepseek_catalog.api_prefix = "/anthropic/v1";
    deepseek_catalog.endpoint_origin = "https://other.example.com";
    MIRAGE_CHECK(integration::model_catalog_urls(deepseek_catalog) ==
                 std::vector<std::string>({"https://other.example.com/anthropic/v1/models"}));
    mira::ModelProfile alias_profile;
    auto alias_delegate = std::make_shared<AliasProbeProvider>(alias_profile);
    auto alias_provider = integration::detail::make_tool_alias_provider(alias_delegate);
    mira::ModelRequest alias_request;
    mira::ExposedToolSpec window_tool;
    window_tool.tool_id = mira::ToolId::generate();
    window_tool.wire_name = "desktop.window.list";
    alias_request.tools.push_back(window_tool);
    mira::ToolCallPart prior_call;
    prior_call.wire_name = window_tool.wire_name;
    mira::ModelInputItem prior_assistant;
    prior_assistant.role = mira::ModelRole::Assistant;
    prior_assistant.content.emplace_back(std::move(prior_call));
    alias_request.input.push_back(std::move(prior_assistant));
    const auto alias_response = alias_provider->infer(alias_request, {}, {});
    MIRAGE_CHECK(alias_response.has_value() && alias_delegate->calls == 1 &&
                 alias_delegate->exposed == "desktop_window_list" &&
                 alias_delegate->replay == "desktop_window_list");
    MIRAGE_CHECK(
        std::get<mira::ToolCallOutput>(alias_response.value().output.front()).provider_name ==
            "desktop.window.list" &&
        alias_request.tools.front().wire_name == "desktop.window.list");
    const auto resolved_alias = mira::resolve_tool_calls(alias_request, alias_response.value());
    MIRAGE_CHECK(resolved_alias.has_value() && resolved_alias.value().proposals.size() == 1 &&
                 resolved_alias.value().proposals.front().wire_name == "desktop.window.list");
    mira::ExposedToolSpec collision_tool;
    collision_tool.tool_id = mira::ToolId::generate();
    collision_tool.wire_name = "desktop_window_list";
    alias_request.tools.push_back(std::move(collision_tool));
    MIRAGE_CHECK(!alias_provider->infer(alias_request, {}, {}).has_value() &&
                 alias_delegate->calls == 1);
    alias_request.tools.pop_back();
    for (const auto &invalid_name :
         std::vector<std::string>{"", std::string(65, 'a'), "desktop/window", "工具"}) {
        alias_request.tools.front().wire_name = invalid_name;
        const auto rejected = alias_provider->infer(alias_request, {}, {});
        MIRAGE_CHECK(!rejected.has_value() &&
                     rejected.error().code == mira::ErrorCode::InvalidArgument &&
                     alias_delegate->calls == 1);
    }
    alias_request.tools.front().wire_name = "desktop.window.list";
    std::get<mira::ToolCallPart>(alias_request.input.front().content.front()).wire_name =
        "desktop_window_list";
    MIRAGE_CHECK(!alias_provider->infer(alias_request, {}, {}).has_value() &&
                 alias_delegate->calls == 1);
    key_write_failure.store(true);
    MIRAGE_CHECK(!client.call(key_packet, 2s).ok);
    key_write_failure.store(false);
    auto key_response = client.call(key_packet, 2s);
    MIRAGE_CHECK(key_response.ok);
    auto key_document = std::get<ipc::ModelConfiguration>(key_response.payload).settings_json;
    auto keyed = persistence::decode_settings(key_document);
    MIRAGE_CHECK(keyed.ok && keyed.settings.model->credential_env.empty() &&
                 keyed.settings.model->credential_ref.size() == 32 &&
                 keyed.settings.model->api_key_configured);
    MIRAGE_CHECK(key_document.find("mirage-synthetic-api-key") == std::string::npos);
    persistence::LocalStateStore key_disk(config.settings_directory, "service.json", 65536);
    MIRAGE_CHECK(key_disk.load().body.find("mirage-synthetic-api-key") == std::string::npos);
    {
        std::lock_guard lock(key_mutex);
        MIRAGE_CHECK(keys.size() == 1 && keys.begin()->second == "mirage-synthetic-api-key");
    }
    const auto settings_barrier =
        config.settings_directory /
        ("service.json.tmp." + std::to_string(static_cast<long>(::getpid())));
    std::ofstream(settings_barrier) << "occupied";
    MIRAGE_CHECK(!client.call(ipc::SetModelRequest{key_document, "another-synthetic-key"}, 2s).ok);
    {
        std::lock_guard lock(key_mutex);
        MIRAGE_CHECK(keys.size() == 1 && keys.begin()->second == "mirage-synthetic-api-key");
    }
    std::filesystem::remove(settings_barrier);
    // Clearing requires an explicit empty write; absent keeps the reference.
    MIRAGE_CHECK(client.call(ipc::SetModelRequest{key_document}, 2s).ok);
    auto cleared = client.call(ipc::SetModelRequest{key_document, ""}, 2s);
    MIRAGE_CHECK(cleared.ok);
    {
        std::lock_guard lock(key_mutex);
        MIRAGE_CHECK(keys.empty());
    }
    MIRAGE_CHECK(!persistence::decode_settings(
                      std::get<ipc::ModelConfiguration>(cleared.payload).settings_json)
                      .settings.model->api_key_configured);
    // Cleanup failure is visible even though the new redacted configuration
    // has already been committed; the failed orphan is not silently claimed removed.
    auto cleanup_key = client.call(key_packet, 2s);
    MIRAGE_CHECK(cleanup_key.ok);
    const auto cleanup_document =
        std::get<ipc::ModelConfiguration>(cleanup_key.payload).settings_json;
    key_remove_failure.store(true);
    const auto cleanup_warning = client.call(ipc::SetModelRequest{cleanup_document, ""}, 2s);
    MIRAGE_CHECK(cleanup_warning.ok);
    const auto &cleanup_config = std::get<ipc::ModelConfiguration>(cleanup_warning.payload);
    MIRAGE_CHECK(!cleanup_config.warning.empty());
    MIRAGE_CHECK(!persistence::decode_settings(cleanup_config.settings_json)
                      .settings.model->api_key_configured);
    key_remove_failure.store(false);
    {
        std::lock_guard lock(key_mutex);
        MIRAGE_CHECK(keys.size() == 1);
        keys.clear(); // remove only the synthetic fixture's reported orphan
    }
    MIRAGE_CHECK(client.call(ipc::SetModelRequest{serialized}, 2s).ok);

    // DEC-042: a provider has multiple model identities but one connection/key.
    auto provider_settings = settings;
    provider_settings.models_present = true;
    provider_settings.model->provider_id = "provider-test";
    provider_settings.model->provider_name = "测试服务";
    provider_settings.models = {*provider_settings.model, *provider_settings.model};
    provider_settings.models[1].display_name = "provider-second";
    provider_settings.models[1].model_selector = "provider-second-model";
    const auto grouped =
        client.call(ipc::SetModelRequest{persistence::encode_settings(provider_settings),
                                         "provider-synthetic-key"},
                    2s);
    MIRAGE_CHECK(grouped.ok);
    auto grouped_settings = persistence::decode_settings(
        std::get<ipc::ModelConfiguration>(grouped.payload).settings_json);
    MIRAGE_CHECK(grouped_settings.ok && grouped_settings.settings.models.size() == 2 &&
                 grouped_settings.settings.model->provider_name == "测试服务");
    MIRAGE_CHECK(grouped_settings.settings.models[0].credential_ref ==
                     grouped_settings.settings.models[1].credential_ref &&
                 !grouped_settings.settings.models[1].credential_ref.empty());
    auto failed_group = grouped_settings.settings;
    failed_group.model->provider_name = "未提交服务名";
    std::ofstream(settings_barrier) << "occupied";
    MIRAGE_CHECK(!client
                      .call(ipc::SetModelRequest{persistence::encode_settings(failed_group),
                                                 "rejected-group-key"},
                            2s)
                      .ok);
    const auto retained_group = client.call(ipc::GetModelRequest{}, 2s);
    const auto retained_settings = persistence::decode_settings(
        std::get<ipc::ModelConfiguration>(retained_group.payload).settings_json);
    MIRAGE_CHECK(retained_settings.settings.model->provider_name == "测试服务" &&
                 retained_settings.settings.models[1].credential_ref ==
                     grouped_settings.settings.models[1].credential_ref);
    {
        std::lock_guard lock(key_mutex);
        MIRAGE_CHECK(keys.size() == 1);
    }
    std::filesystem::remove(settings_barrier);
    auto selected_group = grouped_settings.settings;
    selected_group.model = selected_group.models[1];
    MIRAGE_CHECK(
        client.call(ipc::SetModelRequest{persistence::encode_settings(selected_group)}, 2s).ok);
    selected_group.model->provider_name = "新服务名";
    selected_group.model->endpoint_origin = "https://renamed.test";
    auto renamed_group =
        client.call(ipc::SetModelRequest{persistence::encode_settings(selected_group)}, 2s);
    MIRAGE_CHECK(renamed_group.ok);
    const auto renamed_settings = persistence::decode_settings(
        std::get<ipc::ModelConfiguration>(renamed_group.payload).settings_json);
    MIRAGE_CHECK(renamed_settings.settings.models[0].provider_name == "新服务名" &&
                 renamed_settings.settings.models[0].endpoint_origin == "https://renamed.test");
    persistence::LocalSettings clear_catalog;
    clear_catalog.models_present = true;
    clear_catalog.model = persistence::ModelSettings{};
    const auto cleared_catalog =
        client.call(ipc::SetModelRequest{persistence::encode_settings(clear_catalog)}, 2s);
    MIRAGE_CHECK(cleared_catalog.ok);
    const auto cleared_settings = persistence::decode_settings(
        std::get<ipc::ModelConfiguration>(cleared_catalog.payload).settings_json);
    MIRAGE_CHECK(cleared_settings.ok && cleared_settings.settings.models_present &&
                 cleared_settings.settings.models.empty() &&
                 !cleared_settings.settings.model->enabled);
    {
        std::lock_guard lock(key_mutex);
        MIRAGE_CHECK(keys.empty());
    }
    const auto disk_cleared = persistence::decode_settings(key_disk.load().body);
    MIRAGE_CHECK(disk_cleared.ok && disk_cleared.settings.models_present &&
                 disk_cleared.settings.models.empty());
    MIRAGE_CHECK(client.call(ipc::SetModelRequest{serialized}, 2s).ok);

    // Delete is durable, active-safe and can clear the legacy primary chat.
    auto disposable_open = client.call(ipc::OpenSessionRequest{}, 2s);
    const auto disposable = std::get<ipc::SessionOpened>(disposable_open.payload).session_id;
    MIRAGE_CHECK(
        client.call(ipc::SessionChatRequest{disposable, "可删除的历史", "default"}, 2s).ok);
    MIRAGE_CHECK(wait_turn(client, disposable).has_value());
    const bool deletion_blocked = reserve_save_blocker(save_blocker);
    MIRAGE_CHECK(deletion_blocked);
    if (!deletion_blocked)
        return mirage::testing::finish("native_agent_integration_test");
    MIRAGE_CHECK(!client.call(ipc::DeleteSessionRequest{disposable}, 2s).ok);
    MIRAGE_CHECK(client.call(ipc::ChatHistoryRequest{disposable, 40}, 2s).ok);
    MIRAGE_CHECK(std::filesystem::remove(save_blocker));
    const auto removed = client.call(ipc::DeleteSessionRequest{disposable}, 2s);
    MIRAGE_CHECK(removed.ok && std::holds_alternative<ipc::SessionDeleted>(removed.payload));
    MIRAGE_CHECK(ipc::decode_response(ipc::encode_response(removed)).ok);
    MIRAGE_CHECK(!client.call(ipc::ChatHistoryRequest{disposable, 40}, 2s).ok);
    MIRAGE_CHECK(!client.call(ipc::DeleteSessionRequest{disposable}, 2s).ok);
    MIRAGE_CHECK(
        client.call(ipc::SessionChatRequest{primary_session, "主会话旧历史", "default"}, 2s).ok);
    MIRAGE_CHECK(wait_turn(client, primary_session).has_value());
    MIRAGE_CHECK(client.call(ipc::DeleteSessionRequest{primary_session}, 2s).ok);
    const auto primary_history = client.call(ipc::ChatHistoryRequest{primary_session, 40}, 2s);
    MIRAGE_CHECK(primary_history.ok &&
                 std::get<ipc::DialogHistory>(primary_history.payload).turns.empty());
    const auto persisted_sessions =
        persistence::SessionStateStore(config.session_state_directory).load();
    MIRAGE_CHECK(persisted_sessions.ok &&
                 std::none_of(persisted_sessions.state.sessions.begin(),
                              persisted_sessions.state.sessions.end(),
                              [&](const auto &item) { return item.id == disposable; }));
    // Capability options originate in the service; the full IPC path reaches Mira.
    auto messages_settings = settings;
    messages_settings.model->dialect = "anthropic.messages.v1";
    messages_settings.model->model_selector = "MiniMax-M3";
    messages_settings.model->supports_reasoning = false;
    messages_settings.model->reasoning_options = {"max"}; // Client cannot invent capabilities.
    const auto messages_ack =
        client.call(ipc::SetModelRequest{persistence::encode_settings(messages_settings)}, 2s);
    MIRAGE_CHECK(messages_ack.ok);
    const auto messages_projection = persistence::decode_settings(
        std::get<ipc::ModelConfiguration>(messages_ack.payload).settings_json);
    MIRAGE_CHECK(messages_projection.ok && messages_projection.settings.model->reasoning_options ==
                                               std::vector<std::string>({"", "none", "adaptive"}));
    // DEC-082: the model-aware default uses structured thinking in pure
    // dialog as well as the harness. Final text never contains that process.
    MIRAGE_CHECK(
        client.call(ipc::SessionChatRequest{session, "默认直接对话", "chat_only", ""}, 2s).ok);
    const auto default_dialog = wait_turn(client, session);
    // DEC-085 follow-up (DEC-087 alignment): the adaptive-thinking baseline
    // is 32768 (deepseek-flash reasons unconditionally and its reasoning
    // tokens count against max_tokens; 16384 cut mid-thinking three turns in
    // a row). This fixture declares a 32768-token context window, so the
    // new-pin admission discipline caps the profile's declared output at
    // window − static admission reserve = 32768 − 9696 (1024 pinned margin
    // + 8192 budget floor + 480 slack) = 23072 — the dialog request may not
    // reserve more than the profile declares. The provider decorator's
    // preflight would shrink to window − estimated usage − 1000 = 31341
    // (3 text parts totalling 1275 bytes -> Σ ⌊bytes/3⌋ + 3 = 427 tokens),
    // but that stays above the cap, so the wire carries the cap verbatim.
    // The fixture input is fixed and the pinned estimator is deterministic,
    // so the bound is stable.
    MIRAGE_CHECK(default_dialog && default_dialog->status == "ok" &&
                 provider->saw_adaptive.load() && provider->only_social_tools.load() &&
                 provider->last_output_tokens.load() == 23072 &&
                 provider->profile_.capabilities.limits.max_output_tokens == 23072 &&
                 default_dialog->reply_text == "Mira 已完成通用工具调用。" &&
                 std::any_of(default_dialog->parts.begin(), default_dialog->parts.end(),
                             [](const auto &part) { return part.kind == "thinking"; }));
    // Nine distinct tool round trips exceed the former seven-call ceiling.
    // Their total time exceeds one request's limit, within the task limit.
    provider->remaining_tools.store(9);
    provider->wait_duration.store(150);
    const auto many_start = std::chrono::steady_clock::now();
    const auto many_calls = provider->calls.load();
    MIRAGE_CHECK(
        client.call(ipc::SessionChatRequest{session, "默认多轮工具", "default", ""}, 2s).ok);
    const auto many_turn = wait_turn(client, session);
    MIRAGE_CHECK(many_turn && many_turn->status == "ok" && provider->saw_adaptive.load() &&
                 provider->calls.load() - many_calls == 10 &&
                 many_turn->reply_text == "Mira 已完成通用工具调用。" &&
                 std::chrono::steady_clock::now() - many_start > config.model.request_deadline);
    provider->wait_duration.store(1);
    provider->remaining_tools.store(9);
    const auto adaptive_calls = provider->calls.load();
    MIRAGE_CHECK(
        client.call(ipc::SessionChatRequest{session, "自适应思考", "default", "adaptive"}, 2s).ok);
    const auto thought_turn = wait_turn(client, session);
    MIRAGE_CHECK(thought_turn && thought_turn->status == "ok" && provider->saw_adaptive.load() &&
                 provider->calls.load() - adaptive_calls == 10);
    // M9-03: Continuous mode never exhausts a turn budget, so the thinking
    // budget path is bounded by a deterministic provider failure: 16
    // always-tool rounds execute (past the retired 16-turn finite cap), then
    // call 17 fails unrecoverably with the pinned "model call failed"
    // summary. Each per-request wire budget stays at the Request-scope
    // admission bound, so every call is admitted and the count is
    // insensitive to the continuation depth.
    provider->always_tool.store(true);
    provider->fail_on_call.store(provider->calls.load() + 17);
    const auto m3_budget_calls = provider->calls.load();
    MIRAGE_CHECK(
        client.call(ipc::SessionChatRequest{session, "思考轮次预算", "default", "adaptive"}, 2s)
            .ok);
    const auto m3_budget_turn = wait_turn(client, session);
    MIRAGE_CHECK(m3_budget_turn && m3_budget_turn->status == "failed" &&
                 m3_budget_turn->error.find("model call failed") != std::string::npos &&
                 provider->calls.load() - m3_budget_calls == 17);
    provider->always_tool.store(false);
    provider->fail_on_call.store(0);
    MIRAGE_CHECK(
        client.call(ipc::SessionChatRequest{session, "关闭思考", "read_only", "none"}, 2s).ok);
    const auto no_thought_turn = wait_turn(client, session);
    MIRAGE_CHECK(no_thought_turn && no_thought_turn->status == "ok" &&
                 provider->saw_disabled.load() && provider->last_output_tokens.load() == 512);
    MIRAGE_CHECK(
        !client.call(ipc::SessionChatRequest{session, "M3不支持深度", "read_only", "max"}, 2s).ok);
    MIRAGE_CHECK(client.call(ipc::SetModelRequest{serialized}, 2s).ok);
    const auto active_provider = provider;
    const auto before_corrupt = client.call(ipc::GetModelRequest{}, 2s);
    persistence::LocalStateStore disk(config.settings_directory, "service.json", 65536);
    MIRAGE_CHECK(disk.save("{").ok);
    MIRAGE_CHECK(!client.call(ipc::SetModelRequest{serialized}, 2s).ok);
    const auto after_corrupt = client.call(ipc::GetModelRequest{}, 2s);
    MIRAGE_CHECK(after_corrupt.ok &&
                 std::get<ipc::ModelConfiguration>(before_corrupt.payload).settings_json ==
                     std::get<ipc::ModelConfiguration>(after_corrupt.payload).settings_json);
    MIRAGE_CHECK(disk.load().body == "{" && disk.save(expected_saved).ok);
    provider = active_provider;
    provider->hold.store(true);
    MIRAGE_CHECK(client.call(ipc::SessionChatRequest{session, "关闭路径", "default"}, 2s).ok);
    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
    // DEC-046 regression: old releases persisted empty primary sessions at every restart.
    persistence::SessionStateStore recovered_disk(config.session_state_directory);
    auto ghost_recovery = recovered_disk.load();
    MIRAGE_CHECK(ghost_recovery.ok);
    for (int i = 0; i < 16; ++i) {
        persistence::PersistedSession ghost;
        ghost.id = mira::SessionId::generate().to_string();
        ghost.created_at_ms = i + 1;
        ghost_recovery.state.sessions.push_back(std::move(ghost));
    }
    MIRAGE_CHECK(recovered_disk.save(ghost_recovery.state).ok);
    {
        mirage::runtime::RuntimeService restarted(config);
        MIRAGE_CHECK(restarted.start(binding).ok);
        ipc::IpcClient restored_client(config.socket_path);
        const auto restored_list = restored_client.call(ipc::ListSessionsRequest{}, 2s);
        const auto &restored_sessions = std::get<ipc::SessionList>(restored_list.payload).sessions;
        MIRAGE_CHECK(std::none_of(restored_sessions.begin(), restored_sessions.end(),
                                  [&](const auto &item) { return item.id == disposable; }));
        MIRAGE_CHECK(std::none_of(
            restored_sessions.begin(), restored_sessions.end(), [&](const auto &entry) {
                return std::any_of(ghost_recovery.state.sessions.begin(),
                                   ghost_recovery.state.sessions.end(), [&](const auto &old) {
                                       return old.id == entry.id && old.journal.empty() &&
                                              old.chat_turns.empty();
                                   });
            }));
        const auto fresh = restored_client.call(ipc::OpenSessionRequest{}, 2s);
        MIRAGE_CHECK(fresh.ok);
        MIRAGE_CHECK(restored_client
                         .call(
                             ipc::DeleteSessionRequest{
                                 std::get<ipc::SessionOpened>(fresh.payload).session_id},
                             2s)
                         .ok);
        const auto restored_history =
            restored_client.call(ipc::ChatHistoryRequest{session, 40}, 2s);
        const auto &restored_turns = std::get<ipc::DialogHistory>(restored_history.payload).turns;
        MIRAGE_CHECK(
            !restored_turns.empty() &&
            std::none_of(restored_turns.begin(), restored_turns.end(),
                         [&obsolete](const auto &item) { return item.turn_id == obsolete; }));
        MIRAGE_CHECK(
            std::any_of(restored_turns.begin(), restored_turns.end(), [](const auto &entry) {
                return std::any_of(entry.parts.begin(), entry.parts.end(),
                                   [](const auto &part) { return part.kind == "thinking"; });
            }));
        const auto restored_last = restored_turns.back().turn_id;
        MIRAGE_CHECK(restored_client.call(ipc::SetModelRequest{serialized}, 2s).ok);
        provider->hold.store(false);
        MIRAGE_CHECK(restored_client
                         .call(ipc::SessionChatRequest{session, "重启后编辑", "read_only", "",
                                                       restored_last},
                               2s)
                         .ok);
        const auto resumed = wait_turn(restored_client, session);
        MIRAGE_CHECK(resumed && resumed->status == "ok" && resumed->user_text == "重启后编辑");
        const auto rebound_list = restored_client.call(ipc::ListSessionsRequest{}, 2s);
        MIRAGE_CHECK(rebound_list.ok);
        const auto &rebound_sessions = std::get<ipc::SessionList>(rebound_list.payload).sessions;
        MIRAGE_CHECK(
            std::any_of(rebound_sessions.begin(), rebound_sessions.end(), [&](const auto &item) {
                return item.id == session && item.state != "failed";
            }));
        MIRAGE_CHECK(
            restored_client.call(ipc::SessionChatRequest{session, "继续会话", "read_only"}, 2s).ok);
        const auto continued = wait_turn(restored_client, session);
        MIRAGE_CHECK(continued && continued->status == "ok");
        MIRAGE_CHECK(restored_client.call(ipc::DeleteSessionRequest{session}, 2s).ok);
        MIRAGE_CHECK(!restored_client.call(ipc::ChatHistoryRequest{session, 40}, 2s).ok);
        restarted.request_shutdown();
        MIRAGE_CHECK(restarted.run().clean);
    }
    for (int restart = 0; restart < 3; ++restart) {
        const auto before = recovered_disk.load();
        MIRAGE_CHECK(before.ok);
        mirage::runtime::RuntimeService restarted(config);
        MIRAGE_CHECK(restarted.start(binding).ok);
        ipc::IpcClient restored_client(config.socket_path);
        const auto list = restored_client.call(ipc::ListSessionsRequest{}, 2s);
        MIRAGE_CHECK(list.ok && std::get<ipc::SessionList>(list.payload).sessions.size() ==
                                    before.state.sessions.size() + 1);
        const auto reopened_draft = restored_client.call(ipc::OpenSessionRequest{}, 2s);
        MIRAGE_CHECK(reopened_draft.ok);
        restarted.request_shutdown();
        MIRAGE_CHECK(restarted.run().clean);
        const auto after = recovered_disk.load();
        MIRAGE_CHECK(after.ok && after.state.sessions.size() == before.state.sessions.size());
    }
    mirage::native_ui::RuntimeBridge unavailable([] {}, (dir.root() / "absent.sock").string());
    deadline = std::chrono::steady_clock::now() + 2s;
    bool lost = false;
    while (std::chrono::steady_clock::now() < deadline && !lost) {
        if (unavailable.receive(message))
            lost = message.kind == mirage::native_ui::RuntimeMessage::Kind::Lost;
        (void)::poll(nullptr, 0, 1);
    }
    MIRAGE_CHECK(lost && !unavailable.call(ipc::HelloRequest{}, "refused"));
    unavailable.shutdown();
    // Keep multi-MiB state out of unrelated key/deletion/recovery latency checks.
    // Dedicated capacity requests have an explicit finite I/O budget under full TSan.
    {
        mirage::testing::TempDir budget_dir;
        auto budget_config = config;
        budget_config.socket_path = (budget_dir.root() / "service.sock").string();
        budget_config.settings_directory = budget_dir.root() / "settings";
        budget_config.session_state_directory = budget_dir.root() / "session-state";
        budget_config.model.enabled = true;
        budget_config.model.model_selector = "large-process-fixture";
        budget_config.model.endpoint_origin = "https://fixture.example";
        budget_config.model.max_output_tokens = 2048;
        budget_config.model.request_deadline = 8s; // Capacity work, not a model timeout assertion.
        std::shared_ptr<Provider> budget_provider;
        budget_config.model_provider_override =
            std::make_shared<integration::ModelProviderOverride>(
                [&budget_provider](const mira::ModelProfile &profile) {
                    budget_provider = std::make_shared<Provider>(profile);
                    budget_provider->large_thinking.store(true);
                    budget_provider->tool_first.store(false);
                    budget_provider->report_usage.store(false); // Independent of the usage fixture.
                    return budget_provider;
                });
        std::string budget_session;
        {
            mirage::runtime::RuntimeService budget_service(budget_config);
            const auto started = budget_service.start(binding);
            MIRAGE_CHECK(started.ok);
            if (started.ok) {
                ipc::IpcClient budget_client(budget_config.socket_path);
                const auto opened_budget = budget_client.call(ipc::OpenSessionRequest{}, 8s);
                const auto *opened_session =
                    std::get_if<ipc::SessionOpened>(&opened_budget.payload);
                MIRAGE_CHECK(opened_budget.ok && opened_session);
                if (opened_session) {
                    budget_session = opened_session->session_id;
                    for (int i = 0; i < 24; ++i) {
                        MIRAGE_CHECK(
                            budget_client
                                .call(ipc::SessionChatRequest{budget_session, "长过程容量验证",
                                                              "read_only"},
                                      8s)
                                .ok);
                        const auto result = wait_turn(budget_client, budget_session, 8s, 1);
                        if (!result || result->status != "ok")
                            std::cerr << "capacity turn " << i + 1 << ": "
                                      << (result ? result->status : "terminal wait expired")
                                      << '\n';
                        MIRAGE_CHECK(result && result->status == "ok" && result->parts.size() == 5);
                        if (result && result->parts.size() == 5) {
                            MIRAGE_CHECK(mirage::conversation::valid_parts(result->parts));
                            // DEC-098: latest thinking stays readable within the same 8 KiB.
                            const auto &latest = result->parts[3];
                            MIRAGE_CHECK(latest.kind == "thinking" && latest.truncated &&
                                         latest.text.size() <= 4096 && !latest.text.empty());
                            MIRAGE_CHECK(result->parts.back().id ==
                                         mirage::conversation::terminal_reply_id);
                            MIRAGE_CHECK(std::all_of(result->parts.begin(), result->parts.end() - 1,
                                                     [](const auto &part) {
                                                         return part.omitted_for_display_budget &&
                                                                !part.text.empty();
                                                     }));
                            MIRAGE_CHECK(result->timings.inference.calls == 1 &&
                                         result->timings.settlement.calls == 1);
                        }
                    }
                    const auto response =
                        budget_client.call(ipc::ChatHistoryRequest{budget_session, 40}, 8s);
                    const auto *history = std::get_if<ipc::DialogHistory>(&response.payload);
                    MIRAGE_CHECK(response.ok && history &&
                                 ipc::encode_response(response).size() <= ipc::kMaxFrameBytes);
                    if (history) {
                        // DEC-098 keeps 24 compact turns (~0.6 MiB escaped)
                        // inside the 1 MiB IPC frame, so history replays whole.
                        MIRAGE_CHECK(!history->truncated && history->turns.size() == 24 &&
                                     history->turns.back().sequence == 24);
                        MIRAGE_CHECK(std::is_sorted(history->turns.begin(), history->turns.end(),
                                                    [](const auto &left, const auto &right) {
                                                        return left.sequence < right.sequence;
                                                    }));
                    }
                }
                budget_service.request_shutdown();
                MIRAGE_CHECK(budget_service.run().clean);
            }
        }
        persistence::SessionStateStore budget_disk(budget_config.session_state_directory);
        const auto loaded_budget = budget_disk.load();
        // DEC-098 preserves about 4 KiB of recent thinking per turn. Use 24
        // turns so the existing >512 KiB persistence boundary remains covered
        // after JSON escaping, rather than weakening the capacity assertion.
        MIRAGE_CHECK(loaded_budget.ok &&
                     persistence::encode_session_state(loaded_budget.state).size() > 512 * 1024);
        const auto &decoded_budget = loaded_budget;
        MIRAGE_CHECK(decoded_budget.ok && decoded_budget.state.sessions.size() == 1 &&
                     decoded_budget.state.sessions.front().chat_turns.size() == 24);
        {
            mirage::runtime::RuntimeService restored_budget(budget_config);
            const auto started = restored_budget.start(binding);
            MIRAGE_CHECK(started.ok);
            if (started.ok) {
                ipc::IpcClient budget_client(budget_config.socket_path);
                const auto response =
                    budget_client.call(ipc::ChatHistoryRequest{budget_session, 40}, 8s);
                const auto *history = std::get_if<ipc::DialogHistory>(&response.payload);
                MIRAGE_CHECK(response.ok && history && !history->truncated &&
                             history->turns.size() == 24 && history->turns.back().sequence == 24 &&
                             history->turns.back().parts.size() == 5 &&
                             history->turns.back().parts[3].text.size() <= 4096 &&
                             history->turns.back().parts.back().id ==
                                 mirage::conversation::terminal_reply_id &&
                             history->turns.back().timings.inference.calls == 1);
                MIRAGE_CHECK(budget_client.call(ipc::DeleteSessionRequest{budget_session}, 8s).ok);
                restored_budget.request_shutdown();
                MIRAGE_CHECK(restored_budget.run().clean);
            }
        }
    }
    // DEC-036 / M6-43: a session owns its usage snapshot independently of the returned turns.
    {
        mirage::testing::TempDir usage_dir;
        auto usage_config = config;
        usage_config.socket_path = (usage_dir.root() / "service.sock").string();
        usage_config.settings_directory = usage_dir.root() / "settings";
        usage_config.session_state_directory = usage_dir.root() / "state";
        usage_config.persist_settings = false;
        usage_config.model.enabled = true;
        usage_config.model.endpoint_origin = "https://fixture.example";
        usage_config.model.model_selector = "usage-fixture";
        usage_config.model.context_window_tokens = 32768;
        std::shared_ptr<Provider> usage_provider;
        usage_config.model_provider_override = std::make_shared<integration::ModelProviderOverride>(
            [&usage_provider](const mira::ModelProfile &profile) {
                usage_provider = std::make_shared<Provider>(profile);
                usage_provider->tool_first.store(false);
                return usage_provider;
            });
        std::string usage_session;
        std::uint64_t usage_sequence = 0, saved_tokens = 0;
        {
            mirage::runtime::RuntimeService usage_service(usage_config);
            MIRAGE_CHECK(usage_service.start(binding).ok);
            ipc::IpcClient usage_client(usage_config.socket_path);
            const auto usage_opened = usage_client.call(ipc::OpenSessionRequest{}, 2s);
            MIRAGE_CHECK(usage_opened.ok);
            usage_session = std::get<ipc::SessionOpened>(usage_opened.payload).session_id;
            MIRAGE_CHECK(
                usage_client.call(ipc::SessionChatRequest{usage_session, "记录用量", "default"}, 2s)
                    .ok);
            const auto usage_success = wait_turn(usage_client, usage_session);
            MIRAGE_CHECK(usage_success && usage_success->status == "ok" &&
                         usage_success->context_usage);
            if (usage_success && usage_success->context_usage) {
                saved_tokens = usage_success->context_usage->input_tokens;
                usage_sequence = usage_success->sequence;
            }
            usage_provider->fail_on_call.store(usage_provider->calls.load() + 1);
            MIRAGE_CHECK(
                usage_client
                    .call(ipc::SessionChatRequest{usage_session, "失败仍保留用量", "default"}, 2s)
                    .ok);
            const auto usage_failure = wait_turn(usage_client, usage_session);
            MIRAGE_CHECK(usage_failure && usage_failure->status == "failed");
            const auto usage_response =
                usage_client.call(ipc::ChatHistoryRequest{usage_session, 1}, 2s);
            const auto &usage_history = std::get<ipc::DialogHistory>(usage_response.payload);
            MIRAGE_CHECK(
                usage_response.ok && usage_history.truncated && usage_history.turns.size() == 1 &&
                usage_history.turns.front().status == "failed" && usage_history.context_usage &&
                usage_history.context_usage->input_tokens == saved_tokens &&
                usage_history.context_usage_sequence == usage_sequence);
            const auto usage_other = usage_client.call(ipc::OpenSessionRequest{}, 2s);
            const auto usage_empty = usage_client.call(
                ipc::ChatHistoryRequest{
                    std::get<ipc::SessionOpened>(usage_other.payload).session_id, 1},
                2s);
            MIRAGE_CHECK(usage_empty.ok &&
                         !std::get<ipc::DialogHistory>(usage_empty.payload).context_usage);
            usage_service.request_shutdown();
            MIRAGE_CHECK(usage_service.run().clean);
        }
        persistence::SessionStateStore usage_disk(usage_config.session_state_directory);
        const auto usage_saved = usage_disk.load();
        MIRAGE_CHECK(usage_saved.ok && usage_saved.state.sessions.size() == 1 &&
                     usage_saved.state.sessions.front().context_usage &&
                     usage_saved.state.sessions.front().context_usage->input_tokens ==
                         saved_tokens &&
                     usage_saved.state.sessions.front().context_usage->window_tokens == 32768 &&
                     usage_saved.state.sessions.front().context_usage->model == "usage-fixture");
        {
            mirage::runtime::RuntimeService restarted_usage(usage_config);
            MIRAGE_CHECK(restarted_usage.start(binding).ok);
            ipc::IpcClient usage_client(usage_config.socket_path);
            const auto usage_response =
                usage_client.call(ipc::ChatHistoryRequest{usage_session, 1}, 2s);
            const auto &usage_history = std::get<ipc::DialogHistory>(usage_response.payload);
            MIRAGE_CHECK(usage_response.ok && usage_history.turns.size() == 1 &&
                         usage_history.context_usage &&
                         usage_history.context_usage->input_tokens == saved_tokens &&
                         usage_history.context_usage->window_tokens == 32768 &&
                         usage_history.context_usage->model == "usage-fixture" &&
                         usage_history.context_usage_sequence == usage_sequence);
            usage_provider->report_usage.store(false);
            usage_provider->tool_first.store(true);
            MIRAGE_CHECK(
                usage_client
                    .call(ipc::SessionChatRequest{usage_session, "新请求缺少用量", "default"}, 2s)
                    .ok);
            const auto usage_missing = wait_turn(usage_client, usage_session);
            MIRAGE_CHECK(usage_missing && usage_missing->status == "ok" &&
                         usage_missing->context_usage && usage_missing->context_usage->estimated &&
                         usage_missing->context_usage->input_tokens ==
                             usage_provider->last_input_estimate.load() &&
                         usage_provider->calls.load() == 2);
            if (usage_missing && usage_missing->context_usage)
                saved_tokens = usage_missing->context_usage->input_tokens;
            const auto usage_unknown =
                usage_client.call(ipc::ChatHistoryRequest{usage_session, 1}, 2s);
            MIRAGE_CHECK(
                usage_unknown.ok &&
                std::get<ipc::DialogHistory>(usage_unknown.payload).context_usage &&
                std::get<ipc::DialogHistory>(usage_unknown.payload).context_usage->estimated &&
                std::get<ipc::DialogHistory>(usage_unknown.payload).context_usage_sequence ==
                    usage_missing->sequence);
            usage_sequence = usage_missing->sequence;
            restarted_usage.request_shutdown();
            MIRAGE_CHECK(restarted_usage.run().clean);
        }
        {
            mirage::runtime::RuntimeService restarted_unknown(usage_config);
            MIRAGE_CHECK(restarted_unknown.start(binding).ok);
            ipc::IpcClient usage_client(usage_config.socket_path);
            const auto usage_response =
                usage_client.call(ipc::ChatHistoryRequest{usage_session, 1}, 2s);
            const auto &usage_history = std::get<ipc::DialogHistory>(usage_response.payload);
            MIRAGE_CHECK(usage_response.ok && usage_history.context_usage &&
                         usage_history.context_usage->estimated &&
                         usage_history.context_usage->input_tokens == saved_tokens &&
                         usage_history.context_usage_sequence == usage_sequence);
            for (const auto quality : {mira::UsageQuality::Estimated, mira::UsageQuality::Partial,
                                       mira::UsageQuality::Missing}) {
                usage_provider->usage_quality.store(quality);
                MIRAGE_CHECK(
                    usage_client
                        .call(ipc::SessionChatRequest{usage_session, "不完整用量降级", "default"},
                              2s)
                        .ok);
                const auto quality_turn = wait_turn(usage_client, usage_session);
                MIRAGE_CHECK(quality_turn && quality_turn->status == "ok" &&
                             quality_turn->context_usage &&
                             quality_turn->context_usage->estimated &&
                             quality_turn->context_usage->input_tokens ==
                                 usage_provider->last_input_estimate.load());
            }
            usage_provider->usage_quality.store(mira::UsageQuality::Exact);
            usage_provider->zero_input_usage.store(true);
            MIRAGE_CHECK(
                usage_client
                    .call(ipc::SessionChatRequest{usage_session, "真实零用量", "default"}, 2s)
                    .ok);
            const auto zero_turn = wait_turn(usage_client, usage_session);
            MIRAGE_CHECK(zero_turn && zero_turn->status == "ok" && zero_turn->context_usage &&
                         !zero_turn->context_usage->estimated &&
                         zero_turn->context_usage->input_tokens == 0);
            usage_provider->omit_input_usage.store(true);
            // Also cover the plain dialog path, independent of the harness loop.
            MIRAGE_CHECK(
                usage_client
                    .call(ipc::SessionChatRequest{usage_session, "无输入字段的普通对话"}, 2s)
                    .ok);
            const auto plain_turn = wait_turn(usage_client, usage_session);
            MIRAGE_CHECK(plain_turn && plain_turn->status == "ok" && plain_turn->context_usage &&
                         plain_turn->context_usage->estimated &&
                         plain_turn->context_usage->input_tokens ==
                             usage_provider->last_input_estimate.load());
            restarted_unknown.request_shutdown();
            MIRAGE_CHECK(restarted_unknown.run().clean);
        }
    }
    // Force the finite model driver admission path to refuse before model work starts.
    kairo::Executor limited;
    kairo::ExecutorConfig small;
    small.min_threads = small.max_threads = 1;
    small.queue_capacity = 1;
    small.max_in_flight_tasks = 1;
    MIRAGE_CHECK(static_cast<bool>(limited.initialize(small)));
    std::atomic_bool blocker_started{false};
    auto blocked = limited.submit_cancellable([&blocker_started](kairo::StopToken stop) {
        blocker_started.store(true);
        while (!stop.stop_requested())
            (void)::poll(nullptr, 0, 1);
    });
    deadline = std::chrono::steady_clock::now() + 2s;
    while (!blocker_started.load() && std::chrono::steady_clock::now() < deadline)
        (void)::poll(nullptr, 0, 1);
    MIRAGE_CHECK(blocker_started.load());
    integration::ModelProviderOverride fixture(
        [](const mira::ModelProfile &profile) { return std::make_shared<Provider>(profile); });
    auto model_config = config.model;
    model_config.enabled = true;
    model_config.model_selector = "reject-fixture";
    bool rejected = false;
    {
        integration::ModelLayer layer(limited, model_config, &fixture);
        mira::OperationContext context;
        context.deadline = std::chrono::steady_clock::now() + 300ms;
        auto refused = limited.submit_cancellable([&layer, context](kairo::StopToken) {
            return layer.complete_turn(mirage::integration::DesktopAccess::Full, "admission",
                                       context);
        });
        try {
            (void)refused.future.get();
        } catch (const std::exception &) {
            rejected = true;
        }
        layer.shutdown();
    }
    MIRAGE_CHECK(rejected);
    MIRAGE_CHECK(limited.get_failure_status().capacity_exhausted_count == 1);
    MIRAGE_CHECK(limited.request_task_cancel(blocked.handle).accepted());
    // Consume either running completion or queued cancellation even if the start check fails.
    try {
        blocked.future.get();
    } catch (const kairo::TaskCancelled &) {
    }
    limited.shutdown(true);
    // Catalog work owns its transport worker and settles cancellation/shutdown.
    integration::ModelCatalogQuery query;
    query.request_id = "lifecycle-test";
    query.endpoint_origin = "https://api.example.com";
    query.api_prefix = "/v1";
    query.dialect = "openai.chat-completions.v1";
    query.api_key = "synthetic-key";
    MIRAGE_CHECK(!integration::fetch_model_catalog(limited, query, [] { return false; }).ok());
    kairo::Executor catalog_owner;
    MIRAGE_CHECK(catalog_owner.initialize(small));
    std::atomic_bool catalog_started{false};
    auto cancellation = catalog_owner.submit_cancellable([&](kairo::StopToken stop) {
        return integration::fetch_model_catalog(catalog_owner, query, [&] {
            catalog_started.store(true);
            while (!stop.stop_requested())
                (void)::poll(nullptr, 0, 1);
            return true;
        });
    });
    deadline = std::chrono::steady_clock::now() + 2s;
    while (!catalog_started.load() && std::chrono::steady_clock::now() < deadline)
        (void)::poll(nullptr, 0, 1);
    MIRAGE_CHECK(catalog_started.load());
    MIRAGE_CHECK(catalog_owner.request_task_cancel(cancellation.handle).accepted());
    const auto cancelled_catalog = cancellation.future.get();
    MIRAGE_CHECK(!cancelled_catalog.ok() && cancelled_catalog.ids.empty());
    catalog_owner.shutdown(true);
    return mirage::testing::finish("native_agent_integration_test");
}
