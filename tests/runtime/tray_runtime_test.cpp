#include "../../runtime/service/src/pet_process.hpp"
#include "../support/ipc_io.hpp"
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <kairo/comm/channel.hpp>
#include <kairo/comm/phase_gate.hpp>
#include <memory>
#include <mira/model_provider.hpp>
#include <mirage/desktop/clipboard_provider.hpp>
#include <mirage/integration/mira_environment_binding.hpp>
#include <mirage/integration/model_layer.hpp>
#include <mirage/runtime/ipc/client.hpp>
#include <mirage/runtime/runtime_service.hpp>
#include <optional>
#include <poll.h>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <unistd.h>

namespace ipc = mirage::runtime::ipc;
namespace desktop = mirage::desktop;
using namespace std::chrono_literals;
namespace {
class Environment final : public desktop::DesktopEnvironment {
  public:
    desktop::EnvironmentInfo info() const override { return {"tray-test", "private"}; }
};
class SlowClipboard final : public desktop::DesktopEnvironment, public desktop::ClipboardProvider {
  public:
    std::atomic_int writes{0};
    desktop::EnvironmentInfo info() const override { return {"slow-workflow", "private"}; }
    desktop::ClipboardProvider *clipboard() override { return this; }
    desktop::ClipboardReadOutcome read_text(const desktop::ClipboardReadLimits &,
                                            const desktop::CancelToken &) override {
        return {true, "fixture", {}};
    }
    desktop::ClipboardWriteOutcome write_text(const std::string &,
                                              const desktop::ClipboardWriteLimits &,
                                              const desktop::CancelToken &) override {
        // Finite provider work on the workflow's Executor task. Several
        // maintenance ticks arrive while drive + monitor + dispatch are busy.
        (void)::poll(nullptr, 0, 1800);
        ++writes;
        return {true, false, {}};
    }
};
class Carrier final : public desktop::TrayCarrier {
  public:
    bool refuse = false;
    std::atomic_bool break_now{false};
    kairo::comm::MpscChannel<desktop::TrayAction> commands{{.capacity = 8, .name = "fixture-tray"}};
    RunReport run(const desktop::TrayCarrierContext &context,
                  const std::function<bool()> &stop) override {
        if (refuse)
            return {false, "fixture registration refused"};
        if (context.on_ready)
            context.on_ready();
        while (!stop() && !break_now.load()) {
            (void)context.load_state();
            desktop::TrayAction action{};
            if (commands.receive_for(action, 10ms))
                context.on_action(action);
        }
        return {!break_now.load(), break_now.load() ? "fixture host lost" : ""};
    }
    void wakeup() override {}
};
class Frontend final : public desktop::FrontendProcess {
  public:
    bool fail_open = false, throw_open = false, fail_stop = false;
    kairo::comm::PhaseGate *stop_gate = nullptr;
    std::int64_t spawned_pid = 777;
    int opened = 0, stopped = 0, exclusions = 0;
    std::int64_t current = 0;
    bool open(const std::string &, std::string &diagnostic) override {
        if (throw_open)
            throw std::runtime_error("fixture launch exception");
        if (fail_open) {
            diagnostic = "fixture launch refused";
            return false;
        }
        if (!current) {
            current = spawned_pid;
            ++opened;
        }
        return true;
    }
    std::int64_t pid() override { return current; }
    desktop::PresentationExclusion exclude_presentation(const desktop::CancelToken &) override {
        ++exclusions;
        return {{}, {"fixture_exclusion", "fixture backend reached"}};
    }
    bool stop(std::string &diagnostic) override {
        if (stop_gate)
            (void)stop_gate->wait_for(1, 5s);
        ++stopped;
        current = 0;
        if (fail_stop)
            diagnostic = "fixture child did not exit";
        return !fail_stop;
    }
};
class HeldProvider final : public mira::IModelProvider {
  public:
    explicit HeldProvider(mira::ModelProfile profile) : profile_(std::move(profile)) {}
    const mira::ModelProfile &profile() const override { return profile_; }
    mira::Result<mira::ModelResponse> infer(const mira::ModelRequest &request,
                                            const mira::OperationContext &context,
                                            const mira::ProviderInferOptions &) override {
        while (!context.cancelled_or_expired(mira::Timestamp::now()))
            (void)::poll(nullptr, 0, 2);
        mira::ModelResponse reply;
        reply.contract_version = {1, 0};
        reply.request_id = request.request_id;
        reply.operation_id = request.operation_id;
        reply.profile_id = profile_.id;
        reply.requested_model = profile_.model_selector;
        reply.status = mira::ModelCompletionStatus::Cancelled;
        return reply;
    }

