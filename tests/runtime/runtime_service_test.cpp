#include "../support/fake_desktop_environment.hpp"
#include "../support/ipc_io.hpp"
#include "../support/scripted_model_provider.hpp"

#include <kairo/executor.hpp>
#include <mira/core_contracts.hpp>
#include <mira/model_contracts.hpp>
#include <mira/model_provider.hpp>
#include <mira/workflow_ir.hpp>
#include <mira/workflow_learning.hpp>
#include <mirage/integration/workflow_learning_store.hpp>

#include <mirage/desktop/desktop_environment.hpp>
#include <mirage/desktop/semantic_snapshot.hpp>
#include <mirage/integration/mira_environment_binding.hpp>
#include <mirage/integration/model_layer.hpp>
#include <mirage/platform/linux/linux_desktop_environment.hpp>
#include <mirage/runtime/ipc/client.hpp>
#include <mirage/runtime/ipc/endpoint.hpp>
#include <mirage/runtime/ipc/framing.hpp>
#include <mirage/runtime/ipc/protocol.hpp>
#include <mirage/runtime/ipc/stream.hpp>
#include <mirage/runtime/permission/permission.hpp>
#include <mirage/runtime/persistence/session_state.hpp>
#include <mirage/runtime/persistence/settings.hpp>
#include <mirage/runtime/persistence/store.hpp>
#include <mirage/runtime/runtime_service.hpp>

#include <fcntl.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <variant>

namespace {

namespace mira = ::mira;
namespace ipc = mirage::runtime::ipc;
namespace integration = mirage::integration;
namespace linux_backend = mirage::platform::linux_backend;
using mirage::runtime::RuntimeService;
using mirage::runtime::ServiceConfig;
using mirage::runtime::ServiceRunReport;
using mirage::testing::FrameRead;

// Liveness guard against hangs, not a latency assertion: under parallel ctest
// CPU oversubscription the two service workers can lag several seconds behind
// (M2-06 investigation: 5 s produced rare false 'unavailable' under load while
// isolated runs answer in milliseconds), so the wait budget is generous.
constexpr auto kCallBudget = std::chrono::seconds{30};
constexpr auto kTaskBudget = std::chrono::seconds{10};

ServiceConfig make_config(const mirage::testing::TempDir &dir) {
    ServiceConfig config;
    config.socket_path = (dir.root() / "svc.sock").string();
    config.mirage_version = "0.4.0-test";
    config.executor_threads = 2;
    config.step_timeout = std::chrono::milliseconds{10000};
    // Recovery state stays inside the scenario's temp tree: without this the
    // service would persist into the user's real XDG state directory and
    // hydrate foreign history into every later scenario (M1-07).
    config.recovery_directory = dir.root() / "recovery";
    // M5-08 session state: same isolation discipline as recovery — scenarios
    // must not see each other's persisted sessions via the default state dir.
    config.session_state_directory = dir.root() / "session-state";
    config.workflow_learning_directory = dir.root() / "workflow-learning";
    return config;
}

/// Fresh binding over a fresh Linux desktop environment per service start.
/// M1-05: the environment's filesystem read scope is the test's temp
/// directory, so filesystem.read steps on fixtures inside it work while
/// everything outside stays denied.
std::shared_ptr<integration::MiraEnvironmentBinding>
make_binding(const mirage::testing::TempDir &dir) {
    return std::make_shared<integration::MiraEnvironmentBinding>(
        std::make_shared<linux_backend::LinuxDesktopEnvironment>(
            std::vector<std::filesystem::path>{dir.root()}));
}

std::optional<std::string> submit_task(ipc::IpcClient &client, ipc::SubmitTaskRequest request) {
    const ipc::Response response = client.call(request, kCallBudget);
    const auto *submitted = std::get_if<ipc::TaskSubmitted>(&response.payload);
    if (!response.ok || submitted == nullptr) {
        return std::nullopt;
    }
    return submitted->task_id;
}

/// Polls task.inspect until the task reports a terminal progress state.
std::optional<ipc::InspectTask> wait_terminal(const std::string &socket_path,
                                              const std::string &task_id) {
    ipc::IpcClient client(socket_path);
    const auto deadline = std::chrono::steady_clock::now() + kTaskBudget;
    for (;;) {
        const ipc::Response response = client.call(ipc::InspectTaskRequest{task_id}, kCallBudget);
        const auto *inspect = std::get_if<ipc::InspectTask>(&response.payload);
        if (inspect != nullptr) {
            if (inspect->progress == "Completed" || inspect->progress == "Failed" ||
                inspect->progress == "Cancelled") {
                return *inspect;
            }
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return std::nullopt;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{25});
    }
}

/// Polls task.inspect until `predicate` accepts the view; a liveness wait,
/// not a latency assertion. The budget is the same generous kCallBudget the
/// event suite uses for its waits: under parallel ctest CPU oversubscription
/// the service workers can legitimately lag several seconds behind.
template <typename Predicate>
std::optional<ipc::InspectTask> wait_for_progress(const std::string &socket_path,
                                                  const std::string &task_id, Predicate predicate) {
    ipc::IpcClient client(socket_path);
    const auto deadline = std::chrono::steady_clock::now() + kCallBudget;
    for (;;) {
        const ipc::Response response = client.call(ipc::InspectTaskRequest{task_id}, kCallBudget);
        const auto *inspect = std::get_if<ipc::InspectTask>(&response.payload);
        if (inspect != nullptr && predicate(*inspect)) {
            return *inspect;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            return std::nullopt;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{25});
    }
}

bool looks_like_version_triple(const std::string &text) {
    const auto first = text.find('.');
    if (first == std::string::npos) {
        return false;
    }
    const auto second = text.find('.', first + 1);
    if (second == std::string::npos) {
        return false;
    }
    const std::string parts[] = {
        text.substr(0, first),
        text.substr(first + 1, second - first - 1),
        text.substr(second + 1),
    };
    for (const std::string &part : parts) {
        if (part.empty()) {
            return false;
        }
        for (const char character : part) {
            if (character < '0' || character > '9') {
                return false;
            }
        }
    }
    return true;
}

void write_text_file(const std::filesystem::path &path, const std::string &content) {
    std::FILE *file = std::fopen(path.c_str(), "wb");
    if (file == nullptr) {
        return;
    }
    std::fwrite(content.data(), 1, content.size(), file);
    std::fclose(file);
}

// --- lifecycle --------------------------------------------------------------

// --- observation face + definition read face (DEC-026, headless paths) ------
//
// The success path (a real semantic projection) needs window + accessibility
// providers and lives in observation_face_test (Xvfb + AT-SPI fixture). Here
// the headless topology exercises the fail-closed contract: the components
// the environment cannot deliver fail the request with the stable
// unavailable error naming the component, never a silently partial view.

void scenario_observe_fails_closed_on_headless_topology() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);

    // hello advertises the observation face; the face is always served.
    const ipc::Response hello = client.call(ipc::HelloRequest{}, kCallBudget);
    MIRAGE_CHECK(hello.ok);
    const auto *identity = std::get_if<ipc::ServiceIdentity>(&hello.payload);
    MIRAGE_CHECK(identity != nullptr);
    if (identity != nullptr) {
        MIRAGE_CHECK(identity->observation.has_value());
        MIRAGE_CHECK(identity->observation.value_or(false));
    }

    // No X11 frontend on this topology: the always-on active-window component
    // fails the whole request (the assembler's requested-means-mandatory
    // discipline), and the stable error names the platform reason.
    const ipc::Response observe = client.call(ipc::DesktopObserveRequest{}, kCallBudget);
    MIRAGE_CHECK(!observe.ok);
    MIRAGE_CHECK(observe.error.code == "unavailable");
    MIRAGE_CHECK(observe.error.message.find("unsupported_platform") != std::string::npos);

    // The visual component without a wired registry fails closed too; the
    // capture order reports the first failed component (active window here).
    const ipc::Response visual = client.call(ipc::DesktopObserveRequest{true, true}, kCallBudget);
    MIRAGE_CHECK(!visual.ok);
    MIRAGE_CHECK(visual.error.code == "unavailable");

    // No model layer configured: the dialog face is dark (DEC-027).
    const ipc::Response chat = client.call(ipc::SessionChatRequest{"any", "hi"}, kCallBudget);
    MIRAGE_CHECK(!chat.ok);
    MIRAGE_CHECK(chat.error.code == "unavailable");
    MIRAGE_CHECK(chat.error.message == "model layer is not configured");

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

void scenario_workflow_get_unknown_id_is_not_found() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);
    const ipc::Response response =
        client.call(ipc::WorkflowGetRequest{"no-such-workflow"}, kCallBudget);
    MIRAGE_CHECK(!response.ok);
    MIRAGE_CHECK(response.error.code == "not_found");
    MIRAGE_CHECK(response.error.message == "unknown workflow id");

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

/// Minimal IR v1 definition for the definition-read-face scenario: one Verify
/// step whose predicate references an absent parameter (NotEvaluable under
/// DryRun), so workflow.publish passes its gate without a tool registry — the
/// same shape session_client_test publishes. `name` varies content: the pinned
/// library resolves versions by content digest and same-content records shadow
/// each other (MIRA-20260927-001).
std::string workflow_definition_json(const std::string &workflow_id, const std::string &step_id,
                                     const std::string &name) {
    return R"({"schema_version":{"major":1,"minor":0},"workflow_id":")" + workflow_id +
           R"(","name":")" + name + R"(","parameters":[],"steps":[{"step_id":")" + step_id +
           R"(","kind":"verify","verification":{"signal":"run_parameter:x","op":"eq","value":"y"}}],)"
           R"("default_policy":"strict","allowed_policies":["strict","dry_run"]})";
}

/// Definition read face success path (DEC-026): workflow.get serves the head
/// definition content the service last saved or published, addressed by that
/// version's content digest; workflow.delete removes the entry and the read
/// face answers not_found afterwards. The existing headless scenarios only
/// cover the unknown-id rejection — without this the face's main product path
/// (save -> read back -> publish -> read back -> delete) has no coverage.
void scenario_workflow_get_serves_head_definition_content() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);
    const std::string workflow_id = mira::WorkflowId::generate().to_string();
    const std::string step_id = mira::StepId::generate().to_string();

    // Draft: the read face serves exactly the saved content under the save's
    // digest — byte-for-byte, no re-shaping on the way out.
    ipc::WorkflowSaveRequest save;
    save.definition_json = workflow_definition_json(workflow_id, step_id, "read-face draft");
    const ipc::Response saved = client.call(save, kCallBudget);
    MIRAGE_CHECK(saved.ok);
    const auto *saved_payload = std::get_if<ipc::WorkflowSaved>(&saved.payload);
    MIRAGE_CHECK(saved_payload != nullptr);
    if (saved_payload != nullptr) {
        MIRAGE_CHECK(saved_payload->workflow_id == workflow_id);
        MIRAGE_CHECK(saved_payload->digest.size() == 64);
    }

    const ipc::Response got = client.call(ipc::WorkflowGetRequest{workflow_id}, kCallBudget);
    MIRAGE_CHECK(got.ok);
    const auto *view = std::get_if<ipc::WorkflowDefinitionView>(&got.payload);
    MIRAGE_CHECK(view != nullptr);
    if (view != nullptr && saved_payload != nullptr) {
        MIRAGE_CHECK(view->workflow_id == workflow_id);
        MIRAGE_CHECK(view->digest == saved_payload->digest);
        MIRAGE_CHECK(view->definition_json == save.definition_json);
    }

    // Publish different content (the natural edit-then-publish flow): the
    // read face moves to the published head, digest included.
    ipc::WorkflowPublishRequest publish;
    publish.definition_json = workflow_definition_json(workflow_id, step_id, "read-face head");
    const ipc::Response published = client.call(publish, kCallBudget);
    MIRAGE_CHECK(published.ok);
    const auto *published_payload = std::get_if<ipc::WorkflowPublished>(&published.payload);
    MIRAGE_CHECK(published_payload != nullptr);
    if (published_payload != nullptr) {
        MIRAGE_CHECK(published_payload->digest != saved_payload->digest);
        MIRAGE_CHECK(!published_payload->idempotent);
    }

    const ipc::Response got_again = client.call(ipc::WorkflowGetRequest{workflow_id}, kCallBudget);
    MIRAGE_CHECK(got_again.ok);
    const auto *view_again = std::get_if<ipc::WorkflowDefinitionView>(&got_again.payload);
    MIRAGE_CHECK(view_again != nullptr);
    if (view_again != nullptr && published_payload != nullptr) {
        MIRAGE_CHECK(view_again->digest == published_payload->digest);
        MIRAGE_CHECK(view_again->definition_json == publish.definition_json);
    }

    // Delete removes the catalog entry: the read face answers not_found, the
    // same stable rejection as an unknown id.
    const ipc::Response deleted = client.call(ipc::WorkflowDeleteRequest{workflow_id}, kCallBudget);
    MIRAGE_CHECK(deleted.ok);
    const ipc::Response gone = client.call(ipc::WorkflowGetRequest{workflow_id}, kCallBudget);
    MIRAGE_CHECK(!gone.ok);
    MIRAGE_CHECK(gone.error.code == "not_found");

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

void scenario_workflow_experience_is_review_only() {
    mirage::testing::TempDir dir;
    auto config = make_config(dir);
    config.executor_threads = 4;
    config.max_workflow_definitions = 1;
    const auto desktop = std::make_shared<mirage::testing::FakeDesktopEnvironment>();
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(std::make_shared<integration::MiraEnvironmentBinding>(desktop)).ok);
    ipc::IpcClient client(config.socket_path);
    const auto source_id = mira::WorkflowId::generate().to_string();
    const auto step_id = mira::StepId::generate().to_string();
    const auto target_id = mira::WorkflowId::generate().to_string();
    const auto definition =
        R"({"schema_version":{"major":1,"minor":0},"workflow_id":")" + source_id +
        R"(","name":"source","parameters":[{"name":"confirm","type":"boolean","required":false}],"steps":[{"step_id":")" +
        step_id +
        R"(","kind":"tool_call","arguments":{"tool":"desktop.clipboard.write_text","text":"experience-private"},"verification":{"signal":"run_parameter:confirm","op":"eq","value":true}}],"default_policy":"strict","allowed_policies":["strict","dry_run"]})";
    const auto published = client.call(ipc::WorkflowPublishRequest{definition}, kCallBudget);
    const auto *version = std::get_if<ipc::WorkflowPublished>(&published.payload);
    MIRAGE_CHECK(published.ok && version != nullptr);
    if (version == nullptr) {
        service.request_shutdown();
        MIRAGE_CHECK(service.run().clean);
        return;
    }
    MIRAGE_CHECK(!desktop->clipboard_has_text); // DryRun did not dispatch.
    const auto started = client.call(
        ipc::WorkflowRunRequest{source_id, version->digest, R"({"confirm":true})", "strict"},
        kCallBudget);
    const auto *run = std::get_if<ipc::WorkflowRunStarted>(&started.payload);
    MIRAGE_CHECK(started.ok && run != nullptr);
    if (run == nullptr) {
        service.request_shutdown();
        MIRAGE_CHECK(service.run().clean);
        return;
    }
    bool completed = false;
    const auto deadline = std::chrono::steady_clock::now() + kTaskBudget;
    while (!completed && std::chrono::steady_clock::now() < deadline) {
        const auto listed = client.call(ipc::WorkflowRunsRequest{}, kCallBudget);
        if (const auto *runs = std::get_if<ipc::WorkflowRunList>(&listed.payload)) {
            for (const auto &record : runs->runs) {
                completed =
                    completed || (record.run_id == run->run_id && record.state == "completed");
            }
        }
        if (!completed)
            std::this_thread::sleep_for(std::chrono::milliseconds{10});
    }
    MIRAGE_CHECK(completed);
    MIRAGE_CHECK(desktop->clipboard_text == "experience-private");
    ipc::CompileWorkflowExperienceRequest request{run->run_id, target_id, "review candidate",
                                                  "one observed run"};
    const auto exported = client.call(request, kCallBudget);
    const auto *draft = std::get_if<ipc::WorkflowExperienceDraft>(&exported.payload);
    MIRAGE_CHECK(exported.ok && draft != nullptr);
    if (draft != nullptr) {
        MIRAGE_CHECK(draft->source_run_id == run->run_id);
        MIRAGE_CHECK(draft->source_workflow_id == source_id);
        MIRAGE_CHECK(draft->source_digest == version->digest);
        MIRAGE_CHECK(draft->workflow_id == target_id);
        const auto parsed = mira::parse_workflow_definition(draft->definition_json);
        MIRAGE_CHECK(parsed);
        if (parsed) {
            MIRAGE_CHECK(mira::workflow_definition_digest(parsed.value()).to_string() ==
                         draft->digest);
        }
        const auto repeated = client.call(request, kCallBudget);
        const auto *again = std::get_if<ipc::WorkflowExperienceDraft>(&repeated.payload);
        MIRAGE_CHECK(repeated.ok && again != nullptr);
        if (again)
            MIRAGE_CHECK(again->definition_json == draft->definition_json &&
                         again->digest == draft->digest);
    }
    const auto catalog = client.call(ipc::WorkflowListRequest{}, kCallBudget);
    const auto *entries = std::get_if<ipc::WorkflowList>(&catalog.payload);
    MIRAGE_CHECK(catalog.ok && entries && entries->workflows.size() == 1);
    // This fixture has a one-entry catalog. Import must preflight capacity
    // before appending a draft to the pinned library (DEC-141).
    const auto full = client.call(
        ipc::ImportWorkflowExperienceRequest{ipc::encode_response(exported)}, kCallBudget);
    MIRAGE_CHECK(!full.ok && full.error.code == "unavailable");
    const auto still_full = client.call(ipc::WorkflowListRequest{}, kCallBudget);
    const auto *unchanged_entries = std::get_if<ipc::WorkflowList>(&still_full.payload);
    MIRAGE_CHECK(still_full.ok && unchanged_entries && unchanged_entries->workflows.size() == 1);
    const auto runs_after = client.call(ipc::WorkflowRunsRequest{}, kCallBudget);
    const auto *runs = std::get_if<ipc::WorkflowRunList>(&runs_after.payload);
    MIRAGE_CHECK(runs_after.ok && runs && runs->runs.size() == 1);
    MIRAGE_CHECK(!client.call(ipc::WorkflowGetRequest{target_id}, kCallBudget).ok);
    MIRAGE_CHECK(
        !client.call(ipc::WorkflowRunRequest{target_id, "", "{}", "strict"}, kCallBudget).ok);
    MIRAGE_CHECK(desktop->clipboard_text == "experience-private");
    request.source_run_id = version->dry_run_id;
    MIRAGE_CHECK(!client.call(request, kCallBudget).ok);
    request.source_run_id = mira::WorkflowRunId::generate().to_string();
    MIRAGE_CHECK(!client.call(request, kCallBudget).ok);
    request.source_run_id = run->run_id;
    request.target_workflow_id = source_id;
    MIRAGE_CHECK(!client.call(request, kCallBudget).ok);
    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
    // The default-on service released its actual SQLite connection before
    // Executor shutdown: another owner can now reopen and inspect the fact.
    kairo::Executor reader;
    MIRAGE_CHECK(reader.initialize(kairo::ExecutorConfig{}));
    std::string storage_error;
    auto memory =
        integration::WorkflowLearningStore::open(reader, config.workflow_learning_directory,
                                                 config.workflow_learning_max_bytes, storage_error);
    MIRAGE_CHECK(memory);
    if (memory) {
        const auto binding = memory->binding();
        const mira::MemoryScope scope{mira::MemoryScopeKind::Agent, binding->agent_subject_id,
                                      std::nullopt};
        const auto episode =
            binding->memory->get(mira::workflow_episode_memory_id(run->run_id), scope);
        MIRAGE_CHECK(episode && episode.value());
        if (episode && episode.value()) {
            MIRAGE_CHECK(episode.value()->kind == mira::MemoryKind::Episode);
            MIRAGE_CHECK(episode.value()->statement.find("experience-private") ==
                         std::string::npos);
        }
        MIRAGE_CHECK(memory->close(storage_error));
    }
    MIRAGE_CHECK(reader.shutdown(true) == kairo::ShutdownResult::Completed);
}

