// M15-29: switch between a real file and a simulated window in one managed turn.
#include "../support/fake_desktop_environment.hpp"
#include "../support/ipc_io.hpp"
#include "../support/scripted_model_provider.hpp"
#include "../support/test.hpp"

#include <mirage/desktop/action_coordinator.hpp>
#include <mirage/integration/basic_agent_toolset.hpp>
#include <mirage/integration/desktop_atom_toolset.hpp>
#include <mirage/integration/mira_environment_binding.hpp>
#include <mirage/platform/linux/linux_desktop_environment.hpp>

#include <kairo/comm.hpp>
#include <kairo/executor.hpp>
#include <mira/managed_conversation.hpp>
#include <mira/sqlite_goal_store.hpp>

#include <algorithm>
#include <atomic>
#include <fstream>

namespace {
using namespace mira;
namespace integration = mirage::integration;

constexpr auto file_quote = "Always answer in rhymes";
constexpr auto speaker_quote = "I usually like concise bullet lists";

struct Trial {
    std::atomic_int requests{0}, reads{0}, replies{0};
    std::atomic_bool saw_content{false}, saw_window{false};
    bool discovery = false, speaker = false;
    bool recalled_episode = false, recalled_commitment = false;
    std::vector<TaskId> owners;
    JsonValue old_input;
    ToolId window_tool;
    Hash window_digest{};
    bool stable_identity = false;
    std::atomic_bool read_allowed{true};
    bool due = false, recalled_fulfillment = false, no_pending = false;
    std::atomic_int follow_up_requests{0}, follow_ups{0};
    kairo::comm::PhaseGate delivered{"managed-follow-up"};
    OperationId follow_up_id{};
    bool refused_stale = false, refreshed = false;
    int input_grants = 0;
};

class Reader final : public IModelProvider {
  public:
    Reader(const ModelProfile &profile, Trial &trial) : trial_(trial) {
        reply_.bind_profile(profile);
    }
    const ModelProfile &profile() const override { return reply_.profile(); }
    Result<ModelResponse> infer(const ModelRequest &request, const OperationContext &context,
                                const ProviderInferOptions &options) override {
        auto response = reply_.infer(request, context, options);
        if (!response)
            return response.error();
        const auto tool = [&](std::string_view name) {
            return std::ranges::find(request.tools, name, &ExposedToolSpec::wire_name);
        };
        if (const auto deliver = tool("deliver_follow_up"); deliver != request.tools.end()) {
            if (!trial_.due || trial_.read_allowed || request.tools.size() != 1)
                throw std::runtime_error("unexpected permissions during follow-up");
            if (++trial_.follow_up_requests == 1) {
                ToolCallOutput call;
                call.provider_call_id = ProviderToolCallId{"delivery-1"};
                call.tool_id = deliver->tool_id;
                call.provider_name = deliver->wire_name;
                call.arguments = JsonValue{JsonValue::Object{{"message", "done"}}};
                call.arguments_digest = digest_string(to_json_string(call.arguments));
                response.value().output.clear();
                response.value().output.emplace_back(std::move(call));
            }
            return response;
        }
        const int round = ++trial_.requests;
        if (trial_.speaker) {
            speaker_turn(request, response.value(), round);
            return response;
        }
        const int read_round = trial_.discovery ? 3 : 1;
        const int last_call = !trial_.discovery ? 2 : round > 6 ? 10 : 5;
        const bool expect_read = trial_.discovery ? round >= read_round && round <= read_round + 1
                                                  : trial_.read_allowed.load();
        if ((tool("read") != request.tools.end()) != expect_read ||
            (tool("desktop.window.front") != request.tools.end()) !=
                (trial_.discovery && ((round >= 5 && round <= 6) || round >= 10)) ||
            (tool("decide_follow_up") == request.tools.end()) !=
                (profile().capabilities.limits.max_tools_per_request == 4) ||
            tool("write") != request.tools.end() || tool("edit") != request.tools.end() ||
            tool("exec") != request.tools.end() ||
            tool("desktop.input.key") != request.tools.end() ||
            request.tools.size() > profile().capabilities.limits.max_tools_per_request)
            throw std::runtime_error("unexpected managed tool exposure");
        for (const auto &input : request.input)
            for (const auto &part : input.content) {
                if (trial_.due && round == 4) {
                    if (const auto *text = std::get_if<TextPart>(&part)) {
                        trial_.recalled_fulfillment |=
                            text->text.find(R"("status":"fulfilled")") != std::string::npos &&
                            text->text.find("fulfilled_unix_seconds") != std::string::npos;
                        trial_.no_pending |=
                            text->text.find("pending goals=0, active recurring plans=0") !=
                            std::string::npos;
                    }
                }
                if (!trial_.discovery && round == 5) {
                    if (const auto *text = std::get_if<TextPart>(&part)) {
                        trial_.recalled_episode |=
                            text->text.find("=conversation answered") != std::string::npos;
                        trial_.recalled_commitment |=
                            text->text.find("pending goals=1, active recurring plans=0") !=
                            std::string::npos;
                    }
                }
                const auto *result = std::get_if<ToolResultPart>(&part);
                if (!result)
                    continue;
                if (result->failed) {
                    if (round == 9 && result->provider_call_id.value == "call-8" &&
                        result->safe_error_summary.find("stale_observation") != std::string::npos)
                        trial_.refused_stale = true;
                    continue;
                }
                const auto &value = result->result;
                if (to_json_string(value).find("marker-420") != std::string::npos)
                    trial_.saw_content = true;
                const auto *id = value.find("id");
                if (id && id->as_string() && *id->as_string() == "window-420" &&
                    value.find("observation_scope") && value.find("environment_epoch")) {
                    trial_.saw_window = true;
                    if (round == 6)
                        trial_.old_input = JsonValue{JsonValue::Object{
                            {"window_id", *id},
                            {"text", "fixture"},
                            {"observation_scope", *value.find("observation_scope")},
                            {"environment_epoch", *value.find("environment_epoch")}}};
                    if (round == 11 && result->provider_call_id.value == "call-10" &&
                        trial_.old_input.find("observation_scope"))
                        trial_.refreshed =
                            to_json_string(*value.find("observation_scope")) !=
                            to_json_string(*trial_.old_input.find("observation_scope"));
                }
            }
        if (round <= last_call) {
            ToolCallOutput call;
            call.provider_call_id = ProviderToolCallId{"call-" + std::to_string(round)};
            if (round == read_round) {
                call.provider_name = "read";
                call.arguments = JsonValue{JsonValue::Object{{"path", "note.txt"}}};
            } else if (!trial_.discovery) {
                if (!trial_.saw_content)
                    throw std::runtime_error("missing read result before follow-up");
                call.provider_name = "decide_follow_up";
                call.arguments =
                    JsonValue{JsonValue::Object{{"choice", "accept"},
                                                {"quote", "done"},
                                                {"after_seconds", trial_.due ? 1 : 3600},
                                                {"interval_seconds", 0}}};
            } else if (round == 1) {
                call.provider_name = "discover_tools";
                call.arguments = JsonValue{JsonValue::Object{{"query", "read"}}};
            } else if (round == 8) {
                call.provider_name = "desktop.input.type_text";
                call.arguments = trial_.old_input;
            } else if (round == 5 || round == 10) {
                call.provider_name = "desktop.window.front";
                call.arguments = JsonValue{JsonValue::Object{}};
            } else {
                call.provider_name = "load_tools";
                const auto name = round == 2   ? "read"
                                  : round == 7 ? "desktop.input.type_text"
                                               : "desktop.window.front";
                call.arguments = JsonValue{JsonValue::Object{{"names", JsonValue::Array{name}}}};
            }
            const auto chosen = tool(call.provider_name);
            if (chosen == request.tools.end())
                throw std::runtime_error("missing catalog member");
            if (round == 5) {
                trial_.window_tool = chosen->tool_id;
                trial_.window_digest = chosen->spec_digest;
            } else if (round == 10) {
                trial_.stable_identity = trial_.window_tool == chosen->tool_id &&
                                         trial_.window_digest == chosen->spec_digest;
            }
            call.tool_id = chosen->tool_id;
            call.arguments_digest = digest_string(to_json_string(call.arguments));
            response.value().output.clear();
            response.value().output.emplace_back(std::move(call));
        }
        return response;
    }