  private:
    mira::ModelProfile profile_;
};
auto binding() {
    return std::make_shared<mirage::integration::MiraEnvironmentBinding>(
        std::make_shared<Environment>());
}
mirage::runtime::ServiceConfig config(const mirage::testing::TempDir &dir,
                                      const std::shared_ptr<Carrier> &carrier,
                                      const std::shared_ptr<Frontend> &frontend) {
    mirage::runtime::ServiceConfig result;
    result.socket_path = (dir.root() / "tray.sock").string();
    result.persist_recovery_state = result.persist_session_state = result.persist_settings = false;
    // Each carrier/provider scenario owns its durable catalog. A definition
    // published with SlowClipboard must not restore into a different backend.
    result.workflow_state_directory = dir.root() / "workflows";
    result.tray_carrier = carrier;
    result.frontend = frontend;
    return result;
}
ipc::ProductState state(ipc::IpcClient &client) {
    const auto reply = client.call(ipc::ProductControlRequest{}, 2s);
    MIRAGE_CHECK(reply.ok);
    const auto *snapshot = std::get_if<ipc::ProductState>(&reply.payload);
    MIRAGE_CHECK(snapshot);
    return snapshot ? *snapshot : ipc::ProductState{};
}
void lifecycle() {
    mirage::testing::TempDir dir;
    auto carrier = std::make_shared<Carrier>();
    auto frontend = std::make_shared<Frontend>();
    auto options = config(dir, carrier, frontend);
    mirage::runtime::RuntimeService service(options);
    MIRAGE_CHECK(service.start(binding()).ok);
    ipc::IpcClient client(options.socket_path);
    const auto hello = client.call(ipc::HelloRequest{}, 2s);
    const auto *identity = std::get_if<ipc::ServiceIdentity>(&hello.payload);
    MIRAGE_CHECK(hello.ok && identity && identity->tray.value_or(false));
    auto before = state(client);
    MIRAGE_CHECK(before.frontend_pid == 777 && before.window_epoch == 1 && !before.frontend_ready);
    MIRAGE_CHECK(!client.call(ipc::ProductControlRequest{"frontend_ready", 0, 888}, 2s).ok);
    MIRAGE_CHECK(client.call(ipc::ProductControlRequest{"frontend_ready", 0, 777}, 2s).ok);
    MIRAGE_CHECK(state(client).frontend_ready);
    MIRAGE_CHECK(client.call(ipc::ProductControlRequest{"open", 0}, 2s).ok);
    auto after = state(client);
    MIRAGE_CHECK(after.frontend_pid == before.frontend_pid && after.window_epoch == 2);
    MIRAGE_CHECK(!client.call(ipc::ProductControlRequest{"confirm_quit", 1}, 2s).ok);
    MIRAGE_CHECK(client.call(ipc::ProductControlRequest{"quit", 0}, 2s).ok);
    MIRAGE_CHECK(service.run().clean);
    MIRAGE_CHECK(frontend->opened == 1 && frontend->stopped == 1 && frontend->current == 0);
    MIRAGE_CHECK(!std::filesystem::exists(options.socket_path));
}
void pet_lifecycle() {
    for (const bool alias : {false, true}) {
        mirage::testing::TempDir dir;
        auto carrier = std::make_shared<Carrier>();
        auto frontend = std::make_shared<Frontend>();
        auto options = config(dir, carrier, frontend);
        options.pet = alias ? frontend : std::make_shared<Frontend>();
        if (!alias)
            options.tray_carrier.reset();
        mirage::runtime::RuntimeService service(options);
        MIRAGE_CHECK(!service.start(binding()).ok);
        MIRAGE_CHECK(!std::filesystem::exists(options.socket_path));
    }
    for (const bool refuse : {false, true}) {
        mirage::testing::TempDir dir;
        auto carrier = std::make_shared<Carrier>();
        auto frontend = std::make_shared<Frontend>();
        auto pet = std::make_shared<Frontend>();
        pet->spawned_pid = 888;
        pet->fail_open = refuse;
        auto options = config(dir, carrier, frontend);
        options.pet = pet;
        options.open_frontend = false;
        mirage::runtime::RuntimeService service(options);
        MIRAGE_CHECK(service.start(binding()).ok); // pet refusal does not stop Mira
        ipc::IpcClient client(options.socket_path);
        const auto product = state(client);
        MIRAGE_CHECK(product.pet_pid == (refuse ? 0 : 888));
        MIRAGE_CHECK(product.frontend_pid == 0);
        MIRAGE_CHECK(client.call(ipc::ShutdownRequest{}, 2s).ok);
        MIRAGE_CHECK(service.run().clean);
        MIRAGE_CHECK(pet->opened == (refuse ? 0 : 1) && pet->stopped == 1);
    }
}
void pet_controls() {
    mirage::testing::TempDir dir;
    auto carrier = std::make_shared<Carrier>();
    auto frontend = std::make_shared<Frontend>();
    auto pet = std::make_shared<Frontend>();
    kairo::comm::PhaseGate release{"pet-stop-fixture"};
    pet->spawned_pid = 888;
    pet->stop_gate = &release;
    auto options = config(dir, carrier, frontend);
    options.pet = pet;
    options.model.enabled = true;
    options.model.endpoint_origin = "https://fixture.example";
    options.model.model_selector = "held-agent";
    options.model.request_deadline = 30s;
    options.model_provider_override = std::make_shared<mirage::integration::ModelProviderOverride>(
        [](const mira::ModelProfile &profile) { return std::make_shared<HeldProvider>(profile); });
    mirage::runtime::RuntimeService service(options);
    MIRAGE_CHECK(service.start(binding()).ok);
    ipc::IpcClient client(options.socket_path);
    const auto opened = client.call(ipc::OpenSessionRequest{}, 2s);
    const auto *session = std::get_if<ipc::SessionOpened>(&opened.payload);
    MIRAGE_CHECK(opened.ok && session);
    if (session) {
        ipc::SessionChatRequest chat;
        chat.session_id = session->session_id;
        chat.text = "held during independent pet stop";
        chat.access = "default";
        MIRAGE_CHECK(client.call(chat, 2s).ok);
    }
    MIRAGE_CHECK(state(client).active_work >= 1);
    MIRAGE_CHECK(state(client).pet_state == "starting");
    MIRAGE_CHECK(!client.call(ipc::ProductControlRequest{"pet_ready", 0, 0, 777}, 2s).ok);
    MIRAGE_CHECK(client.call(ipc::ProductControlRequest{"pet_ready", 0, 0, 888}, 2s).ok);
    MIRAGE_CHECK(state(client).pet_state == "running");
    MIRAGE_CHECK(client.call(ipc::ProductControlRequest{"pet_start"}, 2s).ok);
    const auto begin = std::chrono::steady_clock::now();
    MIRAGE_CHECK(client.call(ipc::ProductControlRequest{"pet_stop"}, 2s).ok);
    MIRAGE_CHECK(client.call(ipc::ProductControlRequest{"pet_stop"}, 2s).ok);
    MIRAGE_CHECK(!client.call(ipc::ProductControlRequest{"pet_start"}, 2s).ok);
    MIRAGE_CHECK(!client.call(ipc::ProductControlRequest{"pet_ready", 0, 0, 888}, 2s).ok);
    MIRAGE_CHECK(state(client).pet_state == "stopping");
    MIRAGE_CHECK(client.call(ipc::PetStatusRequest{}, 2s).ok);
    MIRAGE_CHECK(state(client).active_work >= 1);
    MIRAGE_CHECK(std::chrono::steady_clock::now() - begin < 1s);
    (void)release.advance_to(1);
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (state(client).pet_state == "stopping" && std::chrono::steady_clock::now() < deadline)
        (void)::poll(nullptr, 0, 5);
    MIRAGE_CHECK(state(client).pet_state == "stopped" && state(client).pet_pid == 0);
    MIRAGE_CHECK(state(client).active_work >= 1);
    MIRAGE_CHECK(client.call(ipc::ProductControlRequest{"pet_start"}, 2s).ok);
    MIRAGE_CHECK(state(client).pet_state == "starting");
    MIRAGE_CHECK(client.call(ipc::ProductControlRequest{"pet_ready", 0, 0, 888}, 2s).ok);
    MIRAGE_CHECK(client.call(ipc::ShutdownRequest{}, 2s).ok);
    MIRAGE_CHECK(service.run().clean);
    MIRAGE_CHECK(pet->opened == 2 && pet->stopped == 2);
}
void pet_faults() {
    using Pet = mirage::runtime::detail::PetProcess;
    kairo::Executor executor;
    kairo::ExecutorConfig config;
    config.min_threads = config.max_threads = 2;
    MIRAGE_CHECK(executor.initialize(config));
    auto process = std::make_shared<Frontend>();
    Pet pet(executor, process);
    auto absent_exclusion = pet.exclude_presentation({});
    MIRAGE_CHECK(absent_exclusion.error.code.empty() && absent_exclusion.lease &&
                 process->exclusions == 0);
    std::string start_diagnostic;
    MIRAGE_CHECK(!pet.start("fixture", start_diagnostic));
    MIRAGE_CHECK(start_diagnostic.find("yielding") != std::string::npos);
    if (absent_exclusion.lease)
        MIRAGE_CHECK(absent_exclusion.lease->release().code.empty());
    desktop::CancelToken cancelled_exclusion;
    cancelled_exclusion.request_cancel();
    MIRAGE_CHECK(pet.exclude_presentation(cancelled_exclusion).error.code == "cancelled");
    std::string diagnostic;
    process->fail_open = true;
    MIRAGE_CHECK(!pet.start("fixture", diagnostic) && pet.state() == "failed");
    MIRAGE_CHECK(!pet.diagnostic().empty());
    process->fail_open = false;
    process->throw_open = true;
    MIRAGE_CHECK(!pet.start("fixture", diagnostic) && pet.state() == "failed");
    process->throw_open = false;
    const auto now = Pet::Clock::now();
    MIRAGE_CHECK(pet.start("fixture", diagnostic, now));
    MIRAGE_CHECK(pet.exclude_presentation({}).error.code == "pet_exclusion_unavailable" &&
                 process->exclusions == 0);
    // No ready: injected clock expires bootstrap without a ten-second test sleep.
    pet.poll(now + 10s);
    const auto wait_settle = [&] {
        const auto deadline = Pet::Clock::now() + 2s;
        while (pet.state() == "stopping" && Pet::Clock::now() < deadline) {
            pet.poll();
            (void)::poll(nullptr, 0, 5);
        }
    };
    wait_settle();
    MIRAGE_CHECK(pet.state() == "failed" && pet.pid() == 0 &&
                 pet.diagnostic().find("readiness") != std::string::npos);
    MIRAGE_CHECK(pet.start("fixture", diagnostic));
    MIRAGE_CHECK(pet.ready(777, diagnostic));
    MIRAGE_CHECK(pet.exclude_presentation({}).error.code == "fixture_exclusion" &&
                 process->exclusions == 1);
    process->current = 0; // no worker active: simulate the owned process crash
    pet.poll();
    MIRAGE_CHECK(pet.state() == "failed" &&
                 pet.diagnostic().find("unexpectedly") != std::string::npos);
    MIRAGE_CHECK(pet.start("fixture", diagnostic));
    process->fail_stop = true;
    (void)pet.stop(diagnostic);
    wait_settle();
    MIRAGE_CHECK(pet.state() == "failed" && !pet.diagnostic().empty());
    MIRAGE_CHECK(executor.get_failure_status().task_exception_count >= 1);
    process->fail_stop = false;
    MIRAGE_CHECK(pet.start("fixture", diagnostic));
    // Shutdown racing a retained stop: external owner consumes it first.
    MIRAGE_CHECK(pet.stop(diagnostic));
    pet.begin_shutdown();
    MIRAGE_CHECK(pet.exclude_presentation({}).error.code == "pet_exclusion_unavailable" &&
                 process->exclusions == 1);
    MIRAGE_CHECK(!pet.start("fixture", diagnostic));
    MIRAGE_CHECK(pet.finish_shutdown(diagnostic));
    executor.shutdown(true);
    // Closed Executor: queued stop rejection is an explicit failed result.
    auto rejected_process = std::make_shared<Frontend>();
    Pet rejected(executor, rejected_process);
    MIRAGE_CHECK(rejected.start("fixture", diagnostic));
    MIRAGE_CHECK(!rejected.stop(diagnostic));
    MIRAGE_CHECK(rejected.state() == "failed" && !rejected.diagnostic().empty());
    rejected.begin_shutdown();
    MIRAGE_CHECK(rejected.finish_shutdown(diagnostic));
}
void active_exit() {
    mirage::testing::TempDir dir;
    auto carrier = std::make_shared<Carrier>();
    auto frontend = std::make_shared<Frontend>();
    auto options = config(dir, carrier, frontend);
    options.model.enabled = true;
    options.model.endpoint_origin = "https://fixture.example";
    options.model.model_selector = "held-agent";
    options.model.request_deadline = 30s;
    options.model_provider_override = std::make_shared<mirage::integration::ModelProviderOverride>(
        [](const mira::ModelProfile &profile) { return std::make_shared<HeldProvider>(profile); });
    mirage::runtime::RuntimeService service(options);
    MIRAGE_CHECK(service.start(binding()).ok);
    ipc::IpcClient client(options.socket_path);
    const auto opened = client.call(ipc::OpenSessionRequest{}, 2s);
    const auto *session = std::get_if<ipc::SessionOpened>(&opened.payload);
    MIRAGE_CHECK(opened.ok && session);
    if (session) {
        ipc::SessionChatRequest chat;
        chat.session_id = session->session_id;
        chat.text = "held request";
        chat.access = "default";
        MIRAGE_CHECK(client.call(chat, 2s).ok);
        MIRAGE_CHECK(state(client).active_work >= 1);
        MIRAGE_CHECK(carrier->commands.try_send(desktop::TrayAction::Quit));
        const auto deadline = std::chrono::steady_clock::now() + 2s;
        ipc::ProductState pending;
        do {
            pending = state(client);
            (void)::poll(nullptr, 0, 5);
        } while (!pending.exit_pending && std::chrono::steady_clock::now() < deadline);
        MIRAGE_CHECK(pending.exit_pending && pending.active_work >= 1);
        MIRAGE_CHECK(
            !client.call(ipc::ProductControlRequest{"confirm_quit", pending.exit_epoch + 1}, 2s)
                 .ok);
        MIRAGE_CHECK(
            client.call(ipc::ProductControlRequest{"cancel_quit", pending.exit_epoch}, 2s).ok);
        MIRAGE_CHECK(!state(client).exit_pending && state(client).active_work >= 1);
        MIRAGE_CHECK(client.call(ipc::ProductControlRequest{"quit", 0}, 2s).ok);
        const auto again = state(client);
        MIRAGE_CHECK(again.exit_pending && again.exit_epoch > pending.exit_epoch);
        MIRAGE_CHECK(
            !client.call(ipc::ProductControlRequest{"confirm_quit", pending.exit_epoch}, 2s).ok);
        MIRAGE_CHECK(
            client.call(ipc::ProductControlRequest{"confirm_quit", again.exit_epoch}, 2s).ok);
    } else
        service.request_shutdown();
    const auto started = std::chrono::steady_clock::now();
    MIRAGE_CHECK(service.run().clean);
    MIRAGE_CHECK(std::chrono::steady_clock::now() - started < 5s);
    MIRAGE_CHECK(frontend->stopped == 1);
}
void workflow_exit() {
    mirage::testing::TempDir dir;
    auto carrier = std::make_shared<Carrier>();
    auto frontend = std::make_shared<Frontend>();
    auto options = config(dir, carrier, frontend);
    mirage::runtime::RuntimeService service(options);
    MIRAGE_CHECK(service.start(binding()).ok);
    ipc::IpcClient client(options.socket_path);
    const std::string definition = R"({"schema_version":{"major":1,"minor":0},
        "workflow_id":"11111111111111111111111111111111","name":"exit-only fixture","parameters":[],
        "steps":[{"step_id":"22222222222222222222222222222222","kind":"verify",
        "verification":{"signal":"run_parameter:x","op":"eq","value":"y"}}],
        "default_policy":"strict","allowed_policies":["strict","interactive","dry_run"]})";
    MIRAGE_CHECK(client.call(ipc::WorkflowPublishRequest{definition}, 2s).ok);
    ipc::WorkflowRunRequest request;
    request.workflow_id = "11111111111111111111111111111111";
    request.policy = "interactive";
    MIRAGE_CHECK(client.call(request, 2s).ok);
    bool waiting = false;
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (!waiting && std::chrono::steady_clock::now() < deadline) {
        const auto runs = client.call(ipc::WorkflowRunsRequest{}, 2s);
        if (const auto *list = std::get_if<ipc::WorkflowRunList>(&runs.payload))
            for (const auto &run : list->runs)
                waiting |= run.state == "waiting_user";
        (void)::poll(nullptr, 0, 5);
    }
    MIRAGE_CHECK(waiting);
    MIRAGE_CHECK(state(client).active_work >= 1);
    MIRAGE_CHECK(client.call(ipc::ProductControlRequest{"quit", 0}, 2s).ok);
    const auto pending = state(client);
    MIRAGE_CHECK(pending.exit_pending && pending.active_work >= 1);
    MIRAGE_CHECK(
        client.call(ipc::ProductControlRequest{"confirm_quit", pending.exit_epoch}, 2s).ok);
    MIRAGE_CHECK(service.run().clean);
}