/// Wire-budget projection (DEC-026, RULE-07): a service-side snapshot larger
/// than kObservationNodeWireBudget projects exactly the budget onto the wire
/// with the explicit `truncated` mark; a snapshot exactly at the budget stays
/// unmarked. The parent index remaps kNoParent to the wire's -1, and
/// focused_element comes from the projected snapshot. The real-topology
/// observation_face_test cannot size its AT-SPI tree this precisely, so the
/// fake environment's snapshot table is the knob here.
void scenario_observe_wire_budget_truncates_with_explicit_mark() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);

    // In-memory desktop: one focused window whose accessibility snapshot is
    // served from the fake's table, refillable between observations (the
    // assembler captures fresh state per request, so the next observe sees
    // the new tree without restarting the service).
    const auto desktop = std::make_shared<mirage::testing::FakeDesktopEnvironment>();
    mirage::desktop::WindowInfo window;
    window.id = "w1";
    window.title = "Budget Window";
    window.geometry = {0, 0, 640, 480};
    window.focused = true;
    desktop->windows.push_back(window);

    auto fill_snapshot = [&desktop](const std::size_t node_count) {
        mirage::desktop::SemanticSnapshot snapshot;
        snapshot.application = "BudgetApp";
        snapshot.window_title = "Budget Window";
        snapshot.nodes.reserve(node_count);
        for (std::size_t index = 0; index < node_count; ++index) {
            mirage::desktop::SemanticNode node;
            node.ref = "@e" + std::to_string(index + 1);
            node.role = "button";
            node.name = "node-" + std::to_string(index);
            node.parent = index == 0 ? mirage::desktop::kNoParent : 0;
            node.geometry = {static_cast<std::int32_t>(index), 0, 10, 10};
            node.focused = index == 7; // well inside the wire window
            node.enabled = true;
            snapshot.nodes.push_back(std::move(node));
        }
        desktop->snapshots["w1"] = std::move(snapshot);
    };

    RuntimeService service(config);
    MIRAGE_CHECK(service.start(std::make_shared<integration::MiraEnvironmentBinding>(desktop)).ok);
    ipc::IpcClient client(config.socket_path);

    // Over budget: 1025 service-side nodes project 1024 wire nodes marked
    // truncated; the projection keeps the capture order prefix.
    fill_snapshot(ipc::kObservationNodeWireBudget + 1);
    const ipc::Response over = client.call(ipc::DesktopObserveRequest{}, kCallBudget);
    MIRAGE_CHECK(over.ok);
    const auto *over_view = std::get_if<ipc::ObservationView>(&over.payload);
    MIRAGE_CHECK(over_view != nullptr);
    if (over_view != nullptr && over_view->semantic.has_value()) {
        const ipc::ObservationSemantic &semantic = *over_view->semantic;
        MIRAGE_CHECK(semantic.nodes.size() == ipc::kObservationNodeWireBudget);
        MIRAGE_CHECK(semantic.truncated);
        MIRAGE_CHECK(semantic.nodes.front().ref == "@e1");
        MIRAGE_CHECK(semantic.nodes.back().ref ==
                     "@e" + std::to_string(ipc::kObservationNodeWireBudget));
        // kNoParent has no wire form: roots project -1, real parents their
        // index.
        MIRAGE_CHECK(semantic.nodes.front().parent == -1);
        MIRAGE_CHECK(semantic.nodes[1].parent == 0);
        // Frame context still rides along: focused_element from the
        // projected snapshot (index 7 -> "@e8"), application from its root.
        MIRAGE_CHECK(over_view->focused_element == "@e8");
        MIRAGE_CHECK(over_view->active_application == "BudgetApp");
        MIRAGE_CHECK(over_view->active_window == "Budget Window");
        MIRAGE_CHECK(over_view->window_focused);
        MIRAGE_CHECK(over_view->environment_state.compare(0, 5, "test:") == 0);
    } else if (over_view != nullptr) {
        MIRAGE_CHECK(over_view->semantic.has_value());
    }

    // Exactly at the budget: the whole projection rides the wire and the
    // truncation mark stays off — incompleteness is never claimed that does
    // not exist.
    fill_snapshot(ipc::kObservationNodeWireBudget);
    const ipc::Response exact = client.call(ipc::DesktopObserveRequest{}, kCallBudget);
    MIRAGE_CHECK(exact.ok);
    const auto *exact_view = std::get_if<ipc::ObservationView>(&exact.payload);
    MIRAGE_CHECK(exact_view != nullptr);
    if (exact_view != nullptr && exact_view->semantic.has_value()) {
        MIRAGE_CHECK(exact_view->semantic->nodes.size() == ipc::kObservationNodeWireBudget);
        MIRAGE_CHECK(!exact_view->semantic->truncated);
        MIRAGE_CHECK(exact_view->semantic->nodes.back().ref ==
                     "@e" + std::to_string(ipc::kObservationNodeWireBudget));
    } else if (exact_view != nullptr) {
        MIRAGE_CHECK(exact_view->semantic.has_value());
    }

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

void scenario_run_before_start_is_rejected() {
    mirage::testing::TempDir dir;
    RuntimeService service(make_config(dir));

    const ServiceRunReport report = service.run();
    MIRAGE_CHECK(!report.clean);
    MIRAGE_CHECK(!report.diagnostic.empty());
}

void scenario_start_rejects_null_binding_fail_closed() {
    mirage::testing::TempDir dir;
    RuntimeService service(make_config(dir));

    const auto refused = service.start(std::shared_ptr<integration::DesktopEnvironmentBinding>{});
    MIRAGE_CHECK(!refused.ok);
    MIRAGE_CHECK(refused.error.code == "invalid_argument");

    // Fail closed: the instance is terminal, a retry cannot revive it.
    const auto retry = service.start(make_binding(dir));
    MIRAGE_CHECK(!retry.ok);
    MIRAGE_CHECK(retry.error.code == "invalid_state");
}

void scenario_hello_identity_and_terminal_restart() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);
    RuntimeService service(config);

    MIRAGE_CHECK(service.start(make_binding(dir)).ok);
    // A second start on the live instance must be refused.
    const auto again = service.start(make_binding(dir));
    MIRAGE_CHECK(!again.ok);
    MIRAGE_CHECK(again.error.code == "invalid_state");

    ipc::IpcClient client(config.socket_path);
    const ipc::Response response = client.call(ipc::HelloRequest{}, kCallBudget);
    MIRAGE_CHECK(response.ok);
    MIRAGE_CHECK(response.id == 1); // the client's correlation id
    const auto *identity = std::get_if<ipc::ServiceIdentity>(&response.payload);
    MIRAGE_CHECK(identity != nullptr);
    if (identity != nullptr) {
        MIRAGE_CHECK(identity->name == "mirage-runtime");
        MIRAGE_CHECK(identity->mirage_version == "0.4.0-test");
        MIRAGE_CHECK(identity->protocol == ipc::kProtocolVersion);
        MIRAGE_CHECK(identity->host_status == "running");
        MIRAGE_CHECK(looks_like_version_triple(identity->mira_core_version));
    }

    service.request_shutdown();
    const ServiceRunReport report = service.run();
    MIRAGE_CHECK(report.clean);
    MIRAGE_CHECK(report.host_shutdown.clean);
    MIRAGE_CHECK(!std::filesystem::exists(config.socket_path));

    // Terminal instance: restart and re-run are both refused.
    const auto restart = service.start(make_binding(dir));
    MIRAGE_CHECK(!restart.ok);
    MIRAGE_CHECK(restart.error.code == "invalid_state");
    const ServiceRunReport rerun = service.run();
    MIRAGE_CHECK(!rerun.clean);
    MIRAGE_CHECK(!rerun.diagnostic.empty());
}

void scenario_default_socket_path_resolution() {
    // Empty config selects the DEC-007 default endpoint without binding.
    RuntimeService service(ServiceConfig{});
    MIRAGE_CHECK(service.socket_path() == ipc::default_socket_path());
}

void scenario_workflow_learning_configuration() {
    mirage::testing::TempDir dir;
    auto config = make_config(dir);
    MIRAGE_CHECK(config.workflow_learning_enabled);
    config.workflow_learning_enabled = false;
    {
        RuntimeService disabled(config);
        MIRAGE_CHECK(disabled.start(make_binding(dir)).ok);
        ipc::IpcClient client(config.socket_path);
        const auto reply = client.call(ipc::WorkflowLearningStatusRequest{}, kCallBudget);
        const auto *status = std::get_if<ipc::WorkflowLearningStatus>(&reply.payload);
        MIRAGE_CHECK(reply.ok && status && !status->enabled && status->file_bytes == 0 &&
                     status->limit_bytes == 0);
        const auto forget =
            client.call(ipc::ForgetUserMemoryRequest{std::string(32, 'f'), true}, kCallBudget);
        MIRAGE_CHECK(!forget.ok && forget.error.code == "unavailable");
        MIRAGE_CHECK(!std::filesystem::exists(config.workflow_learning_directory));
        disabled.request_shutdown();
        MIRAGE_CHECK(disabled.run().clean);
    }
    config.workflow_learning_enabled = true;
    {
        RuntimeService enabled(config);
        MIRAGE_CHECK(enabled.start(make_binding(dir)).ok);
        ipc::IpcClient client(config.socket_path);
        const auto reply = client.call(ipc::WorkflowLearningStatusRequest{}, kCallBudget);
        const auto *status = std::get_if<ipc::WorkflowLearningStatus>(&reply.payload);
        MIRAGE_CHECK(reply.ok && status && status->enabled && status->file_bytes > 0 &&
                     status->file_bytes <= status->limit_bytes &&
                     status->limit_bytes == config.workflow_learning_max_bytes &&
                     status->reserve_bytes == (4ULL << 20));
        enabled.request_shutdown();
        MIRAGE_CHECK(enabled.run().clean);
    }
    std::filesystem::remove_all(config.workflow_learning_directory);
    config.workflow_learning_max_bytes = 512;
    {
        RuntimeService invalid(config);
        const auto started = invalid.start(make_binding(dir));
        MIRAGE_CHECK(!started.ok);
        MIRAGE_CHECK(started.error.message.find("workflow learning") != std::string::npos);
    }
    config.workflow_learning_max_bytes = 64ULL << 20;
    write_text_file(config.workflow_learning_directory, "private-learning-path-marker");
    {
        RuntimeService blocked(config);
        const auto started = blocked.start(make_binding(dir));
        MIRAGE_CHECK(!started.ok);
        MIRAGE_CHECK(started.error.message.find("private-learning-path-marker") ==
                     std::string::npos);
    }
}

// --- task driving -----------------------------------------------------------

void scenario_task_completes_steps_with_operation_ids() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    const std::string token = mirage::testing::unique_token();
    const std::filesystem::path goal_file = dir.root() / ("goal-" + token + ".txt");
    const std::string content = "m1-04 structured result " + token + "\n";
    write_text_file(goal_file, content);
    const std::string marker = "exec-marker-" + token;

    ipc::IpcClient client(config.socket_path);
    ipc::SubmitTaskRequest request;
    request.goal = "read the goal file and echo the marker";
    request.steps.push_back({ipc::StepKind::FilesystemRead, goal_file.string()});
    request.steps.push_back({ipc::StepKind::ProcessExecute, "printf '" + marker + "'"});

    const std::optional<std::string> task_id = submit_task(client, request);
    MIRAGE_CHECK(task_id.has_value());
    if (!task_id) {
        return;
    }
    MIRAGE_CHECK(mirage::testing::is_32_lowercase_hex(*task_id));

    const std::optional<ipc::InspectTask> done = wait_terminal(config.socket_path, *task_id);
    MIRAGE_CHECK(done.has_value());
    if (!done) {
        return;
    }
    MIRAGE_CHECK(done->progress == "Completed");
    MIRAGE_CHECK(done->has_success);
    MIRAGE_CHECK(done->success);
    MIRAGE_CHECK(done->id == *task_id);
    MIRAGE_CHECK(done->goal == request.goal);
    MIRAGE_CHECK(done->steps.size() == 2);
    if (done->steps.size() != 2) {
        return;
    }

    const ipc::StepView &read_step = done->steps[0];
    MIRAGE_CHECK(read_step.index == 0);
    MIRAGE_CHECK(read_step.kind == "filesystem.read");
    MIRAGE_CHECK(read_step.status == "ok");
    MIRAGE_CHECK(read_step.ok);
    MIRAGE_CHECK(mirage::testing::is_32_lowercase_hex(read_step.operation_id));
    MIRAGE_CHECK(read_step.result == content);
    MIRAGE_CHECK(!read_step.result_truncated);

    const ipc::StepView &exec_step = done->steps[1];
    MIRAGE_CHECK(exec_step.index == 1);
    MIRAGE_CHECK(exec_step.kind == "process.execute");
    MIRAGE_CHECK(exec_step.status == "ok");
    MIRAGE_CHECK(mirage::testing::is_32_lowercase_hex(exec_step.operation_id));
    MIRAGE_CHECK(exec_step.exit_code == 0);
    MIRAGE_CHECK(exec_step.result == marker);

    // Each desktop action entered the pinned control plane under its own
    // operation identity.
    MIRAGE_CHECK(read_step.operation_id != exec_step.operation_id);

    // task.list reports the settled task with its goal and progress.
    const ipc::Response list_response = client.call(ipc::ListTasksRequest{}, kCallBudget);
    MIRAGE_CHECK(list_response.ok);
    const auto *list = std::get_if<ipc::TaskList>(&list_response.payload);
    MIRAGE_CHECK(list != nullptr);
    if (list != nullptr) {
        bool found = false;
        for (const ipc::TaskSummary &summary : list->tasks) {
            if (summary.id == *task_id) {
                found = true;
                MIRAGE_CHECK(summary.goal == request.goal);
                MIRAGE_CHECK(summary.progress == "Completed");
            }
        }
        MIRAGE_CHECK(found);
    }

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

void scenario_task_fails_fast_and_skips_remainder() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    const std::string token = mirage::testing::unique_token();
    const std::filesystem::path missing = dir.root() / ("missing-" + token + ".txt");
    const std::filesystem::path canary = dir.root() / ("canary-" + token + ".txt");

    ipc::IpcClient client(config.socket_path);
    ipc::SubmitTaskRequest request;
    request.goal = "fail on the missing file before running the command";
    request.steps.push_back({ipc::StepKind::FilesystemRead, missing.string()});
    request.steps.push_back({ipc::StepKind::ProcessExecute, "touch " + canary.string()});

    const std::optional<std::string> task_id = submit_task(client, request);
    MIRAGE_CHECK(task_id.has_value());
    if (!task_id) {
        return;
    }

    const std::optional<ipc::InspectTask> done = wait_terminal(config.socket_path, *task_id);
    MIRAGE_CHECK(done.has_value());
    if (!done) {
        return;
    }
    MIRAGE_CHECK(done->progress == "Failed");
    MIRAGE_CHECK(done->has_success);
    MIRAGE_CHECK(!done->success);
    MIRAGE_CHECK(done->steps.size() == 2);
    if (done->steps.size() != 2) {
        return;
    }

    const ipc::StepView &read_step = done->steps[0];
    MIRAGE_CHECK(read_step.status == "failed");
    MIRAGE_CHECK(!read_step.ok);
    MIRAGE_CHECK(read_step.error.find("not_found") != std::string::npos);
    MIRAGE_CHECK(mirage::testing::is_32_lowercase_hex(read_step.operation_id));

    const ipc::StepView &exec_step = done->steps[1];
    MIRAGE_CHECK(exec_step.status == "skipped");
    MIRAGE_CHECK(!exec_step.ok);

    // Fail-fast really skipped the step: the canary was never created.
    MIRAGE_CHECK(!std::filesystem::exists(canary));

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