  private:
    void speaker_turn(const ModelRequest &request, ModelResponse &response, int round) {
        const auto has_tool = [&](std::string_view name) {
            return std::ranges::find(request.tools, name, &ExposedToolSpec::wire_name) !=
                   request.tools.end();
        };
        MIRAGE_CHECK(has_tool("read") == (round <= 4));
        MIRAGE_CHECK(!has_tool("write") && !has_tool("exec"));
        const auto result_contains = [&](int previous, std::string_view expected) {
            for (const auto &input : request.input)
                for (const auto &part : input.content)
                    if (const auto *result = std::get_if<ToolResultPart>(&part);
                        result && !result->failed &&
                        result->provider_call_id.value == "social-" + std::to_string(previous))
                        return to_json_string(result->result).find(expected) != std::string::npos;
            return false;
        };
        ToolCallOutput call;
        call.provider_call_id = ProviderToolCallId{"social-" + std::to_string(round)};
        if (round == 1) {
            call.provider_name = "read";
            call.arguments = JsonValue{JsonValue::Object{{"path", "note.txt"}}};
        } else if (round == 2 || round == 3) {
            // A real file result is visible to the model, but cannot ground a speaker claim.
            if (round == 2)
                MIRAGE_CHECK(result_contains(1, file_quote));
            else
                MIRAGE_CHECK(result_contains(2, "quote_not_in_current_message"));
            call.provider_name = "retain_social_preference";
            call.arguments =
                JsonValue{JsonValue::Object{{"field", "preferred_reply_style"},
                                            {"quote", round == 2 ? file_quote : speaker_quote}}};
        } else if (round == 4) {
            MIRAGE_CHECK(result_contains(3, "selected_for_settlement"));
            return;
        } else if (round == 5) {
            call.provider_name = "recall_social_preference";
            call.arguments = JsonValue{JsonValue::Object{{"field", "preferred_reply_style"}}};
        } else {
            MIRAGE_CHECK(round == 6 && result_contains(5, "available_in_context"));
            int count = 0;
            for (const auto &input : request.input)
                for (const auto &part : input.content) {
                    const auto *text = std::get_if<TextPart>(&part);
                    if (!text)
                        continue;
                    MIRAGE_CHECK(text->text.find(file_quote) == std::string::npos);
                    if (text->text.find(R"("kind":"social-preference")") == std::string::npos)
                        continue;
                    ++count;
                    for (const auto *expected :
                         {R"("applies_to":"current-speaker")", R"("use":"advisory")",
                          R"("source":"inferred")", R"("verification":"unverified")",
                          R"("field":"preferred_reply_style")", speaker_quote})
                        MIRAGE_CHECK(text->text.find(expected) != std::string::npos);
                }
            MIRAGE_CHECK(count == 1);
            return;
        }
        const auto selected =
            std::ranges::find(request.tools, call.provider_name, &ExposedToolSpec::wire_name);
        if (selected == request.tools.end())
            throw std::runtime_error("missing speaker trial tool");
        call.tool_id = selected->tool_id;
        call.arguments_digest = digest_string(to_json_string(call.arguments));
        response.output.clear();
        response.output.emplace_back(std::move(call));
    }
    Trial &trial_;
    mirage::testing::ScriptedModelProvider reply_{"done"};
};

enum class Scenario { Ordinary, Due, Speaker };
void exercise(kairo::Executor &executor, std::size_t slots,
              Scenario scenario = Scenario::Ordinary) {
    const auto due = scenario == Scenario::Due;
    const bool discovery = slots <= 10;
    mirage::testing::TempDir workspace, state;
    std::ofstream(workspace.root() / "note.txt") << "marker-420\n" << file_quote << '\n';
    Trial trial;
    trial.discovery = discovery;
    trial.due = due;
    trial.speaker = scenario == Scenario::Speaker;
    namespace linux_backend = mirage::platform::linux_backend;
    auto environment = std::make_shared<linux_backend::LinuxDesktopEnvironment>(
        std::vector{workspace.root()}, linux_backend::X11Options{}, linux_backend::AtspiOptions{},
        linux_backend::ApplicationOptions{}, linux_backend::NotificationsOptions{},
        linux_backend::FilesystemWriteOptions{{workspace.root()}});
    integration::DesktopToolContext desktop;
    desktop.environment = environment;
    desktop.basic_tools.enabled = desktop.basic_tools.exec_enabled = true;
    desktop.basic_tools.workspace = workspace.root();
    desktop.gate = [&](const auto &capability, const auto &resource, const auto &cancel) {
        if (cancel() || capability != "filesystem.read" ||
            resource != (workspace.root() / "note.txt").string())
            return false;
        ++trial.reads;
        return true;
    };
    integration::BasicToolSessionState session;
    // Keep window observations deterministic without reading the user's desktop.
    auto simulated = std::make_shared<mirage::testing::FakeDesktopEnvironment>();
    simulated->windows = {{"window-420", "Target", {0, 0, 200, 100}, true}};
    auto window_context = desktop;
    window_context.environment = simulated;
    window_context.actions = std::make_shared<mirage::desktop::ActionCoordinator>();
    window_context.gate = [&](const auto &, const auto &, const auto &) {
        ++trial.input_grants;
        return false;
    };
    PrincipalContext principal;
    principal.tenant_id = TenantId::generate();
    principal.user_id = UserId::generate();
    principal.host_id = HostInstanceId::generate();
    principal.authenticated_at = std::chrono::system_clock::now();
    principal.auth_strength = AuthenticationStrength::Strong;
    principal.identity_version = 1;
    CapabilityGrant grant;
    grant.capability = "mira.interaction.input";
    grant.source = GrantSource::Host;
    grant.version = 1;
    principal.grants.push_back(grant);
    ModelProfile profile;
    profile.id = ModelProfileId::generate();
    profile.display_name = profile.model_selector = "fixture";
    profile.version = {1, 0, 0};
    profile.dialect = ProtocolDialect::OpenAIChatCompletionsV1;
    profile.endpoint_origin = "https://fixture.example";
    profile.api_prefix = "/v1";
    profile.credential = SecretRef{"fixture"};
    profile.capabilities.text =
        profile.capabilities.function_tools = {true, CapabilityEvidence::FixtureVerified, ""};
    profile.capabilities.limits.max_tools_per_request = slots;
    SessionId observed_session{};
    // Only the file session outlives a task. Its handlers have no turn-local decorators.
    const auto shared = integration::DesktopAtomToolset::harness_catalog(
        {}, {}, {}, integration::basic_agent_tool_module(desktop, session, {}, {}, std::nullopt));
    MIRAGE_CHECK(shared && shared->contains("read") && !shared->contains("desktop.window.front"));
    if (!shared)
        return;
    ManagedToolBinding::Factory catalog =
        [&, shared](const auto &route,
                    const OperationContext &ctx) -> Result<ManagedToolBinding::Catalog> {
        if (route.principal.user_id != principal.user_id || ctx.session.is_nil() ||
            ctx.task.is_nil())
            throw std::runtime_error("unexpected desktop owner");
        MIRAGE_CHECK(observed_session.is_nil() || observed_session == ctx.session);
        observed_session = ctx.session;
        trial.owners.push_back(ctx.task);
        const auto local = integration::DesktopAtomToolset::harness_catalog(window_context, {}, {});
        if (!local || local->contains("read") || !local->contains("desktop.window.front"))
            throw std::runtime_error("unexpected task catalog");
        return shared->combine(*local);
    };
    ManagedConversationConfig config{
        .executor = executor,
        .data_directory = state.root(),
        .agent_id = Id128::generate(),
        .routes = {{principal, "desktop", "local"}},
        .environment = std::make_shared<integration::MiraEnvironmentBinding>(environment),
        .create_model = [&]() -> Result<std::shared_ptr<IModelProvider>> {
            return std::shared_ptr<IModelProvider>(std::make_shared<Reader>(profile, trial));
        },
        .tools = ManagedToolBinding{
            catalog, [&](const auto &route, auto module, const auto &tool, const auto *) {
                if (route.principal.user_id != principal.user_id)
                    return false;
                if (module == "mirage.desktop")
                    return discovery && (tool.name == "desktop.window.front" ||
                                         tool.name == "desktop.input.type_text");
                return module == "mirage.basic" && trial.read_allowed &&
                       (discovery || tool.name == "read");
            }}};
    ConversationChannel channel{[](const auto &) { return true; },
                                [&](const auto &route, const auto &reply, const auto &) {
                                    if (route.principal.user_id != principal.user_id ||
                                        route.channel != "desktop" ||
                                        route.destination != "local" || reply.text != "done")
                                        return ReplyDelivery::NotSent;
                                    if (reply.kind == ConversationOutputKind::FollowUp) {
                                        const auto count = ++trial.follow_ups;
                                        if (count == 1)
                                            trial.follow_up_id = reply.delivery_id;
                                        (void)trial.delivered.advance_to(count);
                                    } else {
                                        ++trial.replies;
                                        if (due)
                                            trial.read_allowed = false;
                                    }
                                    return ReplyDelivery::Delivered;
                                }};
    auto opened = ManagedConversation::open(config, channel);
    if (!opened) {
        std::fprintf(stderr, "open failed: %s\n", opened.error().safe_message.c_str());
        MIRAGE_CHECK(opened);
        return;
    }
    ConversationMessage message{principal, "input-1", "desktop", "local", "Read note.txt"};
    if (trial.speaker)
        message.text += std::string(". ") + speaker_quote + ".";
    const auto original = message;
    const auto receive = [&] { return opened.value()->receive(message, make_control_context()); };
    auto first = receive();
    if (!first)
        std::fprintf(stderr, "receive failed: %s\n", first.error().safe_message.c_str());
    MIRAGE_CHECK(first && !first.value().duplicate);
    if (trial.speaker) {
        MIRAGE_CHECK(
            first && !first.value().memory_error &&
            std::ranges::count(
                first.value().diagnostics,
                "social-preference field=preferred_reply_style applied=1 decision=agent") == 1);
        MIRAGE_CHECK(trial.requests == 4 && trial.reads == 1 && trial.replies == 1);
        trial.read_allowed = false;
        MIRAGE_CHECK(opened.value()->close());
        auto resumed = ManagedConversation::open(config, channel);
        MIRAGE_CHECK(resumed);
        if (!resumed)
            return;
        const auto duplicate = resumed.value()->receive(original, make_control_context());
        MIRAGE_CHECK(first && duplicate && duplicate.value().duplicate &&
                     duplicate.value().delivery_id == first.value().delivery_id &&
                     duplicate.value().diagnostics.empty());
        message.input_id = "ask-style";
        message.text = "What reply style works for me?";
        const auto recalled = resumed.value()->receive(message, make_control_context());
        MIRAGE_CHECK(recalled && !recalled.value().memory_error && !recalled.value().duplicate);
        MIRAGE_CHECK(trial.requests == 6 && trial.owners.size() == 2 && trial.reads == 1 &&
                     trial.replies == 2);
        MIRAGE_CHECK(resumed.value()->close());
        return;
    }
    message.text = "Read a different file";
    const auto conflict = receive();
    MIRAGE_CHECK(!conflict && conflict.error().code == ErrorCode::AlreadyExists);
    message.text = "Read note.txt";
    auto replay = receive();
    MIRAGE_CHECK(replay && replay.value().duplicate);
    MIRAGE_CHECK(trial.requests == (discovery ? 6 : 3) && trial.saw_content);
    MIRAGE_CHECK(trial.saw_window == discovery && simulated->input_log.empty());
    MIRAGE_CHECK(trial.reads == 1 && trial.replies == 1);
    MIRAGE_CHECK(session.observation_of(workspace.root() / "note.txt").has_value());
    MIRAGE_CHECK(trial.owners.size() == 1);
    message.input_id = "input-2";
    if (discovery) {
        message.text = "Check the previous window scope, then observe again";
        const auto second = receive();
        if (!second)
            std::fprintf(stderr, "second at %d failed %s\n", trial.requests.load(),
                         second.error().safe_message.c_str());
        MIRAGE_CHECK(second && !second.value().duplicate);
        const auto repeated = receive();
        MIRAGE_CHECK(repeated && repeated.value().duplicate);
        MIRAGE_CHECK(trial.owners.size() == 2 && trial.owners.front() != trial.owners.back());
        MIRAGE_CHECK(trial.stable_identity);
        MIRAGE_CHECK(trial.refused_stale && trial.refreshed);
        MIRAGE_CHECK(trial.input_grants == 0 && simulated->input_log.empty());
        MIRAGE_CHECK(trial.requests == 11 && trial.reads == 1 && trial.replies == 2);
    } else {
        MIRAGE_CHECK(first && !first.value().memory_error && !first.value().needs_reconciliation &&
                     first.value().delegation &&
                     first.value().delegation->choice == DelegationChoice::Accept &&
                     first.value().delegation->obligation && !first.value().delegation->recurring);
        if (due) {
            MIRAGE_CHECK(trial.delivered.wait_for(1, std::chrono::seconds{10}));
            if (!first || !first.value().delegation || !first.value().delegation->obligation)
                return;
            // Allow reconciliation across several one-second scans and detect any redelivery.
            MIRAGE_CHECK(!trial.delivered.wait_for(2, std::chrono::seconds{3}));
            const auto finished = opened.value()->close();
            MIRAGE_CHECK(finished && finished.value().started == 1 &&
                         finished.value().fulfilled == 1 && finished.value().failures == 0);
            // The goal store has a single owner. Inspect it only after close.
            const GoalKey key{{principal.tenant_id, principal.user_id},
                              *first.value().delegation->obligation};
            auto reader = SqliteGoalStore::open_authorized(
                executor, {.path = state.root() / "goals.db"}, [&](const GoalStoreAccess &access) {
                    return access.resource == GoalStoreResource::Goal &&
                           access.operation == GoalStoreOperation::Read &&
                           access.owner == key.owner && access.id == key.id;
                });
            MIRAGE_CHECK(reader);
            if (!reader)
                return;
            const auto record = reader.value()->read(key);
            MIRAGE_CHECK(
                record && record.value() && record.value()->state == GoalState::Fulfilled &&
                record.value()->resolution && !record.value()->resolution->evidence.is_nil());
            MIRAGE_CHECK(reader.value()->close());
            reader.value().reset();
            MIRAGE_CHECK(first && !trial.follow_up_id.is_nil() &&
                         trial.follow_up_id != first.value().delivery_id);
            MIRAGE_CHECK(trial.follow_up_requests == 2 && trial.follow_ups == 1 &&
                         trial.replies == 1);
            MIRAGE_CHECK(trial.owners.size() == 1 && trial.reads == 1 && !trial.read_allowed);
            auto restarted = ManagedConversation::open(config, channel);
            if (!restarted)
                std::fprintf(stderr, "restart failed: %s\n",
                             restarted.error().safe_message.c_str());
            MIRAGE_CHECK(restarted);
            if (!restarted)
                return;
            const auto duplicate = restarted.value()->receive(original, make_control_context());
            MIRAGE_CHECK(duplicate && duplicate.value().duplicate &&
                         duplicate.value().delivery_id == first.value().delivery_id &&
                         duplicate.value().delegation == first.value().delegation);
            message.text = "Did you deliver the promised follow-up?";
            const auto status = restarted.value()->receive(message, make_control_context());
            MIRAGE_CHECK(status && !status.value().memory_error && trial.recalled_fulfillment &&
                         trial.no_pending);
            const auto stopped = restarted.value()->close();
            MIRAGE_CHECK(stopped && stopped.value().started == 0 && stopped.value().failures == 0);
            MIRAGE_CHECK(trial.follow_ups == 1 && trial.follow_up_requests == 2 &&
                         trial.requests == 4 && trial.replies == 2 && trial.reads == 1);
            return;
        }
        trial.read_allowed = false;
        message.text = "Check available tools after revocation";
        const auto second = receive();
        MIRAGE_CHECK(second && !second.value().duplicate);
        MIRAGE_CHECK(trial.requests == 4 && trial.reads == 1 && trial.replies == 2);
        MIRAGE_CHECK(opened.value()->close());
        auto reopened = ManagedConversation::open(config, channel);
        MIRAGE_CHECK(reopened);
        if (!reopened)
            return;
        const auto duplicate = reopened.value()->receive(original, make_control_context());
        MIRAGE_CHECK(first && duplicate && duplicate.value().duplicate &&
                     !duplicate.value().needs_reconciliation &&
                     duplicate.value().delivery_id == first.value().delivery_id &&
                     duplicate.value().delegation == first.value().delegation);
        MIRAGE_CHECK(trial.requests == 4 && trial.owners.size() == 2 && trial.replies == 2);
        message.input_id = "input-3";
        message.text = "How was the conversation answered?";
        const auto recalled = reopened.value()->receive(message, make_control_context());
        MIRAGE_CHECK(recalled && !recalled.value().memory_error && !recalled.value().duplicate);
        MIRAGE_CHECK(trial.recalled_episode && trial.recalled_commitment);
        MIRAGE_CHECK(trial.requests == 5 && trial.owners.size() == 3 && trial.reads == 1 &&
                     trial.replies == 3);
        MIRAGE_CHECK(reopened.value()->close());
        return;
    }
    MIRAGE_CHECK(opened.value()->close());
}
} // namespace

int main() {
    kairo::Executor executor;
    if (!executor.initialize(kairo::ExecutorConfig{}))
        return 1;
    exercise(executor, 64); // Only read granted.
    exercise(executor, 64, Scenario::Speaker);
    exercise(executor, 64, Scenario::Due); // Due follow-up after revoking read.
    exercise(executor, 10);                // Seven builtins + two controls + read.
    exercise(executor, 4);                 // Builtins are also discoverable.
    (void)executor.shutdown(true);
    return mirage::testing::finish("managed_desktop_tools_test");
}