void slow_workflow_maintenance() {
    mirage::testing::TempDir dir;
    auto carrier = std::make_shared<Carrier>();
    auto frontend = std::make_shared<Frontend>();
    auto options = config(dir, carrier, frontend);
    MIRAGE_CHECK(options.executor_threads == 4);
    auto environment = std::make_shared<SlowClipboard>();
    mirage::runtime::RuntimeService service(options);
    MIRAGE_CHECK(
        service.start(std::make_shared<mirage::integration::MiraEnvironmentBinding>(environment))
            .ok);
    ipc::IpcClient client(options.socket_path);
    const auto current = client.call(ipc::GetPolicyRequest{}, 5s);
    const auto *policy = std::get_if<ipc::PolicyView>(&current.payload);
    MIRAGE_CHECK(current.ok && policy);
    if (policy) {
        ipc::SetPolicyRequest allowed;
        allowed.rules = policy->rules;
        allowed.rules["clipboard.write"] = "allow";
        MIRAGE_CHECK(client.call(allowed, 5s).ok);
    }
    const std::string definition = R"({"schema_version":{"major":1,"minor":0},
        "workflow_id":"33333333333333333333333333333333","name":"slow provider maintenance",
        "parameters":[],"steps":[{"step_id":"44444444444444444444444444444444",
        "kind":"tool_call","max_attempts":1,
        "arguments":{"tool":"desktop.clipboard.write_text","text":"fixture"},
        "verification":{"signal":"step_result:44444444444444444444444444444444","op":"ne","value":"absent"}}],
        "default_policy":"strict","allowed_policies":["strict","dry_run"]})";
    const auto published = client.call(ipc::WorkflowPublishRequest{definition}, 5s);
    MIRAGE_CHECK(published.ok);
    if (!published.ok) {
        std::cerr << "slow fixture publish: " << published.error.message << '\n';
        service.request_shutdown();
        MIRAGE_CHECK(service.run().clean);
        return;
    }
    for (int attempt = 0; attempt < 3; ++attempt) {
        ipc::WorkflowRunRequest request;
        request.workflow_id = "33333333333333333333333333333333";
        request.policy = "strict";
        MIRAGE_CHECK(client.call(request, 5s).ok);
        bool completed = false;
        const auto deadline = std::chrono::steady_clock::now() + 8s;
        while (!completed && std::chrono::steady_clock::now() < deadline) {
            const auto runs = client.call(ipc::WorkflowRunsRequest{}, 5s);
            MIRAGE_CHECK(runs.ok);
            if (const auto *list = std::get_if<ipc::WorkflowRunList>(&runs.payload)) {
                int finished = 0;
                for (const auto &run : list->runs)
                    finished += run.state == "completed";
                completed = finished == attempt + 1;
            }
            (void)::poll(nullptr, 0, 25);
        }
        MIRAGE_CHECK(completed);
        MIRAGE_CHECK(environment->writes.load() == attempt + 1);
    }
    service.request_shutdown();
    MIRAGE_CHECK(service.run().clean);
}