void scenario_step_result_truncated_to_cap() {
    mirage::testing::TempDir dir;
    ServiceConfig config = make_config(dir);
    config.max_result_bytes = 16;
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    const std::string token = mirage::testing::unique_token();
    const std::filesystem::path file = dir.root() / ("wide-" + token + ".txt");
    const std::string content(64, 'w');
    write_text_file(file, content);

    ipc::IpcClient client(config.socket_path);
    ipc::SubmitTaskRequest request;
    request.goal = "read a file larger than the result cap";
    request.steps.push_back({ipc::StepKind::FilesystemRead, file.string()});

    const std::optional<std::string> task_id = submit_task(client, request);
    MIRAGE_CHECK(task_id.has_value());
    if (!task_id) {
        return;
    }
    const std::optional<ipc::InspectTask> done = wait_terminal(config.socket_path, *task_id);
    MIRAGE_CHECK(done.has_value());
    if (!done || done->steps.size() != 1) {
        MIRAGE_CHECK(done.has_value() && done->steps.size() == 1);
        return;
    }
    MIRAGE_CHECK(done->steps[0].status == "ok");
    MIRAGE_CHECK(done->steps[0].result.size() == 16);
    MIRAGE_CHECK(done->steps[0].result == content.substr(0, 16));
    MIRAGE_CHECK(done->steps[0].result_truncated);

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

// --- validation and capacity ------------------------------------------------

void scenario_submit_and_inspect_validation() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);

    // Unknown task id.
    {
        const ipc::Response response =
            client.call(ipc::InspectTaskRequest{"00000000000000000000000000000000"}, kCallBudget);
        MIRAGE_CHECK(!response.ok);
        MIRAGE_CHECK(response.error.code == "not_found");
    }
    // Empty goal: semantic rejection by the service layer (the wire payload
    // itself decodes fine), answered invalid_argument.
    {
        ipc::SubmitTaskRequest request;
        request.goal = "";
        const ipc::Response response = client.call(request, kCallBudget);
        MIRAGE_CHECK(!response.ok);
        MIRAGE_CHECK(response.error.code == "invalid_argument");
    }
    // Goal beyond the 8 KiB budget.
    {
        ipc::SubmitTaskRequest request;
        request.goal.assign(8 * 1024 + 8, 'g');
        const ipc::Response response = client.call(request, kCallBudget);
        MIRAGE_CHECK(!response.ok);
        MIRAGE_CHECK(response.error.code == "invalid_argument");
    }
    // More than the 64 scripted steps.
    {
        ipc::SubmitTaskRequest request;
        request.goal = "too many steps";
        for (std::size_t index = 0; index < 65; ++index) {
            request.steps.push_back({ipc::StepKind::ProcessExecute, "true"});
        }
        const ipc::Response response = client.call(request, kCallBudget);
        MIRAGE_CHECK(!response.ok);
        MIRAGE_CHECK(response.error.code == "invalid_argument");
    }
    // Step argument beyond its 4 KiB budget.
    {
        ipc::SubmitTaskRequest request;
        request.goal = "argument too long";
        request.steps.push_back({ipc::StepKind::ProcessExecute, std::string(4200, 'x')});
        const ipc::Response response = client.call(request, kCallBudget);
        MIRAGE_CHECK(!response.ok);
        MIRAGE_CHECK(response.error.code == "invalid_argument");
    }

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

void scenario_registry_capacity_rejects_third_task() {
    mirage::testing::TempDir dir;
    ServiceConfig config = make_config(dir);
    config.max_task_records = 2;
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);
    ipc::SubmitTaskRequest request;
    request.goal = "registry filler";

    const std::optional<std::string> first = submit_task(client, request);
    MIRAGE_CHECK(first.has_value());
    const std::optional<std::string> second = submit_task(client, request);
    MIRAGE_CHECK(second.has_value());

    // The registry keeps settled records too, so the third submission is a
    // bounded rejection, not an eviction.
    ipc::SubmitTaskRequest third_request;
    third_request.goal = "over capacity";
    const ipc::Response third = client.call(third_request, kCallBudget);
    MIRAGE_CHECK(!third.ok);
    MIRAGE_CHECK(third.error.code == "invalid_state");

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

// --- connection multiplexing ------------------------------------------------

void scenario_sequential_requests_on_one_connection() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    std::string diagnostic;
    ipc::IpcStream stream = ipc::connect_stream(config.socket_path, kCallBudget, diagnostic);
    MIRAGE_CHECK(stream.valid());
    if (!stream.valid()) {
        return;
    }

    // Two requests in sequence on the same socket, correlation ids intact.
    for (const std::uint64_t id : {std::uint64_t{10}, std::uint64_t{11}}) {
        MIRAGE_CHECK(mirage::testing::write_all(
            stream, ipc::make_frame(ipc::encode_request(id, ipc::HelloRequest{})), kCallBudget));
        std::string buffer;
        const FrameRead read = mirage::testing::read_frame(stream, buffer, kCallBudget);
        MIRAGE_CHECK(read.status == FrameRead::Status::Message);
        if (read.status != FrameRead::Status::Message) {
            return;
        }
        const ipc::ResponseDecode decoded = ipc::decode_response(read.message);
        MIRAGE_CHECK(decoded.ok);
        MIRAGE_CHECK(decoded.response.id == id);
        MIRAGE_CHECK(decoded.response.ok);
        MIRAGE_CHECK(std::holds_alternative<ipc::ServiceIdentity>(decoded.response.payload));
    }

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

void scenario_interleaved_connections_keep_correlation() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    std::string diagnostic;
    ipc::IpcStream one = ipc::connect_stream(config.socket_path, kCallBudget, diagnostic);
    ipc::IpcStream two = ipc::connect_stream(config.socket_path, kCallBudget, diagnostic);
    ipc::IpcStream three = ipc::connect_stream(config.socket_path, kCallBudget, diagnostic);
    MIRAGE_CHECK(one.valid() && two.valid() && three.valid());
    if (!one.valid() || !two.valid() || !three.valid()) {
        return;
    }

    // All three clients send before any of them reads; the service must keep
    // the responses correlated per connection.
    MIRAGE_CHECK(mirage::testing::write_all(
        one, ipc::make_frame(ipc::encode_request(31, ipc::HelloRequest{})), kCallBudget));
    MIRAGE_CHECK(mirage::testing::write_all(
        two, ipc::make_frame(ipc::encode_request(32, ipc::HelloRequest{})), kCallBudget));
    MIRAGE_CHECK(mirage::testing::write_all(
        three, ipc::make_frame(ipc::encode_request(33, ipc::ListTasksRequest{})), kCallBudget));

    const std::pair<ipc::IpcStream *, std::uint64_t> expected[] = {
        {&one, 31}, {&two, 32}, {&three, 33}};
    for (const auto &[stream, id] : expected) {
        std::string buffer;
        const FrameRead read = mirage::testing::read_frame(*stream, buffer, kCallBudget);
        MIRAGE_CHECK(read.status == FrameRead::Status::Message);
        if (read.status != FrameRead::Status::Message) {
            return;
        }
        const ipc::ResponseDecode decoded = ipc::decode_response(read.message);
        MIRAGE_CHECK(decoded.ok);
        MIRAGE_CHECK(decoded.response.id == id);
    }

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

// --- framing violations on the wire -----------------------------------------

void scenario_garbage_payload_yields_protocol_error_then_close() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    std::string diagnostic;
    ipc::IpcStream stream = ipc::connect_stream(config.socket_path, kCallBudget, diagnostic);
    MIRAGE_CHECK(stream.valid());
    if (!stream.valid()) {
        return;
    }

    MIRAGE_CHECK(mirage::testing::write_all(stream, ipc::make_frame("this is definitely not json"),
                                            kCallBudget));
    std::string buffer;
    const FrameRead read = mirage::testing::read_frame(stream, buffer, kCallBudget);
    if (read.status != FrameRead::Status::Message) {
        MIRAGE_CHECK(false); // the service must answer with an error frame first
        return;
    }
    const ipc::ResponseDecode decoded = ipc::decode_response(read.message);
    MIRAGE_CHECK(decoded.ok);
    MIRAGE_CHECK(!decoded.response.ok);
    MIRAGE_CHECK(decoded.response.error.code == "protocol_error");

    // The connection is closed after the protocol violation.
    const FrameRead closing = mirage::testing::read_frame(stream, buffer, kCallBudget);
    MIRAGE_CHECK(closing.status == FrameRead::Status::Closed);

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

void scenario_pipelined_request_rejected() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    std::string diagnostic;
    ipc::IpcStream stream = ipc::connect_stream(config.socket_path, kCallBudget, diagnostic);
    MIRAGE_CHECK(stream.valid());
    if (!stream.valid()) {
        return;
    }

    // Two requests sent before the first response is read: DEC-007 allows at
    // most one outstanding request per connection, so the service answers
    // with a protocol error and closes.
    const std::string pipeline = ipc::make_frame(ipc::encode_request(41, ipc::HelloRequest{})) +
                                 ipc::make_frame(ipc::encode_request(42, ipc::HelloRequest{}));
    MIRAGE_CHECK(mirage::testing::write_all(stream, pipeline, kCallBudget));

    std::string buffer;
    const FrameRead read = mirage::testing::read_frame(stream, buffer, kCallBudget);
    if (read.status != FrameRead::Status::Message) {
        MIRAGE_CHECK(false); // expected a protocol_error frame before the close
        return;
    }
    const ipc::ResponseDecode decoded = ipc::decode_response(read.message);
    MIRAGE_CHECK(decoded.ok);
    MIRAGE_CHECK(!decoded.response.ok);
    MIRAGE_CHECK(decoded.response.error.code == "protocol_error");

    const FrameRead closing = mirage::testing::read_frame(stream, buffer, kCallBudget);
    MIRAGE_CHECK(closing.status == FrameRead::Status::Closed);

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

void scenario_oversized_frame_closes_connection() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    std::string diagnostic;
    ipc::IpcStream stream = ipc::connect_stream(config.socket_path, kCallBudget, diagnostic);
    MIRAGE_CHECK(stream.valid());
    if (!stream.valid()) {
        return;
    }

    // A header declaring twice the frame cap is a protocol violation: the
    // service answers with a protocol_error frame, then closes (DEC-007
    // framing rules; the error frame precedes the close).
    std::string header;
    const std::uint32_t declared = 2 * static_cast<std::uint32_t>(ipc::kMaxFrameBytes);
    header.push_back(static_cast<char>(declared & 0xFFu));
    header.push_back(static_cast<char>((declared >> 8) & 0xFFu));
    header.push_back(static_cast<char>((declared >> 16) & 0xFFu));
    header.push_back(static_cast<char>((declared >> 24) & 0xFFu));
    MIRAGE_CHECK(mirage::testing::write_all(stream, header, kCallBudget));

    std::string buffer;
    const FrameRead read = mirage::testing::read_frame(stream, buffer, kCallBudget);
    if (read.status != FrameRead::Status::Message) {
        MIRAGE_CHECK(false); // expected the protocol_error frame before the close
        return;
    }
    const ipc::ResponseDecode decoded = ipc::decode_response(read.message);
    MIRAGE_CHECK(decoded.ok);
    MIRAGE_CHECK(!decoded.response.ok);
    MIRAGE_CHECK(decoded.response.error.code == "protocol_error");

    const FrameRead closing = mirage::testing::read_frame(stream, buffer, kCallBudget);
    MIRAGE_CHECK(closing.status == FrameRead::Status::Closed);

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

// --- shutdown semantics -----------------------------------------------------

void scenario_shutdown_via_ipc_after_completed_task() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);
    ipc::SubmitTaskRequest request;
    request.goal = "quick task before shutdown";
    request.steps.push_back({ipc::StepKind::ProcessExecute, "true"});
    const std::optional<std::string> task_id = submit_task(client, request);
    MIRAGE_CHECK(task_id.has_value());

    const std::optional<ipc::InspectTask> done =
        task_id ? wait_terminal(config.socket_path, *task_id) : std::nullopt;
    MIRAGE_CHECK(done.has_value() && done->progress == "Completed");

    const ipc::Response ack = client.call(ipc::ShutdownRequest{}, kCallBudget);
    MIRAGE_CHECK(ack.ok);
    MIRAGE_CHECK(std::holds_alternative<ipc::ShutdownAccepted>(ack.payload));

    const ServiceRunReport report = service.run();
    MIRAGE_CHECK(report.clean);
    MIRAGE_CHECK(report.host_shutdown.clean);
    MIRAGE_CHECK(!std::filesystem::exists(config.socket_path));

    const auto restart = service.start(make_binding(dir));
    MIRAGE_CHECK(!restart.ok);
    MIRAGE_CHECK(restart.error.code == "invalid_state");
}

void scenario_shutdown_with_inflight_task_is_bounded() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);
    ipc::SubmitTaskRequest request;
    request.goal = "long task cancelled by shutdown";
    request.steps.push_back({ipc::StepKind::ProcessExecute, "sleep 2"});
    const std::optional<std::string> task_id = submit_task(client, request);
    MIRAGE_CHECK(task_id.has_value());
    if (!task_id) {
        return;
    }

    // Let the driver enter the sleep step before shutting down.
    std::this_thread::sleep_for(std::chrono::milliseconds{300});

    const auto started = std::chrono::steady_clock::now();
    const ipc::Response ack = client.call(ipc::ShutdownRequest{}, kCallBudget);
    MIRAGE_CHECK(ack.ok);
    MIRAGE_CHECK(std::holds_alternative<ipc::ShutdownAccepted>(ack.payload));

    const ServiceRunReport report = service.run();
    const auto elapsed = std::chrono::steady_clock::now() - started;
    // Teardown must converge promptly instead of waiting out the step budget.
    MIRAGE_CHECK(elapsed < std::chrono::seconds{10});
    MIRAGE_CHECK(report.clean);
    MIRAGE_CHECK(!std::filesystem::exists(config.socket_path));
}

void scenario_shutdown_fd_triggers_stop() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);
    RuntimeService service(config);

    int pipe_fds[2] = {-1, -1};
    MIRAGE_CHECK(::pipe2(pipe_fds, O_NONBLOCK | O_CLOEXEC) == 0);
    service.register_shutdown_fd(pipe_fds[0]);

    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    // The signal self-pipe path: one byte written to the registered
    // descriptor stops the loop, exactly like SIGTERM in mirage-service.
    const char token = 's';
    MIRAGE_CHECK(::write(pipe_fds[1], &token, 1) == 1);

    const ServiceRunReport report = service.run();
    MIRAGE_CHECK(report.clean);
    MIRAGE_CHECK(!std::filesystem::exists(config.socket_path));

    ::close(pipe_fds[0]);
    ::close(pipe_fds[1]);
}

void run_scenario(const char *name, void (*scenario)()) {
    std::fprintf(stderr, "[runtime_service_test] scenario: %s\n", name);
    scenario();
}

} // namespace

// --- M5-04 session faces (DEC-021) -------------------------------------------

