#include "../support/fake_desktop_environment.hpp"
#include "../support/ipc_io.hpp"
#include "task_driver.hpp"
#include <atomic>
#include <kairo/comm/phase_gate.hpp>
#include <mirage/integration/mira_environment_binding.hpp>

using namespace std::chrono_literals;
namespace runtime = mirage::runtime;
namespace detail = runtime::detail;

int main() {
    mirage::testing::TempDir dir;
    auto core = std::make_shared<detail::ServiceCore>();
    kairo::ExecutorConfig config;
    config.min_threads = config.max_threads = 3;
    if (!core->executor.initialize(config).ok)
        return 1;
    const auto binding = std::make_shared<mirage::integration::MiraEnvironmentBinding>(
        std::make_shared<mirage::testing::FakeDesktopEnvironment>());
    MIRAGE_CHECK(core->host.start(binding).ok);
    core->session_state_store =
        std::make_unique<runtime::persistence::SessionStateStore>(dir.root());

    // An unmet dependency deterministically prevents entry into the tool driver.
    kairo::comm::PhaseGate gate{"hold-tool-drivers"};
    auto blocker = core->executor.submit_cancellable([&](kairo::StopToken stop) {
        while (!stop.stop_requested() && !gate.is_closed())
            (void)gate.wait_for(1, 10ms);
    });
    std::atomic_int entries{0};
    const auto admit = [&](const std::string &session) {
        const auto submission = core->host.submit_task("read file");
        MIRAGE_CHECK(submission.ok);
        const auto &turn = submission.task.id;
        auto &log = core->dialogs.sessions[session];
        auto &record = log.turns.emplace_back();
        record.turn_id = log.in_flight_turn_id = turn;
        record.user_text = "read file";
        record.sequence = log.next_sequence++;
        record.recorded_at_ms = 123;
        record.submission = {mirage::conversation::generate_id(), "read_only", {}, {}};
        core->sessions.created_at_ms[session] = 123;
        core->drivers.emplace("dialog-" + turn,
                              core->executor.submit_cancellable_after(
                                  blocker.handle, [&](kairo::StopToken) { ++entries; }));
        return turn;
    };
    const std::string cancelled(32, 'a'), closed(32, 'b'), pending(32, 'c'), rolled_back(32, 'd');
    const auto first = admit(cancelled);
    const auto second = admit(closed);
    const auto third = admit(pending);
    const auto fourth = admit(rolled_back);
    core->dialogs.sessions.erase(rolled_back);
    MIRAGE_CHECK(core->host.complete_task({fourth}, false, "admission failed").ok);
    core->dialogs.sessions.erase(closed);
    core->sessions.created_at_ms.erase(closed);
    core->dialogs.sessions.at(cancelled).turns.back().cancel_requested = true;
    MIRAGE_CHECK(detail::persist_session_state(core).ok);
    core->executor
        .submit_on(core->serial,
                   [&] {
                       MIRAGE_CHECK(detail::cancel_dialog_driver(core, cancelled, first).ok);
                       MIRAGE_CHECK(detail::cancel_dialog_driver(core, closed, second).ok);
                   })
        .get();
    MIRAGE_CHECK(core->dialogs.sessions.at(cancelled).turns.back().was_cancelled);
    MIRAGE_CHECK(!core->dialogs.sessions.contains(closed));
    MIRAGE_CHECK(core->dialogs.sessions.at(pending).in_flight_turn_id == third);
    MIRAGE_CHECK(detail::stop_drivers(core, core->drivers));
    for (const auto &turn : {first, second, third}) {
        const auto view = core->host.task_view({turn});
        MIRAGE_CHECK(view.ok && view.view.progress == runtime::TaskProgress::Cancelled);
    }
    MIRAGE_CHECK(core->host.task_view({fourth}).view.progress == runtime::TaskProgress::Failed);
    const auto saved = core->session_state_store->load();
    MIRAGE_CHECK(saved.ok && saved.state.sessions.size() == 2);
    for (const auto &history : saved.state.sessions) {
        MIRAGE_CHECK(history.chat_turns.size() == 1);
        if (history.chat_turns.empty())
            continue;
        const auto &turn = history.chat_turns.front();
        const auto &log = core->dialogs.sessions.at(history.id);
        MIRAGE_CHECK(log.in_flight_turn_id.empty());
        MIRAGE_CHECK(turn.turn_id == (history.id == cancelled ? first : third));
        MIRAGE_CHECK(turn.submission == log.turns.front().submission);
        MIRAGE_CHECK(turn.status == "failed" && turn.error == "dialog turn was cancelled");
    }
    gate.close();
    blocker.future.get();
    for (auto &[key, driver] : core->drivers) {
        try {
            driver.future.get();
            MIRAGE_CHECK(false);
        } catch (const kairo::TaskCancelled &) {
        }
    }
    MIRAGE_CHECK(entries.load() == 0);
    core->executor.shutdown(true);
    MIRAGE_CHECK(core->host.shutdown().ok);
    core->serial.shutdown();
    return mirage::testing::finish("queued_dialog_test");
}