// Scheduler CPU time (utime + stime, /proc/<pid>/stat fields 14/15) of the
// named ActionWorker thread(s), in milliseconds. Returns nullopt when the
// thread is absent. pthread_setname_np truncates "mirage-tray-actions" to 15
// characters, so the /proc/<tid>/comm match uses the truncated prefix.
std::optional<double> action_thread_cpu_ms() {
    std::error_code ec;
    std::optional<double> total;
    for (const auto &entry :
         std::filesystem::directory_iterator(std::filesystem::path("/proc/self/task"), ec)) {
        std::ifstream comm(entry.path() / "comm");
        std::string name;
        std::getline(comm, name);
        if (name.rfind("mirage-tray-act", 0) != 0)
            continue;
        std::ifstream stat(entry.path() / "stat");
        const std::string content{std::istreambuf_iterator<char>(stat),
                                  std::istreambuf_iterator<char>()};
        const auto close = content.rfind(')');
        if (close == std::string::npos)
            continue;
        std::istringstream fields(content.substr(close + 1));
        std::string skipped;
        for (int field = 3; field != 14; ++field) // state (3) .. cmajflt (13)
            (void)(fields >> skipped);
        long long utime = 0, stime = 0;
        if (!(fields >> utime >> stime))
            continue;
        total = total.value_or(0) + static_cast<double>(utime + stime) * 1000.0 /
                                        static_cast<double>(::sysconf(_SC_CLK_TCK));
    }
    return total;
}