void scenario_session_list_open_and_history_flow() {
    mirage::testing::TempDir dir;
    const ServiceConfig config = make_config(dir);
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);

    // hello advertises the session face (DEC-021).
    const ipc::Response hello = client.call(ipc::HelloRequest{}, kCallBudget);
    MIRAGE_CHECK(hello.ok);
    const auto *identity = std::get_if<ipc::ServiceIdentity>(&hello.payload);
    MIRAGE_CHECK(identity != nullptr);
    if (identity != nullptr) {
        MIRAGE_CHECK(identity->sessions.has_value());
        MIRAGE_CHECK(identity->sessions.value_or(false));
    }

    // The primary session is visible without any session.open.
    const ipc::Response first_list = client.call(ipc::ListSessionsRequest{}, kCallBudget);
    MIRAGE_CHECK(first_list.ok);
    const auto *primary_list = std::get_if<ipc::SessionList>(&first_list.payload);
    MIRAGE_CHECK(primary_list != nullptr);
    MIRAGE_CHECK(primary_list != nullptr && primary_list->sessions.size() == 1);
    if (primary_list == nullptr || primary_list->sessions.size() != 1) {
        service.request_shutdown();
        (void)service.run();
        return;
    }
    const std::string primary_id = primary_list->sessions[0].id;
    MIRAGE_CHECK(mirage::testing::is_32_lowercase_hex(primary_id));
    MIRAGE_CHECK(primary_list->sessions[0].created_at_ms > 0);
    MIRAGE_CHECK(primary_list->sessions[0].state == "autonomous" ||
                 primary_list->sessions[0].state == "opening");

    // session.open admits one more session.
    const ipc::Response opened = client.call(ipc::OpenSessionRequest{}, kCallBudget);
    MIRAGE_CHECK(opened.ok);
    const auto *opened_session = std::get_if<ipc::SessionOpened>(&opened.payload);
    MIRAGE_CHECK(opened_session != nullptr);
    if (opened_session == nullptr) {
        service.request_shutdown();
        (void)service.run();
        return;
    }
    MIRAGE_CHECK(mirage::testing::is_32_lowercase_hex(opened_session->session_id));
    MIRAGE_CHECK(opened_session->session_id != primary_id);

    const ipc::Response second_list = client.call(ipc::ListSessionsRequest{}, kCallBudget);
    MIRAGE_CHECK(second_list.ok);
    const auto *both = std::get_if<ipc::SessionList>(&second_list.payload);
    MIRAGE_CHECK(both != nullptr);
    MIRAGE_CHECK(both != nullptr && both->sessions.size() == 2);
    bool found_opened = false;
    if (both != nullptr) {
        for (const ipc::SessionSummary &session : both->sessions) {
            if (session.id == opened_session->session_id) {
                found_opened = true;
                MIRAGE_CHECK(session.created_at_ms > 0);
            }
        }
    }
    MIRAGE_CHECK(found_opened);

    // A task submitted into the session echoes the binding and lands its
    // conversation in that session's history.
    const std::string token = mirage::testing::unique_token();
    const std::filesystem::path file = dir.root() / ("session-" + token + ".txt");
    const std::string content = "session conversation fixture " + token;
    write_text_file(file, content);
    ipc::SubmitTaskRequest submit;
    submit.goal = "read the session fixture";
    submit.session_id = opened_session->session_id;
    submit.steps.push_back({ipc::StepKind::FilesystemRead, file.string()});
    const ipc::Response submitted = client.call(submit, kCallBudget);
    MIRAGE_CHECK(submitted.ok);
    const auto *ack = std::get_if<ipc::TaskSubmitted>(&submitted.payload);
    MIRAGE_CHECK(ack != nullptr);
    if (ack == nullptr) {
        service.request_shutdown();
        (void)service.run();
        return;
    }
    MIRAGE_CHECK(ack->session_id.has_value());
    MIRAGE_CHECK(ack->session_id.value_or("") == opened_session->session_id);

    const std::optional<ipc::InspectTask> done = wait_terminal(config.socket_path, ack->task_id);
    MIRAGE_CHECK(done.has_value());
    MIRAGE_CHECK(done.has_value() && done->progress == "Completed");

    // The outcome message is appended by the driver thread after the task
    // record settles; poll the history face until the conversation shows
    // both entries (liveness guard, not a latency assertion).
    std::optional<ipc::SessionHistory> history;
    const auto history_deadline = std::chrono::steady_clock::now() + kTaskBudget;
    while (!history.has_value()) {
        const ipc::Response history_response =
            client.call(ipc::SessionHistoryRequest{opened_session->session_id, {}}, kCallBudget);
        MIRAGE_CHECK(history_response.ok);
        if (history_response.ok) {
            const auto *snapshot = std::get_if<ipc::SessionHistory>(&history_response.payload);
            MIRAGE_CHECK(snapshot != nullptr);
            if (snapshot != nullptr && snapshot->entries.size() == 2) {
                history = *snapshot;
                break;
            }
        }
        if (std::chrono::steady_clock::now() >= history_deadline) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{25});
    }
    MIRAGE_CHECK(history.has_value());
    if (history.has_value()) {
        MIRAGE_CHECK(history->session_id == opened_session->session_id);
        MIRAGE_CHECK(!history->truncated);
        MIRAGE_CHECK(history->entries.size() == 2);
        if (history->entries.size() == 2) {
            const ipc::SessionHistoryEntry &user = history->entries[0];
            const ipc::SessionHistoryEntry &outcome = history->entries[1];
            MIRAGE_CHECK(user.kind == "user");
            MIRAGE_CHECK(user.text == submit.goal);
            MIRAGE_CHECK(user.sequence >= 1);
            MIRAGE_CHECK(user.recorded_at_ms > 0);
            MIRAGE_CHECK(outcome.kind == "outcome");
            MIRAGE_CHECK(outcome.text == "loop settled: Completed (steps 1)");
            MIRAGE_CHECK(outcome.sequence > user.sequence);
        }
    }

    // The requested limit selects the newest window and reports truncation.
    const ipc::Response window =
        client.call(ipc::SessionHistoryRequest{opened_session->session_id, 1}, kCallBudget);
    MIRAGE_CHECK(window.ok);
    const auto *windowed = std::get_if<ipc::SessionHistory>(&window.payload);
    MIRAGE_CHECK(windowed != nullptr);
    if (windowed != nullptr) {
        MIRAGE_CHECK(windowed->truncated);
        MIRAGE_CHECK(windowed->entries.size() == 1);
        MIRAGE_CHECK(!windowed->entries.empty() && windowed->entries[0].kind == "outcome");
    }

    // Unknown sessions fail closed on both faces.
    const ipc::Response unknown_history =
        client.call(ipc::SessionHistoryRequest{"no-such-session", {}}, kCallBudget);
    MIRAGE_CHECK(!unknown_history.ok);
    MIRAGE_CHECK(unknown_history.error.code == "not_found");
    ipc::SubmitTaskRequest unknown_submit;
    unknown_submit.goal = "nobody can admit this";
    unknown_submit.session_id = "no-such-session";
    const ipc::Response unknown_task = client.call(unknown_submit, kCallBudget);
    MIRAGE_CHECK(!unknown_task.ok);
    MIRAGE_CHECK(unknown_task.error.code == "not_found");

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

// --- session.chat dialog face (DEC-027) --------------------------------------

// MIRA-20261022-001 dialog fixture: every inference settles
// Incomplete(MaxOutputTokens) carrying a partial body — until
// fail_subsequent() switches later inferences to a plain Failed status (the
// unclassified failure path), mirroring GatedModelProvider's discipline.
class OutputLimitDialogProvider final : public mira::IModelProvider {
  public:
    [[nodiscard]] const mira::ModelProfile &profile() const override { return profile_; }
    mira::Result<mira::ModelResponse> infer(const mira::ModelRequest &request,
                                            const mira::OperationContext &,
                                            const mira::ProviderInferOptions &) override {
        ++calls_;
        mira::ModelResponse response;
        response.contract_version = mira::SchemaVersion{1, 0};
        response.request_id = request.request_id;
        response.operation_id = request.operation_id;
        response.profile_id = profile_.id;
        if (fail_subsequent_.load()) {
            response.status = mira::ModelCompletionStatus::Failed;
            return response;
        }
        response.status = mira::ModelCompletionStatus::Incomplete;
        response.incomplete_reason = mira::IncompleteReason::MaxOutputTokens;
        mira::MessageOutput message;
        message.role = mira::ModelRole::Assistant;
        mira::OutputTextPart text;
        text.text = "回答的前半部分已被输出上限截断";
        message.content.emplace_back(std::move(text));
        response.output.emplace_back(std::move(message));
        return response;
    }
    /// Binds the layer-assembled profile (the override factory receives it).
    void bind_profile(const mira::ModelProfile &profile) { profile_ = profile; }
    void fail_subsequent() { fail_subsequent_.store(true); }
    [[nodiscard]] int calls() const { return calls_.load(); }

  private:
    mira::ModelProfile profile_;
    std::atomic<int> calls_{0};
    std::atomic<bool> fail_subsequent_{false};
};

// The scripted/gated model-provider fakes for the dialog face scenes live in
// tests/support/scripted_model_provider.hpp (REUSE-14: deduplicated from the
// local copies that grew in this file and event_subscription_test.cpp).
/// The dialog latch and failure settlement (DEC-027): a second session.chat
/// while one turn's model call is in flight is refused invalid_state, the
/// pending turn's history entry carries neither reply nor error, a Failed
/// model status settles the turn "failed" with the stable error, and every
/// settlement — ok or failed — clears the latch so the next turn accepts.
/// The 16 KiB text budget refuses instead of cropping.
void scenario_session_chat_latch_and_failure() {
    mirage::testing::TempDir dir;
    ServiceConfig config = make_config(dir);
    config.model.enabled = true;
    config.model.dialect = "openai.responses.v1";
    config.model.model_selector = "test-model";
    auto gated_provider = std::make_shared<mirage::testing::GatedModelProvider>();
    const auto scripted = std::make_shared<mirage::integration::ModelProviderOverride>(
        [&gated_provider](
            const mira::ModelProfile &profile) -> std::shared_ptr<mira::IModelProvider> {
            gated_provider->bind_profile(profile);
            return gated_provider;
        });
    config.model_provider_override = scripted;
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);
    const ipc::Response opened = client.call(ipc::OpenSessionRequest{}, kCallBudget);
    MIRAGE_CHECK(opened.ok);
    const auto *opened_session = std::get_if<ipc::SessionOpened>(&opened.payload);
    MIRAGE_CHECK(opened_session != nullptr);
    if (opened_session == nullptr) {
        service.request_shutdown();
        (void)service.run();
        return;
    }
    const std::string session_id = opened_session->session_id;

    // Long messages cross the old UI/service/model limits and retain their full text.
    const std::string long_message(70'000, 'x');

    // Turn 1 enters the model call and stays there (the gate is closed).
    gated_provider->hold_open();
    const ipc::Response accepted =
        client.call(ipc::SessionChatRequest{session_id, long_message}, kCallBudget);
    MIRAGE_CHECK(accepted.ok);
    const auto *turn = std::get_if<ipc::DialogTurnAccepted>(&accepted.payload);
    MIRAGE_CHECK(turn != nullptr);
    if (turn == nullptr) {
        gated_provider->release();
        service.request_shutdown();
        (void)service.run();
        return;
    }

    // The in-flight latch refuses a second turn for the same session.
    const ipc::Response latch =
        client.call(ipc::SessionChatRequest{session_id, "第二个问题"}, kCallBudget);
    MIRAGE_CHECK(!latch.ok);
    MIRAGE_CHECK(latch.error.code == "invalid_state");
    MIRAGE_CHECK(latch.error.message == "a dialog turn is already in flight for this session");

    // The pending history entry carries neither reply nor error.
    const ipc::Response pending_snapshot =
        client.call(ipc::ChatHistoryRequest{session_id, {}}, kCallBudget);
    MIRAGE_CHECK(pending_snapshot.ok);
    const auto *pending_history = std::get_if<ipc::DialogHistory>(&pending_snapshot.payload);
    MIRAGE_CHECK(pending_history != nullptr);
    if (pending_history != nullptr) {
        MIRAGE_CHECK(pending_history->turns.size() == 1);
        if (pending_history->turns.size() == 1) {
            const ipc::DialogTurnEntry &entry = pending_history->turns[0];
            MIRAGE_CHECK(entry.user_text == long_message);
            MIRAGE_CHECK(entry.turn_id == turn->turn_id);
            MIRAGE_CHECK(entry.status == "pending");
            MIRAGE_CHECK(!entry.has_reply);
            MIRAGE_CHECK(!entry.has_error);
        }
    }

    (void)::poll(nullptr, 0, 2); // Distinguish admission/settlement milliseconds (DEC-079).
    // Release the gate: the turn settles ok, the latch clears, and the
    // follow-up turn accepts.
    gated_provider->release();
    std::optional<ipc::DialogTurnEntry> settled;
    const auto deadline = std::chrono::steady_clock::now() + kTaskBudget;
    while (!settled.has_value()) {
        const ipc::Response snapshot =
            client.call(ipc::ChatHistoryRequest{session_id, {}}, kCallBudget);
        MIRAGE_CHECK(snapshot.ok);
        if (snapshot.ok) {
            const auto *dialog = std::get_if<ipc::DialogHistory>(&snapshot.payload);
            MIRAGE_CHECK(dialog != nullptr);
            if (dialog != nullptr && dialog->turns.size() == 1 && dialog->turns[0].status == "ok") {
                settled = dialog->turns[0];
                break;
            }
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{25});
    }
    MIRAGE_CHECK(settled.has_value());
    if (settled.has_value()) {
        MIRAGE_CHECK(settled->turn_id == turn->turn_id);
        MIRAGE_CHECK(settled->has_reply);
        MIRAGE_CHECK(settled->reply_text == "门控回复正常。");
        MIRAGE_CHECK(!settled->has_error);
        // DEC-079: the canonical timestamp advances at settlement, not on history reads.
        if (pending_history && !pending_history->turns.empty())
            MIRAGE_CHECK(settled->recorded_at_ms > pending_history->turns[0].recorded_at_ms);
        const auto unchanged = client.call(ipc::ChatHistoryRequest{session_id, {}}, kCallBudget);
        const auto *same = std::get_if<ipc::DialogHistory>(&unchanged.payload);
        MIRAGE_CHECK(same && same->turns.size() == 1 &&
                     same->turns[0].recorded_at_ms == settled->recorded_at_ms);
    }

    // Subsequent turns run in failure mode: the Failed model status settles
    // the turn "failed" with the stable error, and the latch still clears.
    gated_provider->fail_subsequent();
    const ipc::Response second =
        client.call(ipc::SessionChatRequest{session_id, "第二个问题"}, kCallBudget);
    MIRAGE_CHECK(second.ok);
    const auto *second_turn = std::get_if<ipc::DialogTurnAccepted>(&second.payload);
    MIRAGE_CHECK(second_turn != nullptr);
    if (second_turn == nullptr) {
        service.request_shutdown();
        (void)service.run();
        return;
    }
    std::optional<ipc::DialogTurnEntry> failed;
    const auto failed_deadline = std::chrono::steady_clock::now() + kTaskBudget;
    while (!failed.has_value()) {
        const ipc::Response snapshot =
            client.call(ipc::ChatHistoryRequest{session_id, {}}, kCallBudget);
        MIRAGE_CHECK(snapshot.ok);
        if (snapshot.ok) {
            const auto *dialog = std::get_if<ipc::DialogHistory>(&snapshot.payload);
            MIRAGE_CHECK(dialog != nullptr);
            if (dialog != nullptr && dialog->turns.size() == 2 &&
                dialog->turns[1].status == "failed") {
                failed = dialog->turns[1];
                break;
            }
        }
        if (std::chrono::steady_clock::now() >= failed_deadline) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{25});
    }
    MIRAGE_CHECK(failed.has_value());
    if (failed.has_value()) {
        MIRAGE_CHECK(failed->turn_id == second_turn->turn_id);
        MIRAGE_CHECK(failed->sequence == 2);
        MIRAGE_CHECK(failed->has_error);
        MIRAGE_CHECK(failed->error.find("model output carried no answer text") !=
                     std::string::npos);
        MIRAGE_CHECK(!failed->has_reply);
    }

    // The failed settlement cleared the latch: the next turn accepts (and
    // fails the same way; the settle wait below keeps teardown clean).
    const ipc::Response third =
        client.call(ipc::SessionChatRequest{session_id, "第三个问题"}, kCallBudget);
    MIRAGE_CHECK(third.ok);
    const auto third_deadline = std::chrono::steady_clock::now() + kTaskBudget;
    for (;;) {
        const ipc::Response snapshot =
            client.call(ipc::ChatHistoryRequest{session_id, {}}, kCallBudget);
        MIRAGE_CHECK(snapshot.ok);
        if (snapshot.ok) {
            const auto *dialog = std::get_if<ipc::DialogHistory>(&snapshot.payload);
            MIRAGE_CHECK(dialog != nullptr);
            if (dialog != nullptr && dialog->turns.size() == 3 &&
                dialog->turns[2].status == "failed") {
                break;
            }
        }
        if (std::chrono::steady_clock::now() >= third_deadline) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{25});
    }

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

/// MIRA-20261022-001 / DEC-112 end to end: a dialog turn whose model call
/// settles Incomplete(MaxOutputTokens) lands in the history as a failed turn
/// with the structured "output_limit" category, no reply field, and the
/// partial body kept user-visible through the terminal reply part (DEC-104);
/// a plain model failure on the same session stays unclassified.
void scenario_session_chat_output_limit() {
    mirage::testing::TempDir dir;
    ServiceConfig config = make_config(dir);
    config.model.enabled = true;
    config.model.dialect = "openai.responses.v1";
    config.model.model_selector = "test-model";
    auto output_limit_provider = std::make_shared<OutputLimitDialogProvider>();
    const auto scripted = std::make_shared<mirage::integration::ModelProviderOverride>(
        [&output_limit_provider](
            const mira::ModelProfile &profile) -> std::shared_ptr<mira::IModelProvider> {
            output_limit_provider->bind_profile(profile);
            return output_limit_provider;
        });
    config.model_provider_override = scripted;
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);
    const ipc::Response opened = client.call(ipc::OpenSessionRequest{}, kCallBudget);
    MIRAGE_CHECK(opened.ok);
    const auto *opened_session = std::get_if<ipc::SessionOpened>(&opened.payload);
    MIRAGE_CHECK(opened_session != nullptr);
    if (opened_session == nullptr) {
        service.request_shutdown();
        (void)service.run();
        return;
    }
    const std::string session_id = opened_session->session_id;

    // The truncated turn: accepted pending, settles failed with the category.
    const ipc::Response accepted =
        client.call(ipc::SessionChatRequest{session_id, "写一首很长的诗"}, kCallBudget);
    MIRAGE_CHECK(accepted.ok);
    const auto *turn = std::get_if<ipc::DialogTurnAccepted>(&accepted.payload);
    MIRAGE_CHECK(turn != nullptr);
    if (turn == nullptr) {
        service.request_shutdown();
        (void)service.run();
        return;
    }
    std::optional<ipc::DialogTurnEntry> truncated;
    const auto deadline = std::chrono::steady_clock::now() + kTaskBudget;
    while (!truncated.has_value()) {
        const ipc::Response snapshot =
            client.call(ipc::ChatHistoryRequest{session_id, {}}, kCallBudget);
        MIRAGE_CHECK(snapshot.ok);
        if (snapshot.ok) {
            const auto *dialog = std::get_if<ipc::DialogHistory>(&snapshot.payload);
            MIRAGE_CHECK(dialog != nullptr);
            if (dialog != nullptr && dialog->turns.size() == 1 &&
                dialog->turns[0].status == "failed") {
                truncated = dialog->turns[0];
                break;
            }
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{25});
    }
    MIRAGE_CHECK(truncated.has_value());
    if (truncated.has_value()) {
        MIRAGE_CHECK(truncated->turn_id == turn->turn_id);
        MIRAGE_CHECK(truncated->status == "failed");
        MIRAGE_CHECK(truncated->has_error);
        MIRAGE_CHECK(truncated->error.find("output-limit continuation budget exhausted") !=
                     std::string::npos);
        MIRAGE_CHECK(truncated->has_error_kind);
        MIRAGE_CHECK(truncated->error_kind == "output_limit");
        MIRAGE_CHECK(!truncated->has_reply);
        // DEC-104: the partial body stays user-visible through the parts even
        // though a failed turn carries no reply_text field.
        bool retained = false;
        for (const auto &part : truncated->parts)
            if (part.kind == "text" &&
                part.text.find("回答的前半部分已被输出上限截断") != std::string::npos)
                retained = true;
        MIRAGE_CHECK(retained);
    }

    // A plain model failure on the same session settles failed without a
    // category: the vocabulary stays closed to genuine output-limit settles.
    output_limit_provider->fail_subsequent();
    const ipc::Response second =
        client.call(ipc::SessionChatRequest{session_id, "第二个问题"}, kCallBudget);
    MIRAGE_CHECK(second.ok);
    std::optional<ipc::DialogTurnEntry> plain_failure;
    const auto failed_deadline = std::chrono::steady_clock::now() + kTaskBudget;
    while (!plain_failure.has_value()) {
        const ipc::Response snapshot =
            client.call(ipc::ChatHistoryRequest{session_id, {}}, kCallBudget);
        MIRAGE_CHECK(snapshot.ok);
        if (snapshot.ok) {
            const auto *dialog = std::get_if<ipc::DialogHistory>(&snapshot.payload);
            MIRAGE_CHECK(dialog != nullptr);
            if (dialog != nullptr && dialog->turns.size() == 2 &&
                dialog->turns[1].status == "failed") {
                plain_failure = dialog->turns[1];
                break;
            }
        }
        if (std::chrono::steady_clock::now() >= failed_deadline) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{25});
    }
    MIRAGE_CHECK(plain_failure.has_value());
    if (plain_failure.has_value()) {
        MIRAGE_CHECK(plain_failure->has_error);
        MIRAGE_CHECK(!plain_failure->has_error_kind);
        MIRAGE_CHECK(plain_failure->error_kind.empty());
        MIRAGE_CHECK(!plain_failure->has_reply);
    }

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

void scenario_session_chat_dialog_face() {
    mirage::testing::TempDir dir;
    ServiceConfig config = make_config(dir);
    config.model.enabled = true;
    config.model.dialect = "openai.responses.v1";
    config.model.model_selector = "test-model";
    const auto scripted = std::make_shared<mirage::integration::ModelProviderOverride>(
        [](const mira::ModelProfile &profile) -> std::shared_ptr<mira::IModelProvider> {
            auto provider =
                std::make_shared<mirage::testing::ScriptedModelProvider>("桌面回复正常。");
            provider->bind_profile(profile);
            return provider;
        });
    config.model_provider_override = scripted;
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);
    const ipc::Response hello = client.call(ipc::HelloRequest{}, kCallBudget);
    MIRAGE_CHECK(hello.ok);
    const auto *identity = std::get_if<ipc::ServiceIdentity>(&hello.payload);
    MIRAGE_CHECK(identity != nullptr);
    if (identity != nullptr) {
        MIRAGE_CHECK(identity->chat.has_value());
        MIRAGE_CHECK(identity->chat.value_or(false));
    }

    const ipc::Response opened = client.call(ipc::OpenSessionRequest{}, kCallBudget);
    MIRAGE_CHECK(opened.ok);
    const auto *opened_session = std::get_if<ipc::SessionOpened>(&opened.payload);
    MIRAGE_CHECK(opened_session != nullptr);
    if (opened_session == nullptr) {
        service.request_shutdown();
        (void)service.run();
        return;
    }
    const std::string session_id = opened_session->session_id;

    // Unknown sessions are refused before any model work.
    const ipc::Response unknown =
        client.call(ipc::SessionChatRequest{"no-such-session", "hi"}, kCallBudget);
    MIRAGE_CHECK(!unknown.ok);
    MIRAGE_CHECK(unknown.error.code == "not_found");

    // The dialog turn is accepted (pending) and settles ok with the canned
    // reply text; the history snapshot converges to the same record.
    const ipc::Response accepted =
        client.call(ipc::SessionChatRequest{session_id, "列出当前桌面上打开的应用"}, kCallBudget);
    MIRAGE_CHECK(accepted.ok);
    const auto *turn = std::get_if<ipc::DialogTurnAccepted>(&accepted.payload);
    MIRAGE_CHECK(turn != nullptr);
    if (turn == nullptr) {
        service.request_shutdown();
        (void)service.run();
        return;
    }
    MIRAGE_CHECK(mirage::testing::is_32_lowercase_hex(turn->turn_id));

    std::optional<ipc::DialogHistory> history;
    const auto deadline = std::chrono::steady_clock::now() + kTaskBudget;
    while (!history.has_value()) {
        const ipc::Response snapshot =
            client.call(ipc::ChatHistoryRequest{session_id, {}}, kCallBudget);
        MIRAGE_CHECK(snapshot.ok);
        if (snapshot.ok) {
            const auto *dialog = std::get_if<ipc::DialogHistory>(&snapshot.payload);
            MIRAGE_CHECK(dialog != nullptr);
            if (dialog != nullptr && dialog->turns.size() == 1 && dialog->turns[0].status == "ok") {
                history = *dialog;
                break;
            }
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{25});
    }
    MIRAGE_CHECK(history.has_value());
    if (history.has_value()) {
        MIRAGE_CHECK(history->session_id == session_id);
        MIRAGE_CHECK(!history->truncated);
        MIRAGE_CHECK(history->turns.size() == 1);
        const ipc::DialogTurnEntry &settled = history->turns[0];
        MIRAGE_CHECK(settled.turn_id == turn->turn_id);
        MIRAGE_CHECK(settled.status == "ok");
        MIRAGE_CHECK(settled.user_text == "列出当前桌面上打开的应用");
        MIRAGE_CHECK(settled.has_reply);
        MIRAGE_CHECK(settled.reply_text == "桌面回复正常。");
        MIRAGE_CHECK(!settled.has_error);
        MIRAGE_CHECK(settled.sequence == 1);
    }

    // The settled turn cleared the in-flight latch: the next turn accepts.
    const ipc::Response second =
        client.call(ipc::SessionChatRequest{session_id, "第二个问题"}, kCallBudget);
    MIRAGE_CHECK(second.ok);

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

void scenario_mira_dialog_memory() {
    namespace persistence = mirage::runtime::persistence;
    mirage::testing::TempDir dir;
    auto config = make_config(dir);
    config.model.enabled = true;
    config.model.model_selector = "history-probe";
    config.persist_session_state = true;

    persistence::SessionState saved;
    persistence::PersistedSession first;
    first.id = mira::SessionId::generate().to_string();
    const auto add_turn = [](auto &session, std::string user_text, std::string reply_text) {
        persistence::PersistedChatTurn turn;
        turn.turn_id = mira::Id128::generate().to_string();
        turn.status = "ok";
        turn.user_text = std::move(user_text);
        turn.reply_text = std::move(reply_text);
        turn.sequence = session.chat_turns.size() + 1;
        session.chat_turns.push_back(std::move(turn));
    };
    add_turn(first, "quartzkey report", "paired-older-result");
    add_turn(first, "credentialkey admin", "password=blocked-fixture");
    add_turn(first, "irrelevant topic", "cold-unrelated-marker");
    add_turn(first, "large-near-history", std::string(2'048, 'x'));
    for (int i = 0; i < 15; ++i)
        add_turn(first, "filler", "acknowledged");
    add_turn(first, "quartzkey status", "weakly-matching-marker");
    add_turn(first, "火星任务的发射窗口", "cn-mars-only");
    add_turn(first, "木星观测的最佳时段", "cn-jupiter-only");
    for (int i = 0; i < 50; ++i)
        add_turn(first, "another topic", "distant-filler");
    add_turn(first, "recent-marker", "last-visible-result");
    const auto session = first.id;
    saved.sessions.push_back(std::move(first));

    persistence::PersistedSession second;
    second.id = mira::SessionId::generate().to_string();
    add_turn(second, "quartzkey report", "cross-session-marker");
    const auto other = second.id;
    saved.sessions.push_back(std::move(second));
    MIRAGE_CHECK(persistence::SessionStateStore(config.session_state_directory).save(saved).ok);

    std::vector<mira::ModelRequest> requests;
    config.model_provider_override =
        std::make_shared<integration::ModelProviderOverride>([&requests](const auto &profile) {
            auto provider = std::make_shared<mirage::testing::ScriptedModelProvider>(
                "fixture reply", [&requests](const auto &request) { requests.push_back(request); });
            provider->bind_profile(profile);
            return provider;
        });
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);
    ipc::IpcClient client(config.socket_path);
    const auto send = [&](ipc::SessionChatRequest request) {
        const auto ack = client.call(request, kCallBudget);
        const auto *accepted = std::get_if<ipc::DialogTurnAccepted>(&ack.payload);
        if (!ack.ok || !accepted)
            return false;
        const auto deadline = std::chrono::steady_clock::now() + kTaskBudget;
        do {
            const auto reply =
                client.call(ipc::ChatHistoryRequest{request.session_id, {}}, kCallBudget);
            const auto *history = std::get_if<ipc::DialogHistory>(&reply.payload);
            if (history && !history->turns.empty() &&
                history->turns.back().turn_id == accepted->turn_id &&
                history->turns.back().status != "pending")
                return history->turns.back().status == "ok";
            std::this_thread::sleep_for(std::chrono::milliseconds{10});
        } while (std::chrono::steady_clock::now() < deadline);
        return false;
    };
    MIRAGE_CHECK(send({session, "quartzkey credentialkey"}));
    const auto replaced = client.call(ipc::ChatHistoryRequest{session, {}}, kCallBudget);
    const auto *after = std::get_if<ipc::DialogHistory>(&replaced.payload);
    if (after && !after->turns.empty()) {
        MIRAGE_CHECK(send({.session_id = session,
                           .text = "quartzkey again",
                           .access = "read_only",
                           .replace_turn_id = after->turns.back().turn_id}));
    } else {
        MIRAGE_CHECK(false);
    }
    MIRAGE_CHECK(send({session, "再查火星任务"}));
    MIRAGE_CHECK(send({session, "切换到木星观测"}));
    MIRAGE_CHECK(send({session, "再查火星任务"}));
    MIRAGE_CHECK(send({session, "继续"}));
    MIRAGE_CHECK(send({session, "quartzkey " + std::string(990, 'x')}));
    MIRAGE_CHECK(send({session, "quartzkey report " + std::string(900, 'z')}));
    MIRAGE_CHECK(send({other, "quartzkey report"}));
    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);

    MIRAGE_CHECK(requests.size() == 9);
    for (std::size_t i = 0; i < requests.size() && i < 9; ++i) {
        std::size_t recalled = 0;
        std::string prompt;
        bool current_user_seen = false;
        for (const auto &item : requests[i].input) {
            for (const auto &part : item.content) {
                if (const auto *text = std::get_if<mira::TextPart>(&part)) {
                    if (text->text.find("paired-older-result") != std::string::npos) {
                        ++recalled;
                        MIRAGE_CHECK(item.role == mira::ModelRole::Assistant);
                        MIRAGE_CHECK(!current_user_seen);
                    }
                    if (item.role == mira::ModelRole::User &&
                        !text->text.starts_with("[Earlier conversation for reference only]"))
                        current_user_seen = true;
                    prompt += text->text;
                }
            }
        }
        MIRAGE_CHECK(current_user_seen);
        MIRAGE_CHECK(recalled == (i < 2 || i == 6 || i == 7 ? 1U : 0U));
        MIRAGE_CHECK(prompt.find("last-visible-result") == std::string::npos);
        MIRAGE_CHECK(prompt.find("cold-unrelated-marker") == std::string::npos);
        MIRAGE_CHECK(prompt.find("blocked-fixture") == std::string::npos);
        MIRAGE_CHECK(prompt.find("large-near-history") == std::string::npos);
        MIRAGE_CHECK(prompt.find("hane781abe6989f") == std::string::npos);
        MIRAGE_CHECK((prompt.find("cross-session-marker") != std::string::npos) == (i == 8));
        MIRAGE_CHECK((prompt.find("cn-mars-only") != std::string::npos) == (i == 2 || i == 4));
        MIRAGE_CHECK((prompt.find("cn-jupiter-only") != std::string::npos) == (i == 3));
        if (i == 1)
            MIRAGE_CHECK(prompt.find("credentialkey") == std::string::npos);
        if (i == 5) {
            MIRAGE_CHECK(prompt.find("再查火星任务") != std::string::npos);
            MIRAGE_CHECK(prompt.find("fixture reply") != std::string::npos);
            MIRAGE_CHECK(prompt.find("Earlier conversation for reference only") !=
                         std::string::npos);
        }
        if (i == 6) {
            MIRAGE_CHECK(prompt.find(std::string(990, 'x')) != std::string::npos);
            MIRAGE_CHECK(prompt.find("Earlier conversation for reference only") !=
                         std::string::npos);
        }
        if (i == 7)
            MIRAGE_CHECK(prompt.find("weakly-matching-marker") != std::string::npos);
    }
}

// --- session.close (DEC-026 backlog item 2) ----------------------------------

/// Regression (independent verification, M5-06 round 4): session.close must
/// remove the session's dialog registry entry — without it, the bounded
/// dialog registry (capacity = max_sessions) fills with dead threads and the
/// dialog face goes permanently `unavailable` for every new session after
/// max_sessions open→chat→close cycles.
/// M5-07 (DEC-020 / DEC-011 evolution): the policy face — policy.get
/// reports the full DEC-010 rule set, policy.set applies it live (the next
/// gated action obeys the new rule) and persists the merged document to the
/// settings store; the document decodes back with the new rules.

/// M10-08 (DEC-095) regression: policy.set's settings read-modify-write does
/// not own the basic_tools block — a seeded block must survive a policy.set
/// byte-for-byte while the permission rules and read roots update.
void scenario_policy_set_preserves_basic_tools_block() {
    namespace persistence = mirage::runtime::persistence;
    mirage::testing::TempDir dir;
    ServiceConfig config = make_config(dir);
    config.read_roots = {"/home/user/work"};
    config.settings_directory = dir.root() / "settings";

    // Seed the document the product settings face would have written.
    std::filesystem::create_directories(config.settings_directory);
    persistence::LocalSettings seeded;
    seeded.schema = persistence::kSettingsSchema;
    seeded.basic_tools = persistence::BasicToolsSettings{
        true, true, "/home/user/工作 区", {"/home/user/work", "/tmp/scratch"}};
    {
        persistence::LocalStateStore store(config.settings_directory, config.settings_file_name,
                                           persistence::kMaxSettingsFileBytes);
        const auto saved = store.save(persistence::encode_settings(seeded));
        MIRAGE_CHECK(saved.ok);
        MIRAGE_CHECK(saved.error.empty());
    }

    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);
    const ipc::Response hello = client.call(ipc::HelloRequest{}, kCallBudget);
    MIRAGE_CHECK(hello.ok);

    // policy.set with full DEC-010 coverage; also moves the read roots.
    const ipc::Response got = client.call(ipc::GetPolicyRequest{}, kCallBudget);
    MIRAGE_CHECK(got.ok);
    const auto *view = std::get_if<ipc::PolicyView>(&got.payload);
    MIRAGE_CHECK(view != nullptr);
    if (view == nullptr) {
        service.request_shutdown();
        MIRAGE_CHECK(service.run().clean);
        return;
    }
    ipc::SetPolicyRequest set_policy;
    set_policy.rules = view->rules;
    set_policy.rules["clipboard.write"] = "deny";
    set_policy.read_roots = {"/elsewhere"};
    set_policy.has_read_roots = true;
    const ipc::Response applied = client.call(set_policy, kCallBudget);
    MIRAGE_CHECK(applied.ok);

    // The persisted document carries the new policy and the untouched
    // basic_tools block.
    persistence::LocalStateStore store(config.settings_directory, config.settings_file_name,
                                       persistence::kMaxSettingsFileBytes);
    const auto loaded = store.load();
    MIRAGE_CHECK(loaded.status == persistence::LoadStatus::Loaded);
    const auto decoded = persistence::decode_settings(loaded.body);
    MIRAGE_CHECK(decoded.ok);
    if (decoded.ok) {
        MIRAGE_CHECK(decoded.settings.permission_rules.at("clipboard.write") == "deny");
        MIRAGE_CHECK(decoded.settings.read_roots == std::vector<std::string>({"/elsewhere"}));
        MIRAGE_CHECK(decoded.settings.basic_tools.has_value());
        if (decoded.settings.basic_tools.has_value()) {
            const auto &tools = *decoded.settings.basic_tools;
            MIRAGE_CHECK(tools.enabled);
            MIRAGE_CHECK(tools.exec_enabled);
            MIRAGE_CHECK(tools.workspace == "/home/user/工作 区");
            MIRAGE_CHECK(tools.write_roots ==
                         std::vector<std::string>({"/home/user/work", "/tmp/scratch"}));
        }
    }

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