// Idle ActionWorker must park: kairo's MpscChannel::receive_for is a
// yield-poll adapter, and polling it from the blocking worker burned a full
// core for the service lifetime in production. The tray now parks on the
// presenter sleep mutex; this case fails if the idle thread accumulates
// measurable CPU again, and checks a dispatched action is still consumed.
void action_worker_parks_while_idle() {
    mirage::testing::TempDir dir;
    auto carrier = std::make_shared<Carrier>();
    auto frontend = std::make_shared<Frontend>();
    auto options = config(dir, carrier, frontend);
    mirage::runtime::RuntimeService service(options);
    MIRAGE_CHECK(service.start(binding()).ok);
    ipc::IpcClient client(options.socket_path);
    // The worker registers during start(); wait for the named thread before
    // sampling so the window below cannot miss it.
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    while (!action_thread_cpu_ms() && std::chrono::steady_clock::now() < deadline)
        (void)::poll(nullptr, 0, 5);
    const auto busy = action_thread_cpu_ms();
    MIRAGE_CHECK(busy);
    std::this_thread::sleep_for(2s); // tray idle: no actions dispatched
    const auto parked = action_thread_cpu_ms();
    MIRAGE_CHECK(parked);
    const auto idle_cpu_ms = busy && parked ? *parked - *busy : -1.0;
    std::fprintf(stderr, "[tray_runtime_test] idle ActionWorker cpu: %.1f ms over 2000 ms wall\n",
                 idle_cpu_ms);
    // Parked is near zero; the pre-fix yield-poll spin burned roughly the wall
    // clock (>=1000 ms over this window). 200 ms tolerates scheduler noise.
    MIRAGE_CHECK(idle_cpu_ms >= 0 && idle_cpu_ms <= 200);
    // Responsiveness: a tray click still reaches the parked worker and acts.
    const auto before = state(client);
    MIRAGE_CHECK(carrier->commands.try_send(desktop::TrayAction::OpenShell));
    const auto consumed = std::chrono::steady_clock::now() + 2s;
    while (state(client).window_epoch == before.window_epoch &&
           std::chrono::steady_clock::now() < consumed)
        (void)::poll(nullptr, 0, 5);
    MIRAGE_CHECK(state(client).window_epoch > before.window_epoch);
    MIRAGE_CHECK(client.call(ipc::ShutdownRequest{}, 2s).ok);
    MIRAGE_CHECK(service.run().clean);
}