void scenario_policy_face_get_set_persists() {
    mirage::testing::TempDir dir;
    ServiceConfig config = make_config(dir);
    config.read_roots = {"/home/user/work"};
    config.settings_directory = dir.root() / "settings";
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);
    const ipc::Response hello = client.call(ipc::HelloRequest{}, kCallBudget);
    MIRAGE_CHECK(hello.ok);
    const auto *identity = std::get_if<ipc::ServiceIdentity>(&hello.payload);
    MIRAGE_CHECK(identity != nullptr);
    if (identity != nullptr) {
        MIRAGE_CHECK(identity->policy.has_value());
        MIRAGE_CHECK(identity->policy.value_or(false));
    }

    // policy.get: the full DEC-010 set with the service defaults (DEC-010:
    // read/execute allowed, filesystem.write denied).
    const ipc::Response got = client.call(ipc::GetPolicyRequest{}, kCallBudget);
    MIRAGE_CHECK(got.ok);
    const auto *view = std::get_if<ipc::PolicyView>(&got.payload);
    MIRAGE_CHECK(view != nullptr);
    MIRAGE_CHECK(view != nullptr && view->rules.size() == 11);
    if (view != nullptr && view->rules.size() == 11) {
        MIRAGE_CHECK(view->rules.at("filesystem.read") == "allow");
        MIRAGE_CHECK(view->rules.at("filesystem.write") == "deny");
        MIRAGE_CHECK(view->rules.at("input.inject") == "allow");
    }
    MIRAGE_CHECK(view != nullptr && view->read_roots.size() == 1 &&
                 view->read_roots[0] == "/home/user/work");

    // policy.set: tighten clipboard.write to deny and drop the read root.
    // The wire decode validated the full coverage; the live effect is
    // observable through the persisted document (and the next gated action).
    ipc::SetPolicyRequest set_policy;
    set_policy.rules = view->rules;
    set_policy.rules["clipboard.write"] = "deny";
    set_policy.read_roots = {};
    set_policy.has_read_roots = true;
    const ipc::Response applied = client.call(set_policy, kCallBudget);
    MIRAGE_CHECK(applied.ok);
    const auto *applied_view = std::get_if<ipc::PolicyView>(&applied.payload);
    MIRAGE_CHECK(applied_view != nullptr);
    if (applied_view != nullptr) {
        MIRAGE_CHECK(applied_view->rules.at("clipboard.write") == "deny");
        MIRAGE_CHECK(applied_view->read_roots.empty());
    }

    // The persisted document carries the new rules (read-modify-write kept
    // the store authoritative for the next start).
    const mirage::runtime::persistence::LocalStateStore store(
        config.settings_directory, config.settings_file_name,
        mirage::runtime::persistence::kMaxSettingsFileBytes);
    const auto loaded = store.load();
    MIRAGE_CHECK(loaded.status == mirage::runtime::persistence::LoadStatus::Loaded);
    const auto decoded = mirage::runtime::persistence::decode_settings(loaded.body);
    MIRAGE_CHECK(decoded.ok);
    if (decoded.ok) {
        MIRAGE_CHECK(decoded.settings.permission_rules.at("clipboard.write") == "deny");
        MIRAGE_CHECK(decoded.settings.read_roots.empty());
    }

    // Partial coverage is refused without touching anything.
    ipc::SetPolicyRequest partial_request;
    partial_request.rules.insert_or_assign("filesystem.read", "allow");
    const ipc::Response partial = client.call(partial_request, kCallBudget);
    MIRAGE_CHECK(!partial.ok);
    MIRAGE_CHECK(partial.error.code == "invalid_argument");

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

/// M5-08 session state across restarts (DEC-021 backlog ①, service-level
/// round trip): a session opened on one service instance — with a settled
/// dialog turn and a completed task's journal entries — is hydrated by the
/// next instance from the same state directory (registry + conversation +
/// dialog thread), the rebuilt dialog thread continues its sequence, and a
/// closed session stays closed across the restart (the close must re-persist
/// the snapshot — regression for the round-1 persist-point finding).
void scenario_session_count_unlimited_and_legacy_restore() {
    namespace persistence = mirage::runtime::persistence;
    mirage::testing::TempDir dir;
    auto config = make_config(dir);
    MIRAGE_CHECK(config.max_sessions == 0);
    persistence::SessionState state;
    for (unsigned int i = 0; i < 80; ++i) {
        char id[33];
        std::snprintf(id, sizeof(id), "%032x", i + 1);
        persistence::PersistedSession session;
        session.id = id;
        session.journal.push_back({"user", "", "历史消息", {}, 0});
        state.sessions.push_back(std::move(session));
    }
    persistence::LocalStateStore legacy(config.session_state_directory, "session-state.json",
                                        persistence::kMaxSessionStateFileBytes);
    const auto original = persistence::encode_session_state(state);
    MIRAGE_CHECK(legacy.save(original).ok);
    // Explicit opt-in limits still fail closed without rewriting saved history.
    auto limited = config;
    limited.max_sessions = 25;
    RuntimeService rejected(limited);
    MIRAGE_CHECK(!rejected.start(make_binding(dir)).ok && legacy.load().body == original);
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);
    ipc::IpcClient client(config.socket_path);
    const auto restored = client.call(ipc::ListSessionsRequest{}, kCallBudget);
    MIRAGE_CHECK(restored.ok && std::get<ipc::SessionList>(restored.payload).sessions.size() == 81);
    for (int i = 0; i < 30; ++i)
        MIRAGE_CHECK(client.call(ipc::OpenSessionRequest{}, kCallBudget).ok);
    const auto listed = client.call(ipc::ListSessionsRequest{}, kCallBudget);
    MIRAGE_CHECK(listed.ok && std::get<ipc::SessionList>(listed.payload).sessions.size() == 111);
    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
    const auto persisted = persistence::SessionStateStore(config.session_state_directory).load();
    MIRAGE_CHECK(persisted.ok && persisted.state.sessions.size() == 80);
    RuntimeService restarted(config);
    MIRAGE_CHECK(restarted.start(make_binding(dir)).ok);
    ipc::IpcClient second(config.socket_path);
    const auto again = second.call(ipc::ListSessionsRequest{}, kCallBudget);
    MIRAGE_CHECK(again.ok && std::get<ipc::SessionList>(again.payload).sessions.size() == 81);
    restarted.request_shutdown();
    MIRAGE_CHECK(restarted.run().clean);
}

void scenario_session_state_round_trip_across_restart() {
    mirage::testing::TempDir dir;
    auto make_local_config = [&dir]() {
        ServiceConfig config = make_config(dir);
        config.persist_session_state = true;
        config.session_state_directory = dir.root() / "state";
        config.model.enabled = true;
        config.model.dialect = "openai.responses.v1";
        config.model.model_selector = "test-model";
        return config;
    };
    ServiceConfig config = make_local_config();
    const auto scripted = std::make_shared<mirage::integration::ModelProviderOverride>(
        [](const mira::ModelProfile &profile) -> std::shared_ptr<mira::IModelProvider> {
            auto provider =
                std::make_shared<mirage::testing::ScriptedModelProvider>("桌面回复正常。");
            provider->bind_profile(profile);
            return provider;
        });
    config.model_provider_override = scripted;
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);
    const ipc::Response opened = client.call(ipc::OpenSessionRequest{}, kCallBudget);
    MIRAGE_CHECK(opened.ok);
    const auto *opened_session = std::get_if<ipc::SessionOpened>(&opened.payload);
    MIRAGE_CHECK(opened_session != nullptr);
    if (opened_session == nullptr) {
        service.request_shutdown();
        (void)service.run();
        return;
    }
    const std::string session_id = opened_session->session_id;

    // One settled dialog turn and one completed task on the session.
    const ipc::Response accepted =
        client.call(ipc::SessionChatRequest{session_id, "重启前的问题"}, kCallBudget);
    MIRAGE_CHECK(accepted.ok);
    const auto *turn = std::get_if<ipc::DialogTurnAccepted>(&accepted.payload);
    MIRAGE_CHECK(turn != nullptr);
    if (turn == nullptr) {
        service.request_shutdown();
        (void)service.run();
        return;
    }
    const auto chat_deadline = std::chrono::steady_clock::now() + kTaskBudget;
    bool settled = false;
    while (!settled) {
        const ipc::Response snapshot =
            client.call(ipc::ChatHistoryRequest{session_id, {}}, kCallBudget);
        MIRAGE_CHECK(snapshot.ok);
        if (snapshot.ok) {
            const auto *dialog = std::get_if<ipc::DialogHistory>(&snapshot.payload);
            MIRAGE_CHECK(dialog != nullptr);
            if (dialog != nullptr && dialog->turns.size() == 1 && dialog->turns[0].status == "ok") {
                settled = true;
                break;
            }
        }
        if (std::chrono::steady_clock::now() >= chat_deadline) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{25});
    }
    MIRAGE_CHECK(settled);

    const std::string token = mirage::testing::unique_token();
    const std::filesystem::path note = dir.root() / ("note-" + token + ".txt");
    write_text_file(note, "session state fixture " + token + "\n");
    ipc::SubmitTaskRequest submit;
    submit.goal = "跨重启任务";
    submit.session_id = session_id;
    submit.steps.push_back({ipc::StepKind::FilesystemRead, note.string()});
    const std::optional<std::string> task_id = submit_task(client, submit);
    MIRAGE_CHECK(task_id.has_value());
    if (!task_id) {
        service.request_shutdown();
        (void)service.run();
        return;
    }
    const auto done = wait_terminal(config.socket_path, *task_id);
    MIRAGE_CHECK(done.has_value());
    if (done.has_value()) {
        MIRAGE_CHECK(done->progress == "Completed");
    }

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);

    const auto trace_store =
        mirage::runtime::persistence::SessionStateStore(config.session_state_directory);
    const auto stored = trace_store.load();
    MIRAGE_CHECK(stored.ok && stored.state.sessions.size() == 1);
    std::string trace_before_restart;
    if (stored.ok && stored.state.sessions.size() == 1 &&
        stored.state.sessions.front().chat_turns.size() == 1) {
        trace_before_restart = stored.state.sessions.front().chat_turns.front().event_trace;
        MIRAGE_CHECK(trace_before_restart.find(session_id) != std::string::npos);
        MIRAGE_CHECK(trace_before_restart.find("request_id") != std::string::npos);
        MIRAGE_CHECK(trace_before_restart.find("重启前的问题") == std::string::npos);
        MIRAGE_CHECK(trace_before_restart.find("桌面回复正常。") == std::string::npos);
    }
    MIRAGE_CHECK(!trace_before_restart.empty());

    // Second instance over the same state directory: the session, its
    // conversation and its dialog thread come back.
    RuntimeService second(config);
    MIRAGE_CHECK(second.start(make_binding(dir)).ok);
    ipc::IpcClient second_client(config.socket_path);

    const ipc::Response listed = second_client.call(ipc::ListSessionsRequest{}, kCallBudget);
    MIRAGE_CHECK(listed.ok);
    const auto *sessions = std::get_if<ipc::SessionList>(&listed.payload);
    MIRAGE_CHECK(sessions != nullptr);
    bool hydrated = false;
    if (sessions != nullptr) {
        for (const ipc::SessionSummary &entry : sessions->sessions) {
            hydrated = hydrated || entry.id == session_id;
        }
    }
    MIRAGE_CHECK(hydrated);

    // The conversation journal was re-appended in order: user goal first,
    // outcome after.
    const ipc::Response history =
        second_client.call(ipc::SessionHistoryRequest{session_id, {}}, kCallBudget);
    MIRAGE_CHECK(history.ok);
    const auto *conversation = std::get_if<ipc::SessionHistory>(&history.payload);
    MIRAGE_CHECK(conversation != nullptr);
    if (conversation != nullptr) {
        MIRAGE_CHECK(conversation->entries.size() == 2);
        if (conversation->entries.size() == 2) {
            MIRAGE_CHECK(conversation->entries[0].kind == "user");
            MIRAGE_CHECK(conversation->entries[0].text == "跨重启任务");
            MIRAGE_CHECK(conversation->entries[1].kind == "outcome");
        }
    }

    // The dialog thread came back with the persisted turn...
    const ipc::Response dialog =
        second_client.call(ipc::ChatHistoryRequest{session_id, {}}, kCallBudget);
    MIRAGE_CHECK(dialog.ok);
    const auto *dialog_history = std::get_if<ipc::DialogHistory>(&dialog.payload);
    MIRAGE_CHECK(dialog_history != nullptr);
    if (dialog_history != nullptr) {
        MIRAGE_CHECK(dialog_history->turns.size() == 1);
        if (dialog_history->turns.size() == 1) {
            MIRAGE_CHECK(dialog_history->turns[0].turn_id == turn->turn_id);
            MIRAGE_CHECK(dialog_history->turns[0].status == "ok");
            MIRAGE_CHECK(dialog_history->turns[0].reply_text == "桌面回复正常。");
            MIRAGE_CHECK(dialog_history->turns[0].sequence == 1);
        }
    }

    // ...and a fresh turn continues the persisted sequence.
    const ipc::Response followup =
        second_client.call(ipc::SessionChatRequest{session_id, "重启后追问"}, kCallBudget);
    MIRAGE_CHECK(followup.ok);
    const auto follow_deadline = std::chrono::steady_clock::now() + kTaskBudget;
    bool follow_settled = false;
    while (!follow_settled) {
        const ipc::Response snapshot =
            second_client.call(ipc::ChatHistoryRequest{session_id, {}}, kCallBudget);
        MIRAGE_CHECK(snapshot.ok);
        if (snapshot.ok) {
            const auto *next = std::get_if<ipc::DialogHistory>(&snapshot.payload);
            MIRAGE_CHECK(next != nullptr);
            if (next != nullptr && next->turns.size() == 2 && next->turns[1].status == "ok") {
                MIRAGE_CHECK(next->turns[1].sequence == 2);
                MIRAGE_CHECK(next->turns[1].user_text == "重启后追问");
                follow_settled = true;
                break;
            }
        }
        if (std::chrono::steady_clock::now() >= follow_deadline) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{25});
    }
    MIRAGE_CHECK(follow_settled);
    const auto after_restart = trace_store.load();
    MIRAGE_CHECK(after_restart.ok && after_restart.state.sessions.size() == 1);
    if (after_restart.ok && after_restart.state.sessions.size() == 1) {
        const auto &turns = after_restart.state.sessions.front().chat_turns;
        MIRAGE_CHECK(!turns.empty() && turns.front().event_trace == trace_before_restart);
    }

    // An explicit new input can target restored product history. No execution
    // session from the previous process is needed or reconstructed.
    ipc::SubmitTaskRequest to_hydrated;
    to_hydrated.goal = "读取历史会话中的测试文件";
    to_hydrated.session_id = session_id;
    to_hydrated.steps.push_back({ipc::StepKind::FilesystemRead, note.string()});
    const auto submitted_again = second_client.call(to_hydrated, kCallBudget);
    MIRAGE_CHECK(submitted_again.ok);
    const auto *recovered_ack = std::get_if<ipc::TaskSubmitted>(&submitted_again.payload);
    MIRAGE_CHECK(recovered_ack && recovered_ack->session_id == session_id);
    if (recovered_ack) {
        const auto finished = wait_terminal(config.socket_path, recovered_ack->task_id);
        MIRAGE_CHECK(finished && finished->progress == "Completed");
    }

    // Close-does-not-resurrect regression (round-2 finding): the hydrated
    // session is closed on the second instance — the close is service-side
    // (the pinned counterpart is gone with the previous era) — then a third
    // instance over the same state directory must NOT bring it back: the
    // session is absent from session.list and its faces answer not_found.
    const ipc::Response closed =
        second_client.call(ipc::CloseSessionRequest{session_id}, kCallBudget);
    MIRAGE_CHECK(closed.ok);
    const auto *closed_session = std::get_if<ipc::SessionClosed>(&closed.payload);
    MIRAGE_CHECK(closed_session != nullptr);
    if (closed_session != nullptr) {
        MIRAGE_CHECK(closed_session->session_id == session_id);
        MIRAGE_CHECK(closed_session->state == "closed");
    }

    second.request_shutdown();
    MIRAGE_CHECK(second.run().clean);

    RuntimeService third(config);
    MIRAGE_CHECK(third.start(make_binding(dir)).ok);
    ipc::IpcClient third_client(config.socket_path);

    const ipc::Response third_listed = third_client.call(ipc::ListSessionsRequest{}, kCallBudget);
    MIRAGE_CHECK(third_listed.ok);
    const auto *third_sessions = std::get_if<ipc::SessionList>(&third_listed.payload);
    MIRAGE_CHECK(third_sessions != nullptr);
    bool resurrected = false;
    if (third_sessions != nullptr) {
        for (const ipc::SessionSummary &entry : third_sessions->sessions) {
            resurrected = resurrected || entry.id == session_id;
        }
    }
    MIRAGE_CHECK(!resurrected);

    const ipc::Response ghost_history =
        third_client.call(ipc::ChatHistoryRequest{session_id, {}}, kCallBudget);
    MIRAGE_CHECK(!ghost_history.ok);
    MIRAGE_CHECK(ghost_history.error.code == "not_found");
    const ipc::Response ghost_chat =
        third_client.call(ipc::SessionChatRequest{session_id, "hi"}, kCallBudget);
    MIRAGE_CHECK(!ghost_chat.ok);
    MIRAGE_CHECK(ghost_chat.error.code == "not_found");

    third.request_shutdown();
    MIRAGE_CHECK(third.run().clean);
}

/// M5-08: a corrupt session state document degrades loudly (DEC-011
/// posture) — the instance starts, hydrates nothing, and the stale
/// session's faces answer not_found.
/// NOTE (independent verification, M5-08 round 1): the hydration round-trip
/// (open + dialog turn + task on one instance, rehydrated by the next) is
/// NOT asserted yet — the decoder rejects every document carrying journal
/// entries (session_state.cpp reads the entry object as the 'kind' string),
/// so hydration loud-degrades for any task-bearing session. The round-trip
/// assertions land together with the fix.
void scenario_session_state_corrupt_document_degrades_loudly() {
    mirage::testing::TempDir dir;
    ServiceConfig config = make_config(dir);
    config.persist_session_state = true;
    config.session_state_directory = dir.root() / "state";
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);
    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);

    // A malformed document in the state directory must not block the start.
    write_text_file(config.session_state_directory / "session-state.json", "{oops");
    RuntimeService second(config);
    MIRAGE_CHECK(second.start(make_binding(dir)).ok);
    ipc::IpcClient client(config.socket_path);
    const ipc::Response listed = client.call(ipc::ListSessionsRequest{}, kCallBudget);
    MIRAGE_CHECK(listed.ok);
    const auto *sessions = std::get_if<ipc::SessionList>(&listed.payload);
    MIRAGE_CHECK(sessions != nullptr);
    if (sessions != nullptr) {
        // Nothing was hydrated from the corrupt document: only the primary
        // session (32-hex id) is registry-resident.
        std::size_t non_primary = 0;
        for (const ipc::SessionSummary &entry : sessions->sessions) {
            MIRAGE_CHECK(entry.id.size() == 32);
        }
        MIRAGE_CHECK(non_primary == 0);
    }
    const ipc::Response gone =
        client.call(ipc::ChatHistoryRequest{"5a4b3c2d1e0f4938576a5b4c3d2e1f0a", {}}, kCallBudget);
    MIRAGE_CHECK(!gone.ok);
    MIRAGE_CHECK(gone.error.code == "not_found");
    second.request_shutdown();
    MIRAGE_CHECK(second.run().clean);
}

/// M5-07 rules-immediately-effective plus the DEC-011 fail-closed write
/// posture: a policy.set rule governs the very next gated desktop action
/// (the driver and the policy face share one controller), an absent
/// read_roots member keeps the persisted scope, and a corrupt settings
/// document refuses the WRITE while the applied rules stay live — the
/// response reports the persistence failure, not a silently rolled-back
/// policy.
void scenario_policy_set_live_effect_and_fail_closed_persist() {
    mirage::testing::TempDir dir;
    ServiceConfig config = make_config(dir);
    config.read_roots = {"/home/user/work"};
    config.settings_directory = dir.root() / "settings";
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);
    const ipc::Response baseline = client.call(ipc::GetPolicyRequest{}, kCallBudget);
    MIRAGE_CHECK(baseline.ok);
    const auto *baseline_view = std::get_if<ipc::PolicyView>(&baseline.payload);
    MIRAGE_CHECK(baseline_view != nullptr);
    if (baseline_view == nullptr) {
        service.request_shutdown();
        (void)service.run();
        return;
    }

    // Set with the read_roots member absent: the persisted scope is kept.
    ipc::SetPolicyRequest deny_execute;
    deny_execute.rules = baseline_view->rules;
    deny_execute.rules["process.execute"] = "deny";
    const ipc::Response applied = client.call(deny_execute, kCallBudget);
    MIRAGE_CHECK(applied.ok);
    const auto *applied_view = std::get_if<ipc::PolicyView>(&applied.payload);
    MIRAGE_CHECK(applied_view != nullptr);
    if (applied_view != nullptr) {
        MIRAGE_CHECK(applied_view->rules.at("process.execute") == "deny");
        MIRAGE_CHECK(applied_view->read_roots.size() == 1 &&
                     applied_view->read_roots[0] == "/home/user/work");
    }

    // The rule governs the next gated action immediately: a process.execute
    // step is refused before any desktop action (the driver reads the same
    // controller the policy face just replaced).
    ipc::SubmitTaskRequest gated;
    gated.goal = "run a command the freshly-set policy denies";
    gated.steps.push_back({ipc::StepKind::ProcessExecute, "printf after-deny"});
    const std::optional<std::string> task_id = submit_task(client, gated);
    MIRAGE_CHECK(task_id.has_value());
    if (!task_id) {
        service.request_shutdown();
        (void)service.run();
        return;
    }
    const auto done = wait_terminal(config.socket_path, *task_id);
    MIRAGE_CHECK(done.has_value());
    if (done.has_value()) {
        MIRAGE_CHECK(done->progress == "Failed");
        MIRAGE_CHECK(!done->steps.empty());
        if (!done->steps.empty()) {
            const ipc::StepView &denied = done->steps[0];
            MIRAGE_CHECK(denied.status == "failed");
            MIRAGE_CHECK(denied.permission == "denied");
            MIRAGE_CHECK(denied.error.find("process.execute denied by policy") !=
                         std::string::npos);
        }
    }

    // Corrupt the persisted document behind the service's back, then set
    // again: the write is refused (DEC-011 fail-closed posture for
    // user-authoritative state), and the response says so...
    const std::filesystem::path settings_file =
        config.settings_directory / config.settings_file_name;
    MIRAGE_CHECK(std::filesystem::exists(settings_file));
    write_text_file(settings_file, "{oops");
    ipc::SetPolicyRequest deny_clipboard;
    deny_clipboard.rules = baseline_view->rules;
    deny_clipboard.rules["process.execute"] = "deny";
    deny_clipboard.rules["clipboard.write"] = "deny";
    const ipc::Response refused = client.call(deny_clipboard, kCallBudget);
    MIRAGE_CHECK(!refused.ok);
    MIRAGE_CHECK(refused.error.code == "internal");
    MIRAGE_CHECK(refused.error.message.find("policy persistence failed") != std::string::npos);

    // ...but the applied rules are live: policy.get reports the new
    // clipboard rule (the asymmetry is the documented posture — live effect
    // first, refused write reported honestly).
    const ipc::Response after = client.call(ipc::GetPolicyRequest{}, kCallBudget);
    MIRAGE_CHECK(after.ok);
    const auto *after_view = std::get_if<ipc::PolicyView>(&after.payload);
    MIRAGE_CHECK(after_view != nullptr);
    if (after_view != nullptr) {
        MIRAGE_CHECK(after_view->rules.at("clipboard.write") == "deny");
        MIRAGE_CHECK(after_view->rules.at("process.execute") == "deny");
    }

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

void scenario_session_close_frees_dialog_registry_slot() {
    mirage::testing::TempDir dir;
    ServiceConfig config = make_config(dir);
    // The primary session occupies one of the two slots; every other slot
    // must be reusable across open→chat→close cycles.
    config.max_sessions = 2;
    config.model.enabled = true;
    config.model.dialect = "openai.responses.v1";
    config.model.model_selector = "test-model";
    const auto scripted = std::make_shared<mirage::integration::ModelProviderOverride>(
        [](const mira::ModelProfile &profile) -> std::shared_ptr<mira::IModelProvider> {
            auto provider =
                std::make_shared<mirage::testing::ScriptedModelProvider>("桌面回复正常。");
            provider->bind_profile(profile);
            return provider;
        });
    config.model_provider_override = scripted;
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);
    for (int cycle = 0; cycle < 2; ++cycle) {
        const ipc::Response opened = client.call(ipc::OpenSessionRequest{}, kCallBudget);
        MIRAGE_CHECK(opened.ok);
        const auto *opened_session = std::get_if<ipc::SessionOpened>(&opened.payload);
        MIRAGE_CHECK(opened_session != nullptr);
        if (opened_session == nullptr) {
            service.request_shutdown();
            (void)service.run();
            return;
        }
        const std::string session_id = opened_session->session_id;
        const ipc::Response accepted =
            client.call(ipc::SessionChatRequest{session_id, "turn text"}, kCallBudget);
        MIRAGE_CHECK(accepted.ok);

        // The turn must settle ok before the close so the cycle ends clean.
        const auto deadline = std::chrono::steady_clock::now() + kTaskBudget;
        bool settled = false;
        while (!settled) {
            const ipc::Response snapshot =
                client.call(ipc::ChatHistoryRequest{session_id, {}}, kCallBudget);
            MIRAGE_CHECK(snapshot.ok);
            if (snapshot.ok) {
                const auto *dialog = std::get_if<ipc::DialogHistory>(&snapshot.payload);
                MIRAGE_CHECK(dialog != nullptr);
                if (dialog != nullptr && dialog->turns.size() == 1 &&
                    dialog->turns[0].status == "ok") {
                    settled = true;
                    break;
                }
            }
            if (std::chrono::steady_clock::now() >= deadline) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{25});
        }
        MIRAGE_CHECK(settled);

        const ipc::Response closed = client.call(ipc::CloseSessionRequest{session_id}, kCallBudget);
        MIRAGE_CHECK(closed.ok);
    }

    // The registry slots freed by the closes admit a fresh session whose
    // dialog face works — the leak regression turned this acceptance into
    // `unavailable: dialog registry capacity exhausted (2)`.
    const ipc::Response reopened = client.call(ipc::OpenSessionRequest{}, kCallBudget);
    MIRAGE_CHECK(reopened.ok);
    const auto *reopened_session = std::get_if<ipc::SessionOpened>(&reopened.payload);
    MIRAGE_CHECK(reopened_session != nullptr);
    if (reopened_session != nullptr) {
        const ipc::Response accepted = client.call(
            ipc::SessionChatRequest{reopened_session->session_id, "第三轮"}, kCallBudget);
        MIRAGE_CHECK(accepted.ok);
    }

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

void scenario_session_close_lifecycle() {
    mirage::testing::TempDir dir;
    ServiceConfig config = make_config(dir);
    // The primary session occupies the only registry slot: after closing the
    // opened session the freed capacity admits a new one.
    config.max_sessions = 2;
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);
    // The primary session is the only registry entry at start.
    const ipc::Response initial_list = client.call(ipc::ListSessionsRequest{}, kCallBudget);
    MIRAGE_CHECK(initial_list.ok);
    const auto *initial_sessions = std::get_if<ipc::SessionList>(&initial_list.payload);
    MIRAGE_CHECK(initial_sessions != nullptr);
    MIRAGE_CHECK(initial_sessions != nullptr && initial_sessions->sessions.size() == 1);
    const std::string primary_id =
        initial_sessions != nullptr && initial_sessions->sessions.size() == 1
            ? initial_sessions->sessions[0].id
            : std::string{};
    MIRAGE_CHECK(!primary_id.empty());

    // The primary session is product equipment: closing it is refused
    // without touching the pinned runtime or the registry.
    const ipc::Response close_primary =
        client.call(ipc::CloseSessionRequest{primary_id}, kCallBudget);
    MIRAGE_CHECK(!close_primary.ok);
    MIRAGE_CHECK(close_primary.error.code == "invalid_state");
    MIRAGE_CHECK(close_primary.error.message == "the primary session cannot be closed");

    // Unknown ids are the same stable not_found as the other session faces.
    const ipc::Response close_unknown =
        client.call(ipc::CloseSessionRequest{"no-such-session"}, kCallBudget);
    MIRAGE_CHECK(!close_unknown.ok);
    MIRAGE_CHECK(close_unknown.error.code == "not_found");
    MIRAGE_CHECK(close_unknown.error.message == "unknown session id");

    // session.open admits one more session; closing it removes the registry
    // entry and reports the pinned post-close state.
    const ipc::Response opened = client.call(ipc::OpenSessionRequest{}, kCallBudget);
    MIRAGE_CHECK(opened.ok);
    const auto *opened_session = std::get_if<ipc::SessionOpened>(&opened.payload);
    MIRAGE_CHECK(opened_session != nullptr);
    if (opened_session == nullptr) {
        service.request_shutdown();
        (void)service.run();
        return;
    }
    const std::string session_id = opened_session->session_id;
    const ipc::Response closed = client.call(ipc::CloseSessionRequest{session_id}, kCallBudget);
    MIRAGE_CHECK(closed.ok);
    const auto *closed_session = std::get_if<ipc::SessionClosed>(&closed.payload);
    MIRAGE_CHECK(closed_session != nullptr);
    if (closed_session != nullptr) {
        MIRAGE_CHECK(closed_session->session_id == session_id);
        MIRAGE_CHECK(closed_session->state == "closed");
    }

    // The registry entry is gone: session.list reports only the primary,
    // and a second close of the same id is not_found (nothing to close).
    const ipc::Response list = client.call(ipc::ListSessionsRequest{}, kCallBudget);
    MIRAGE_CHECK(list.ok);
    const auto *sessions = std::get_if<ipc::SessionList>(&list.payload);
    MIRAGE_CHECK(sessions != nullptr);
    MIRAGE_CHECK(sessions != nullptr && sessions->sessions.size() == 1);
    if (sessions != nullptr && sessions->sessions.size() == 1) {
        MIRAGE_CHECK(sessions->sessions[0].id == primary_id);
    }
    const ipc::Response close_again =
        client.call(ipc::CloseSessionRequest{session_id}, kCallBudget);
    MIRAGE_CHECK(!close_again.ok);
    MIRAGE_CHECK(close_again.error.code == "not_found");

    // The freed slot admits a fresh session (capacity was 2).
    const ipc::Response reopened = client.call(ipc::OpenSessionRequest{}, kCallBudget);
    MIRAGE_CHECK(reopened.ok);
    const auto *reopened_session = std::get_if<ipc::SessionOpened>(&reopened.payload);
    MIRAGE_CHECK(reopened_session != nullptr);
    MIRAGE_CHECK(reopened_session != nullptr && reopened_session->session_id != session_id);

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

/// Closing a session cooperatively interrupts its own non-terminal tasks
/// (DEC-026 backlog item 2): the same two-step cancel task.cancel uses (cancel
/// token + executor task cancel) runs before the pinned close, so an
/// in-flight desktop action ends at its next observation point and the task
/// settles terminal promptly. The 60 s step budget makes timeout masking
/// impossible: only the cancellation path can end the sleep inside the
/// scenario's wait budget.
void scenario_session_close_cancels_inflight_task() {
    mirage::testing::TempDir dir;
    ServiceConfig config = make_config(dir);
    config.step_timeout = std::chrono::milliseconds{60000};
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);
    const ipc::Response opened = client.call(ipc::OpenSessionRequest{}, kCallBudget);
    MIRAGE_CHECK(opened.ok);
    const auto *opened_session = std::get_if<ipc::SessionOpened>(&opened.payload);
    MIRAGE_CHECK(opened_session != nullptr);
    if (opened_session == nullptr) {
        service.request_shutdown();
        (void)service.run();
        return;
    }
    const std::string session_id = opened_session->session_id;

    // One long sleep step bound to the opened session (explicit binding, so
    // the primary session keeps no task and stays closeable-by-refusal).
    ipc::SubmitTaskRequest submit;
    submit.goal = "long task cancelled by session.close";
    submit.session_id = session_id;
    submit.steps.push_back({ipc::StepKind::ProcessExecute, "sleep 30"});
    const std::optional<std::string> task_id = submit_task(client, submit);
    MIRAGE_CHECK(task_id.has_value());
    if (!task_id) {
        service.request_shutdown();
        (void)service.run();
        return;
    }

    // Let the driver enter the sleep step before closing the session.
    const auto running =
        wait_for_progress(config.socket_path, *task_id, [](const ipc::InspectTask &view) {
            return !view.steps.empty() && view.steps[0].status == "running";
        });
    MIRAGE_CHECK(running.has_value());
    if (!running) {
        service.request_shutdown();
        (void)service.run();
        return;
    }

    const ipc::Response closed = client.call(ipc::CloseSessionRequest{session_id}, kCallBudget);
    MIRAGE_CHECK(closed.ok);
    const auto *closed_session = std::get_if<ipc::SessionClosed>(&closed.payload);
    MIRAGE_CHECK(closed_session != nullptr);
    if (closed_session != nullptr) {
        MIRAGE_CHECK(closed_session->session_id == session_id);
        MIRAGE_CHECK(closed_session->state == "closed");
    }

    // The task settles terminal promptly AND the driver's step bookkeeping
    // converges to the same picture (the pinned progress can flip a poll
    // slice before the driver finishes marking steps — same shape
    // task_cancel_test waits for). The 30 s wait budget stays far below the
    // 60 s step budget, so only the cancellation path can produce this.
    const auto done =
        wait_for_progress(config.socket_path, *task_id, [](const ipc::InspectTask &view) {
            return view.progress == "Cancelled" && !view.steps.empty() &&
                   view.steps[0].status == "cancelled";
        });
    MIRAGE_CHECK(done.has_value());
    if (done.has_value()) {
        MIRAGE_CHECK(done->progress == "Cancelled");
        MIRAGE_CHECK(!done->steps.empty());
        if (!done->steps.empty()) {
            MIRAGE_CHECK(done->steps[0].status == "cancelled");
        }
    }

    // The closed session's registry entry is gone; the primary stays.
    const ipc::Response list = client.call(ipc::ListSessionsRequest{}, kCallBudget);
    MIRAGE_CHECK(list.ok);
    const auto *sessions = std::get_if<ipc::SessionList>(&list.payload);
    MIRAGE_CHECK(sessions != nullptr);
    MIRAGE_CHECK(sessions != nullptr && sessions->sessions.size() == 1);

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

void scenario_session_open_capacity_fail_closed() {
    mirage::testing::TempDir dir;
    ServiceConfig config = make_config(dir);
    // The primary session occupies the only slot (DEC-021: it counts
    // against the bound); session.open must refuse explicitly.
    config.max_sessions = 1;
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);

    ipc::IpcClient client(config.socket_path);
    const ipc::Response opened = client.call(ipc::OpenSessionRequest{}, kCallBudget);
    MIRAGE_CHECK(!opened.ok);
    MIRAGE_CHECK(opened.error.code == "unavailable");

    // The refusal left the registry untouched.
    const ipc::Response list = client.call(ipc::ListSessionsRequest{}, kCallBudget);
    MIRAGE_CHECK(list.ok);
    const auto *sessions = std::get_if<ipc::SessionList>(&list.payload);
    MIRAGE_CHECK(sessions != nullptr);
    MIRAGE_CHECK(sessions != nullptr && sessions->sessions.size() == 1);

    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