void failures() {
    for (int mode = 0; mode != 5; ++mode) {
        mirage::testing::TempDir dir;
        auto carrier = std::make_shared<Carrier>();
        auto frontend = std::make_shared<Frontend>();
        carrier->refuse = mode == 0;
        frontend->fail_open = mode == 1;
        frontend->throw_open = mode == 2;
        frontend->fail_stop = mode == 4;
        auto options = config(dir, carrier, frontend);
        mirage::runtime::RuntimeService service(options);
        const auto started = service.start(binding());
        if (mode < 3) {
            MIRAGE_CHECK(!started.ok);
            MIRAGE_CHECK(!std::filesystem::exists(options.socket_path));
            MIRAGE_CHECK(frontend->opened == 0);
        } else {
            MIRAGE_CHECK(started.ok);
            if (mode == 3)
                carrier->break_now.store(true);
            else
                service.request_shutdown();
            const auto report = service.run();
            MIRAGE_CHECK(!report.clean && !report.diagnostic.empty());
            MIRAGE_CHECK(frontend->stopped == 1);
        }
    }
}
void wire() {
    for (const auto *action :
         {"status", "open", "quit", "confirm_quit", "cancel_quit", "pet_start", "pet_stop"}) {
        const auto decoded =
            ipc::decode_request(ipc::encode_request(1, ipc::ProductControlRequest{action, 0}));
        const auto *request = std::get_if<ipc::ProductControlRequest>(&decoded.body);
        MIRAGE_CHECK(decoded.ok && request && request->action == action &&
                     request->exit_epoch == 0);
    }
    MIRAGE_CHECK(!ipc::decode_request(
                      R"({"v":1,"id":1,"op":"product.control","action":"destroy","exit_epoch":0})")
                      .ok);
    MIRAGE_CHECK(!ipc::decode_request(
                      R"({"v":1,"id":1,"op":"product.control","action":"quit","exit_epoch":-1})")
                      .ok);
    ipc::Response response;
    response.ok = true;
    response.payload = ipc::ProductState{777, 2, 3, 1, true, true, {}};
    const auto decoded = ipc::decode_response(ipc::encode_response(response));
    const auto *product = std::get_if<ipc::ProductState>(&decoded.response.payload);
    MIRAGE_CHECK(decoded.ok && product && product->exit_pending && product->frontend_ready &&
                 product->exit_epoch == 3);
}
} // namespace
int main() {
    wire();
    lifecycle();
    pet_lifecycle();
    pet_controls();
    pet_faults();
    {
        mirage::testing::TempDir dir;
        auto carrier = std::make_shared<Carrier>();
        auto frontend = std::make_shared<Frontend>();
        auto options = config(dir, carrier, frontend);
        options.pet_expected = true;
        options.open_frontend = false;
        mirage::runtime::RuntimeService service(options);
        MIRAGE_CHECK(service.start(binding()).ok);
        ipc::IpcClient client(options.socket_path);
        const auto product = state(client);
        MIRAGE_CHECK(product.pet_pid == 0 && product.pet_state == "failed");
        MIRAGE_CHECK(product.pet_diagnostic &&
                     product.pet_diagnostic->find("mirage-native-product") != std::string::npos);
        const auto start = client.call(ipc::ProductControlRequest{"pet_start"}, 2s);
        MIRAGE_CHECK(!start.ok && start.error.message == product.pet_diagnostic);
        MIRAGE_CHECK(client.call(ipc::PetStatusRequest{}, 2s).ok); // projection still works
        MIRAGE_CHECK(client.call(ipc::ShutdownRequest{}, 2s).ok);
        MIRAGE_CHECK(service.run().clean);
    }
    active_exit();
    workflow_exit();
    slow_workflow_maintenance();
    action_worker_parks_while_idle();
    failures();
    return mirage::testing::finish("tray_runtime_test");
}