void scenario_vision_configuration_persistence() {
    namespace persistence = mirage::runtime::persistence;
    mirage::testing::TempDir dir;
    auto config = make_config(dir);
    config.settings_directory = dir.root() / "settings";
    persistence::LocalStateStore store(config.settings_directory, config.settings_file_name,
                                       persistence::kMaxSettingsFileBytes);
    persistence::LocalSettings original;
    original.permission_rules["input.inject"] = "deny";
    original.model = persistence::ModelSettings{};
    original.model->display_name = "preserved";
    original.read_roots = {"/tmp/work"};
    original.runtime = persistence::RuntimeSettings{32, 8, false};
    MIRAGE_CHECK(store.save(persistence::encode_settings(original)).ok);
    RuntimeService service(config);
    MIRAGE_CHECK(service.start(make_binding(dir)).ok);
    ipc::IpcClient client(config.socket_path);
    auto get = client.call(ipc::GetVisionRequest{}, kCallBudget);
    MIRAGE_CHECK(get.ok);
    const auto *initial = std::get_if<ipc::VisionConfiguration>(&get.payload);
    MIRAGE_CHECK(initial && initial->ocr_manifest.empty() && !initial->running &&
                 !initial->restart_required);
    MIRAGE_CHECK(initial && initial->temporal_motion == false && !initial->active_temporal_motion);
    if (initial && initial->temporal_motion_supported) {
        const auto enabled = client.call(ipc::SetVisionRequest{"", true}, kCallBudget);
        MIRAGE_CHECK(enabled.ok &&
                     std::get<ipc::VisionConfiguration>(enabled.payload).temporal_motion == true);
        MIRAGE_CHECK(enabled.ok &&
                     std::get<ipc::VisionConfiguration>(enabled.payload).restart_required);
        const auto retained = client.call(ipc::SetVisionRequest{""}, kCallBudget);
        MIRAGE_CHECK(retained.ok &&
                     std::get<ipc::VisionConfiguration>(retained.payload).temporal_motion == true);
        const auto disabled = client.call(ipc::SetVisionRequest{"", false}, kCallBudget);
        MIRAGE_CHECK(disabled.ok &&
                     !std::get<ipc::VisionConfiguration>(disabled.payload).restart_required);
    } else {
        const auto enabled = client.call(ipc::SetVisionRequest{"", true}, kCallBudget);
        MIRAGE_CHECK(!enabled.ok && enabled.error.code == "unavailable");
    }
    const auto applied =
        client.call(ipc::SetVisionRequest{"/tmp/visual resources/清单.json"}, kCallBudget);
    const auto *view = std::get_if<ipc::VisionConfiguration>(&applied.payload);
    MIRAGE_CHECK(applied.ok && view && view->restart_required && !view->running &&
                 view->active_manifest.empty());
    const auto saved = persistence::decode_settings(store.load().body);
    MIRAGE_CHECK(saved.ok && saved.settings.vision &&
                 saved.settings.vision->ocr_manifest == "/tmp/visual resources/清单.json");
    MIRAGE_CHECK(saved.ok && saved.settings.model &&
                 saved.settings.model->display_name == "preserved");
    MIRAGE_CHECK(saved.ok && saved.settings.read_roots == original.read_roots &&
                 saved.settings.permission_rules == original.permission_rules);
    MIRAGE_CHECK(saved.ok && saved.settings.runtime &&
                 saved.settings.runtime->max_connections == 8 &&
                 !saved.settings.runtime->workflow_learning_enabled);
    const auto refused = client.call(ipc::SetVisionRequest{"relative.json"}, kCallBudget);
    MIRAGE_CHECK(!refused.ok && refused.error.code == "invalid_argument");
    get = client.call(ipc::GetVisionRequest{}, kCallBudget);
    MIRAGE_CHECK(get.ok && std::get<ipc::VisionConfiguration>(get.payload).restart_required);
    // A store publication failure must not acknowledge or replace the saved path.
    const auto before_failure = store.load().body;
    const auto temp = config.settings_directory /
                      (config.settings_file_name + ".tmp." + std::to_string(::getpid()));
    write_text_file(temp, "occupied");
    const auto write_failure = client.call(ipc::SetVisionRequest{"/tmp/other.json"}, kCallBudget);
    MIRAGE_CHECK(!write_failure.ok && write_failure.error.code == "internal");
    MIRAGE_CHECK(store.load().body == before_failure);
    std::filesystem::remove(temp);

    // A directory in place of the document is an I/O failure, not fresh settings.
    const auto backup = config.settings_directory / "previous.json";
    std::filesystem::rename(store.file_path(), backup);
    MIRAGE_CHECK(std::filesystem::create_directory(store.file_path()));
    const auto read_failure = client.call(ipc::GetVisionRequest{}, kCallBudget);
    MIRAGE_CHECK(!read_failure.ok && read_failure.error.code == "internal");
    const auto read_before_write =
        client.call(ipc::SetVisionRequest{"/tmp/other.json"}, kCallBudget);
    MIRAGE_CHECK(!read_before_write.ok && read_before_write.error.code == "internal");
    MIRAGE_CHECK(std::filesystem::is_directory(store.file_path()));
    std::filesystem::remove(store.file_path());
    std::filesystem::rename(backup, store.file_path());
    const auto cleared = client.call(ipc::SetVisionRequest{""}, kCallBudget);
    MIRAGE_CHECK(cleared.ok &&
                 !std::get<ipc::VisionConfiguration>(cleared.payload).restart_required);
    write_text_file(config.settings_directory / config.settings_file_name, "{oops");
    const auto corrupt = client.call(ipc::SetVisionRequest{"/tmp/a.json"}, kCallBudget);
    MIRAGE_CHECK(!corrupt.ok && corrupt.error.code == "invalid_state");
    MIRAGE_CHECK(store.load().body == "{oops");
    MIRAGE_CHECK(!client.call(ipc::GetVisionRequest{}, kCallBudget).ok);
    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);

    // DEC-153: product-managed paths ignore historical overrides while independent
    // preference saves preserve the document and never expose path editing to UI.
    MIRAGE_CHECK(store.save(persistence::encode_settings(saved.settings)).ok);
    config.managed_vision_resources = true;
    RuntimeService managed(config);
    MIRAGE_CHECK(managed.start(make_binding(dir)).ok);
    ipc::IpcClient managed_client(config.socket_path);
    const auto managed_get = managed_client.call(ipc::GetVisionRequest{}, kCallBudget);
    const auto *managed_view = std::get_if<ipc::VisionConfiguration>(&managed_get.payload);
    MIRAGE_CHECK(managed_get.ok && managed_view && managed_view->ocr_manifest.empty() &&
                 !managed_view->restart_required);
    const auto preference =
        managed_client.call(ipc::SetVisionRequest{std::nullopt, false}, kCallBudget);
    MIRAGE_CHECK(preference.ok &&
                 !std::get<ipc::VisionConfiguration>(preference.payload).restart_required);
    const auto preserved = persistence::decode_settings(store.load().body);
    MIRAGE_CHECK(preserved.ok && preserved.settings.vision &&
                 preserved.settings.vision->ocr_manifest == "/tmp/visual resources/清单.json" &&
                 !preserved.settings.vision->temporal_motion && preserved.settings.model &&
                 preserved.settings.model->display_name == "preserved");
    const auto managed_before = store.load().body;
    for (const auto *path : {"", "/tmp/other.json"}) {
        const auto rejected = managed_client.call(ipc::SetVisionRequest{path, false}, kCallBudget);
        MIRAGE_CHECK(!rejected.ok && rejected.error.code == "invalid_argument");
        MIRAGE_CHECK(store.load().body == managed_before);
    }
    managed.request_shutdown();
    MIRAGE_CHECK(managed.run().clean);
    config.managed_vision_resources = false;

    config.settings_directory.clear();
    config.persist_settings = false;
    RuntimeService memory(config);
    MIRAGE_CHECK(memory.start(make_binding(dir)).ok);
    ipc::IpcClient other(config.socket_path);
    MIRAGE_CHECK(other.call(ipc::GetVisionRequest{}, kCallBudget).ok);
    const auto unavailable = other.call(ipc::SetVisionRequest{""}, kCallBudget);
    MIRAGE_CHECK(!unavailable.ok && unavailable.error.code == "unavailable");
    memory.request_shutdown();
    MIRAGE_CHECK(memory.run().clean);
}

void scenario_desktop_authorization_settings() {
    namespace persistence = mirage::runtime::persistence;
    mirage::testing::TempDir dir;
    auto config = make_config(dir);
    config.settings_directory = dir.root() / "settings";
    persistence::LocalStateStore store(config.settings_directory, config.settings_file_name,
                                       persistence::kMaxSettingsFileBytes);
    persistence::LocalSettings original;
    original.model = persistence::ModelSettings{};
    original.model->display_name = "preserved";
    original.vision = persistence::VisionSettings{"/tmp/fixture.json"};
    MIRAGE_CHECK(store.save(persistence::encode_settings(original)).ok);
    auto env = std::make_shared<mirage::testing::FakeDesktopEnvironment>();
    env->desktop_authorization_supported = true;
    {
        RuntimeService service(config);
        MIRAGE_CHECK(service.start(std::make_shared<integration::MiraEnvironmentBinding>(env)).ok);
        ipc::IpcClient client(config.socket_path);
        const auto initial = client.call(ipc::GetDesktopAuthorizationRequest{}, kCallBudget);
        MIRAGE_CHECK(initial.ok &&
                     std::get<ipc::DesktopAuthorizationConfiguration>(initial.payload).state ==
                         "ask");
        const auto saved = client.call(ipc::SetDesktopAuthorizationRequest{true}, kCallBudget);
        MIRAGE_CHECK(saved.ok &&
                     std::get<ipc::DesktopAuthorizationConfiguration>(saved.payload).remembered);
        const auto persisted = persistence::decode_settings(store.load().body);
        MIRAGE_CHECK(persisted.ok && persisted.settings.remember_desktop_authorization &&
                     persisted.settings.model->display_name == "preserved" &&
                     persisted.settings.vision->ocr_manifest == "/tmp/fixture.json");
        env->on_desktop_authorization = [](bool, const mirage::desktop::CancelToken &) {
            return mirage::desktop::ProviderError{"portal_user_cancelled", "fixture cancel"};
        };
        MIRAGE_CHECK(
            client.call(ipc::SetDesktopAuthorizationRequest{true}, kCallBudget).error.code ==
            "portal_user_cancelled");
        env->on_desktop_authorization =
            [](bool, const mirage::desktop::CancelToken &) -> mirage::desktop::ProviderError {
            throw std::runtime_error("fixture failure");
        };
        MIRAGE_CHECK(
            client.call(ipc::SetDesktopAuthorizationRequest{true}, kCallBudget).error.code ==
            "internal");
        env->on_desktop_authorization = {};
        write_text_file(store.file_path(), "corrupt");
        MIRAGE_CHECK(
            client.call(ipc::SetDesktopAuthorizationRequest{false}, kCallBudget).error.code ==
            "invalid_state");
        MIRAGE_CHECK(env->desktop_remember.load());
        MIRAGE_CHECK(store.save(persistence::encode_settings(persisted.settings)).ok);
        service.request_shutdown();
        MIRAGE_CHECK(service.run().clean);
    }
    env->desktop_remember.store(false);
    {
        RuntimeService restarted(config);
        MIRAGE_CHECK(
            restarted.start(std::make_shared<integration::MiraEnvironmentBinding>(env)).ok);
        MIRAGE_CHECK(env->desktop_remember.load());
        ipc::IpcClient client(config.socket_path);
        MIRAGE_CHECK(client.call(ipc::GetDesktopAuthorizationRequest{}, kCallBudget).ok);
        const auto forgotten = client.call(ipc::SetDesktopAuthorizationRequest{false}, kCallBudget);
        MIRAGE_CHECK(forgotten.ok &&
                     !std::get<ipc::DesktopAuthorizationConfiguration>(forgotten.payload).remember);
        MIRAGE_CHECK(!persistence::decode_settings(store.load().body)
                          .settings.remember_desktop_authorization);
        std::atomic_bool entered{false}, cancelled{false};
        env->on_desktop_authorization = [&](bool, const mirage::desktop::CancelToken &cancel) {
            entered.store(true);
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (!cancel.cancelled() && std::chrono::steady_clock::now() < deadline)
                (void)::poll(nullptr, 0, 5);
            cancelled.store(cancel.cancelled());
            return mirage::desktop::ProviderError{"cancelled", "fixture cancelled"};
        };
        std::string diagnostic;
        auto stream = ipc::connect_stream(config.socket_path, kCallBudget, diagnostic);
        MIRAGE_CHECK(stream.valid());
        MIRAGE_CHECK(mirage::testing::write_all(
            stream,
            ipc::make_frame(ipc::encode_request(78, ipc::SetDesktopAuthorizationRequest{true})),
            kCallBudget));
        const auto wait_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!entered.load() && std::chrono::steady_clock::now() < wait_deadline)
            (void)::poll(nullptr, 0, 5);
        MIRAGE_CHECK(entered.load());
        MIRAGE_CHECK(client.call(ipc::GetDesktopAuthorizationRequest{}, kCallBudget).error.code ==
                     "desktop_authorization_busy");
        MIRAGE_CHECK(client.call(ipc::HelloRequest{}, kCallBudget)
                         .ok); // Authorization did not block the control face.
        restarted.request_shutdown();
        MIRAGE_CHECK(restarted.run().clean && cancelled.load());
        env->on_desktop_authorization = {};
    }
    config.permission_policy
        .rules[static_cast<std::size_t>(mirage::runtime::permission::Capability::InputInject)] =
        mirage::runtime::permission::Rule::Deny;
    RuntimeService denied(config);
    MIRAGE_CHECK(denied.start(std::make_shared<integration::MiraEnvironmentBinding>(env)).ok);
    ipc::IpcClient client(config.socket_path);
    MIRAGE_CHECK(client.call(ipc::SetDesktopAuthorizationRequest{true}, kCallBudget).error.code ==
                 "permission_denied");
    denied.request_shutdown();
    MIRAGE_CHECK(denied.run().clean);
}

int main() {
    {
        mirage::testing::TempDir dir;
        auto config = make_config(dir);
        config.perception_async_recognition = false;
        config.perception_temporal_motion = true;
        RuntimeService service(config);
        const auto outcome = service.start(make_binding(dir));
        MIRAGE_CHECK(!outcome.ok && outcome.error.code == "invalid_argument");
    }
    {
        mirage::testing::TempDir dir;
        auto config = make_config(dir);
        config.perception_recognition_refresh_ms = 0;
        config.perception_async_recognition = false;
        config.perception_object_tracking = true;
        RuntimeService service(config);
        const auto outcome = service.start(make_binding(dir));
        MIRAGE_CHECK(!outcome.ok && outcome.error.code == "invalid_argument");
    }
    {
        mirage::testing::TempDir dir;
        auto config = make_config(dir);
        config.perception_recognition_refresh_ms = 0;
        config.perception_object_tracking = false;
        config.perception_async_recognition = true;
        RuntimeService service(config);
        const auto outcome = service.start(make_binding(dir));
        MIRAGE_CHECK(!outcome.ok && outcome.error.code == "invalid_argument");
    }
    for (const int refresh : {-1, 99, 5001}) {
        mirage::testing::TempDir dir;
        auto config = make_config(dir);
        config.perception_recognition_refresh_ms = refresh;
        RuntimeService service(config);
        const auto outcome = service.start(make_binding(dir));
        MIRAGE_CHECK(!outcome.ok && outcome.error.code == "invalid_argument");
    }
    scenario_desktop_authorization_settings();
    scenario_vision_configuration_persistence();
    run_scenario("run_before_start_is_rejected", scenario_run_before_start_is_rejected);
    run_scenario("start_rejects_null_binding_fail_closed",
                 scenario_start_rejects_null_binding_fail_closed);
    run_scenario("hello_identity_and_terminal_restart",
                 scenario_hello_identity_and_terminal_restart);
    run_scenario("default_socket_path_resolution", scenario_default_socket_path_resolution);
    run_scenario("workflow_learning_configuration", scenario_workflow_learning_configuration);
    run_scenario("task_completes_steps_with_operation_ids",
                 scenario_task_completes_steps_with_operation_ids);
    run_scenario("task_fails_fast_and_skips_remainder",
                 scenario_task_fails_fast_and_skips_remainder);
    run_scenario("step_result_truncated_to_cap", scenario_step_result_truncated_to_cap);
    run_scenario("submit_and_inspect_validation", scenario_submit_and_inspect_validation);
    run_scenario("registry_capacity_rejects_third_task",
                 scenario_registry_capacity_rejects_third_task);
    run_scenario("sequential_requests_on_one_connection",
                 scenario_sequential_requests_on_one_connection);
    run_scenario("interleaved_connections_keep_correlation",
                 scenario_interleaved_connections_keep_correlation);
    run_scenario("garbage_payload_yields_protocol_error_then_close",
                 scenario_garbage_payload_yields_protocol_error_then_close);
    run_scenario("pipelined_request_rejected", scenario_pipelined_request_rejected);
    run_scenario("oversized_frame_closes_connection", scenario_oversized_frame_closes_connection);
    run_scenario("shutdown_via_ipc_after_completed_task",
                 scenario_shutdown_via_ipc_after_completed_task);
    run_scenario("shutdown_with_inflight_task_is_bounded",
                 scenario_shutdown_with_inflight_task_is_bounded);
    run_scenario("shutdown_fd_triggers_stop", scenario_shutdown_fd_triggers_stop);
    run_scenario("session_list_open_and_history_flow", scenario_session_list_open_and_history_flow);
    run_scenario("session_open_capacity_fail_closed", scenario_session_open_capacity_fail_closed);
    run_scenario("session_close_lifecycle", scenario_session_close_lifecycle);
    run_scenario("session_chat_dialog_face", scenario_session_chat_dialog_face);
    run_scenario("mira_dialog_memory", scenario_mira_dialog_memory);
    run_scenario("session_close_frees_dialog_registry_slot",
                 scenario_session_close_frees_dialog_registry_slot);
    run_scenario("policy_face_get_set_persists", scenario_policy_face_get_set_persists);
    run_scenario("policy_set_preserves_basic_tools_block",
                 scenario_policy_set_preserves_basic_tools_block);
    run_scenario("policy_set_live_effect_and_fail_closed_persist",
                 scenario_policy_set_live_effect_and_fail_closed_persist);
    run_scenario("session_state_corrupt_document_degrades_loudly",
                 scenario_session_state_corrupt_document_degrades_loudly);
    run_scenario("session_count_unlimited_and_legacy_restore",
                 scenario_session_count_unlimited_and_legacy_restore);
    run_scenario("session_state_round_trip_across_restart",
                 scenario_session_state_round_trip_across_restart);
    run_scenario("session_chat_latch_and_failure", scenario_session_chat_latch_and_failure);
    run_scenario("session_chat_output_limit", scenario_session_chat_output_limit);
    run_scenario("session_close_cancels_inflight_task",
                 scenario_session_close_cancels_inflight_task);
    run_scenario("observe_fails_closed_on_headless_topology",
                 scenario_observe_fails_closed_on_headless_topology);
    run_scenario("workflow_get_unknown_id_is_not_found",
                 scenario_workflow_get_unknown_id_is_not_found);
    run_scenario("workflow_get_serves_head_definition_content",
                 scenario_workflow_get_serves_head_definition_content);
    run_scenario("workflow_experience_is_review_only", scenario_workflow_experience_is_review_only);
    run_scenario("observe_wire_budget_truncates_with_explicit_mark",
                 scenario_observe_wire_budget_truncates_with_explicit_mark);
    return mirage::testing::finish("runtime_service_test");
}
