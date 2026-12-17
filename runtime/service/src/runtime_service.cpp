#include <mirage/integration/workflow_document.hpp>
#include <mirage/runtime/runtime_service.hpp>

#include <mirage/runtime/basic_output_store.hpp>

#include <mirage/desktop/observation_assembler.hpp>
#include <mirage/integration/continuous_desktop_session.hpp>
#include <mirage/integration/mcp_deployment.hpp>
#include <mirage/integration/mira_environment_binding.hpp>
#include <mirage/integration/model_catalog.hpp>
#include <mirage/integration/session_journal.hpp>
#include <mirage/runtime/ipc/endpoint.hpp>
#include <mirage/runtime/ipc/framing.hpp>
#include <mirage/runtime/ipc/protocol.hpp>
#include <mirage/runtime/ipc/stream.hpp>
#include <mirage/runtime/persistence/paths.hpp>
#include <mirage/runtime/persistence/recovery.hpp>
#include <mirage/runtime/persistence/session_state.hpp>
#include <mirage/runtime/persistence/settings.hpp>
#include <mirage/runtime/persistence/store.hpp>
#include <mirage/runtime/persistence/workflow_catalog.hpp>

// DEC-027 dialog task glue: the pinned operation-context and id types the
// model layer's completion call consumes (runtime/service already links the
// pinned core transitively through the integration adapter).
#include <mira/environment.hpp>
#include <mira/managed_conversation.hpp>
#include <mira/model_contracts.hpp>
#include <stop_token>

#include "desktop_observer.hpp"
#include "overlay_presenter.hpp"
#include "pet_process.hpp"
#include "pet_projection_refresh.hpp"
#include "service_core.hpp"
#include "service_loop.hpp"
#include "task_driver.hpp"
#include "tray_presenter.hpp"
#include "workflow_recovery_control.hpp"

#include <kairo/blocking_io.hpp>
#include <kairo/comm.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace mirage::runtime {
namespace {

constexpr const char *missing_pet_message =
    "Desktop pet executable was not found at product startup; build mirage-native-product "
    "and restart the tray.";

namespace persistence = mirage::runtime::persistence;
using detail::progress_name;
using detail::WorkflowCatalogEntry;
using detail::WorkflowRunRecord;

constexpr const char *kServiceName = "mirage-runtime";
constexpr std::size_t kMaxGoalBytes = 8 * 1024;
constexpr std::size_t kMaxArgumentBytes = 4 * 1024;
/// Default entry budget for one session.history response (DEC-021); the
/// service clamps the requested limit to ServiceConfig::max_history_entries.
constexpr std::size_t kDefaultHistoryLimit = 50;
/// Byte budget for one workflow.save / workflow.publish definition (DEC-023);
/// the same ceiling the pinned WorkflowLimits enforces on decode.
constexpr std::size_t kMaxWorkflowDefinitionBytes = 256 * 1024;
/// Byte budget for one session.chat user text (DEC-027); larger inputs are
/// refused instead of silently cropped.
/// Read-roots bound carried by the policy face (mirrors the persistence
/// module's settings bounds).
constexpr std::size_t kMaxPolicyReadRoots = 64;
/// Overlay event subscription capacity (M5-09, DEC-029): the presentation
/// is a best-effort view — drops converge through later snapshots instead
/// of surfacing as errors (the drop-oldest discipline, DEC-012).
constexpr std::size_t kOverlayEventQueueCapacity = 64;

using detail::consume_best_effort;
using detail::terminal_progress;

/// Projects the live permission policy into the wire/persistence rule map
/// (DEC-010): every capability slot of the frozen vocabulary, keyed by its
/// stable name.
void project_permission_rules(const permission::PermissionPolicy &policy,
                              std::map<std::string, std::string> &rules) {
    for (std::size_t index = 0;
         index < static_cast<std::size_t>(permission::Capability::NotificationPost) + 1; ++index) {
        const auto capability = static_cast<permission::Capability>(index);
        rules.insert_or_assign(permission::capability_name(capability),
                               permission::rule_name(policy.rule_for(capability)));
    }
}

/// Consumes finished background drivers with the given id prefix so their
/// bounded slots free up. Caller holds `core.drivers_mutex`; settlement
/// exceptions are recorded, never fatal (the task state lives in the pinned
/// runtime and the registry).
void reap_finished_drivers_locked(detail::ServiceCore &core, std::string_view prefix,
                                  const char *failure_log = nullptr) {
    for (auto it = core.drivers.begin(); it != core.drivers.end();) {
        if (it->first.starts_with(prefix) && it->second.future.valid() &&
            it->second.future.wait_for(std::chrono::milliseconds{0}) == std::future_status::ready) {
            try {
                it->second.future.get();
            } catch (const kairo::TaskCancelled &) {
                // Explicit queue cancellation was settled by the serial request.
            } catch (const std::exception &) {
                if (failure_log != nullptr) {
                    std::cerr << failure_log << '\n';
                }
            } catch (...) {
            }
            it = core.drivers.erase(it);
        } else {
            ++it;
        }
    }
}

std::int64_t wall_now_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

/// Snapshot only the authorized session's settled history. Mira segments,
/// retrieves and admits these data on the existing dialog task.
std::vector<integration::DialogHistoryTurn>
snapshot_dialog_history(const std::shared_ptr<detail::ServiceCore> &core,
                        const std::string &session_id) {
    std::lock_guard lock(core->dialogs.mutex);
    const auto found = core->dialogs.sessions.find(session_id);
    if (found == core->dialogs.sessions.end())
        return {};
    const auto &turns = found->second.turns;
    std::vector<integration::DialogHistoryTurn> history;
    history.reserve(turns.size());
    for (const auto &turn : turns) {
        if (turn.status != "pending")
            history.push_back({turn.sequence, turn.user_text,
                               turn.status == "ok" ? std::optional{turn.reply_text} : std::nullopt,
                               turn.recorded_at_ms, turn.settlement_event_id, turn.turn_id,
                               turn.speaker_source});
    }
    return history;
}

// History snapshots and live updates must agree about reply and error presence.
void project_dialog_turn(const detail::DialogTurnRecord &record, auto &entry) {
    entry.turn_id = record.turn_id;
    entry.status = record.status;
    entry.user_text = record.user_text;
    entry.reply_text = record.reply_text;
    entry.has_reply = record.status == "ok";
    entry.error = record.error;
    entry.has_error = record.status == "failed";
    entry.error_kind = record.error_kind;
    entry.has_error_kind = record.status == "failed" && !record.error_kind.empty();
    entry.sequence = record.sequence;
    entry.context_usage = record.context_usage;
    entry.parts = record.parts;
    entry.timings = record.timings;
    entry.process_sequence = record.process_sequence;
}

constexpr auto unconfirmed_dialog =
    "Dialog result could not be confirmed. Please verify external actions before retrying.";

/// Settles one dialog turn (DEC-027): records the outcome, clears the
/// in-flight latch and publishes the notification. Worker-thread entry (the
/// dialog task); the Topic publish is thread-safe and per-connection queues
/// stay bounded — session.chat.history is the resync face. A session that
/// closed (or a registry that vanished) swallows the turn.
void settle_dialog_turn(const std::shared_ptr<detail::ServiceCore> &core,
                        const std::string &session_id, const std::string &turn_id,
                        const mirage::integration::DialogCompletion &completion) {
    detail::DialogTurnRecord terminal;
    terminal.turn_id = turn_id;
    if (completion.ok) {
        terminal.status = "ok";
        terminal.reply_text = completion.reply_text;
        if (completion.input_tokens)
            terminal.context_usage =
                ipc::ContextUsage{*completion.input_tokens, completion.context_window_tokens,
                                  completion.usage_model, completion.input_tokens_estimated};
    } else {
        terminal.status = "failed";
        terminal.error =
            completion.cancelled ? std::string{"dialog turn was cancelled"} : completion.error;
        // MIRA-20261022-001 / DEC-112: the structured category rides the
        // settlement so consumers never parse summary text.
        if (completion.output_limit_truncated) {
            terminal.error_kind = "output_limit";
        }
    }
    // Serialize with admission and deletion. Readers keep seeing pending while
    // the candidate is saved, without holding the dialog registry across I/O.
    std::unique_lock state_lock(core->session_state_mutex);
    {
        std::lock_guard lock(core->dialogs.mutex);
        const auto found = core->dialogs.sessions.find(session_id);
        if (found == core->dialogs.sessions.end() || found->second.turns.empty())
            return;
        auto *active = found->second.active_turn();
        if (!active)
            return;
        auto &record = *active;
        if (record.turn_id != turn_id || record.status != "pending")
            return;
        terminal.timings = completion.timings.empty() ? record.timings : completion.timings;
        terminal.parts = completion.parts;
        conversation::bound_parts(terminal.parts);
        const bool invalid_parts = !conversation::valid_parts(terminal.parts);
        if (invalid_parts)
            std::cerr << "mirage-service: invalid terminal process projection; retaining "
                         "last valid snapshot\n";
        if (terminal.parts.empty() || invalid_parts)
            terminal.parts = record.parts;
        for (auto &part : terminal.parts)
            if (part.status == "pending" || part.status == "running")
                part.status = completion.cancelled ? "cancelled" : "failed";
        if (!completion.cancelled && !completion.reply_text.empty())
            conversation::retain_terminal_reply(terminal.parts, completion.reply_text);
        terminal.process_sequence = record.process_sequence;
        if (!terminal.parts.empty() || terminal.process_sequence)
            ++terminal.process_sequence;
        terminal.user_text = record.user_text;
        terminal.sequence = record.sequence;
        terminal.submission = record.submission;
        terminal.cancel_requested = record.cancel_requested;
        record.saving_terminal = true;
    }
    terminal.recorded_at_ms = wall_now_ms();
    terminal.settlement_event_id = completion.settlement_event_id;
    terminal.speaker_source = completion.speaker_source;
    terminal.event_trace = completion.event_trace;
    const auto saved = persist_session_state(core, {}, false, true, session_id, &terminal);
    if (!saved.ok) {
        // The tool may have acted. Keep its receipt, with no unconfirmed reply
        // or previews in the failed history. A retry only resolves the receipt.
        terminal.status = "failed";
        terminal.error = unconfirmed_dialog;
        terminal.error_kind.clear();
        terminal.reply_text.clear();
        terminal.parts.clear();
        terminal.context_usage.reset();
    }
    if (saved.ok && terminal.status == "ok" && !terminal.cancel_requested &&
        completion.pending_follow_up && core->follow_ups) {
        const mira::SettledConversationTurn delivered{
            terminal.sequence, terminal.user_text, terminal.reply_text,
            mira::WallTimePoint{std::chrono::milliseconds{terminal.recorded_at_ms}},
            mira::EventId::parse(terminal.settlement_event_id).value_or(mira::EventId{})};
        auto confirmed = core->follow_ups->confirm_follow_up(
            *completion.pending_follow_up, delivered,
            mira::TaskId::parse(turn_id).value_or(mira::TaskId{}));
        if (!confirmed)
            std::cerr << "mirage-service: follow-up settlement requires reconciliation for turn "
                      << turn_id << '\n';
    }
    ipc::ChatTurnUpdatedEvent event;
    project_dialog_turn(terminal, event);
    event.session_id = session_id;
    event.replaces_turn_id = terminal.submission.replaces_turn_id;
    {
        std::lock_guard lock(core->dialogs.mutex);
        auto found = core->dialogs.sessions.find(session_id);
        if (found == core->dialogs.sessions.end() || found->second.turns.empty())
            return;
        auto &log = found->second;
        auto *active = log.active_turn();
        if (!active)
            return;
        auto &record = *active;
        if (record.turn_id != turn_id || record.status != "pending")
            return;
        if (terminal.status == "ok") {
            log.context_usage = terminal.context_usage;
            log.context_usage_sequence = terminal.sequence;
        }
        terminal.was_cancelled = terminal.cancel_requested;
        terminal.pet_completion_order = core->pet_completion_order.fetch_add(1) + 1;
        record = std::move(terminal);
        log.in_flight_turn_id.clear();
    }
    core->events.publish_chat_turn(std::move(event));
    // DEC-085: classified tool failures surface as dedicated error events so
    // the UI can show actionable tool error cards next to the turn failure.
    for (auto &failure : completion.tool_failures) {
        ipc::ToolErrorEvent tool_error;
        tool_error.session_id = session_id;
        tool_error.tool_name = failure.tool;
        tool_error.error_code = failure.code;
        tool_error.message = failure.message;
        tool_error.failure_count = failure.count;
        core->events.publish_tool_error(std::move(tool_error));
    }
}

using AgentTaskLearner =
    std::function<void(const integration::AgentTaskExperience &,
                       const std::optional<integration::AgentApplicationExperience> &)>;

/// Body of one dialog turn task (DEC-027): the bounded model completion and
/// its settlement; driver wrapper reports unexpected exceptions to Executor.
void run_dialog_turn(const std::shared_ptr<detail::ServiceCore> &core, std::string session_id,
                     std::string turn_id,
                     const std::vector<integration::DialogHistoryTurn> &history,
                     const std::string &text, kairo::StopToken stop,
                     integration::DesktopAccess access, const std::string &reasoning,
                     const std::string &host_session_id, const std::function<void()> &refresh_pet,
                     const std::shared_ptr<detail::PetTextFeed> &pet_feed,
                     const AgentTaskLearner &learn) {
    mira::OperationContext context;
    context.session = mira::SessionId::parse(host_session_id).value_or(mira::SessionId{});
    context.task = mira::TaskId::parse(turn_id).value_or(mira::TaskId{});
    context.operation = mira::OperationId::generate();
    context.started_at = mira::Timestamp::now();
    context.deadline = std::chrono::steady_clock::now() + core->model.harness_deadline;
    context.cancellation_requested = [stop, deadline = *context.deadline]() {
        return stop.stop_requested() || std::chrono::steady_clock::now() >= deadline;
    };
    mirage::desktop::CancelToken desktop_cancel;
    std::stop_callback desktop_stop(
        stop, [desktop_cancel]() mutable { desktop_cancel.request_cancel(); });
    // Transport callback only performs bounded validation and Topic delivery.
    // Per-infer callbacks are sequential; the shared atomic also covers retries safely.
    auto preview_sequence = std::make_shared<std::atomic<std::uint64_t>>(0);
    integration::DialogPreviewSink preview =
        [core, session_id, turn_id, stop, preview_sequence, pet_feed,
         refresh_pet](const std::string &request, const std::string &preview_text, bool truncated) {
            if (stop.stop_requested() || request.empty() || request.size() > 128 ||
                preview_text.size() > 16 * 1024)
                return;
            pet_feed->publish(true, request, preview_text, truncated);
            refresh_pet();
            core->events.publish_chat_preview({session_id, turn_id, request, preview_text,
                                               preview_sequence->fetch_add(1) + 1, truncated});
        };
    integration::DialogThinkingPreviewSink thinking_preview =
        [pet_feed, stop, refresh_pet](const std::string &request, const std::string &thinking_text,
                                      bool truncated) {
            if (stop.stop_requested())
                return;
            pet_feed->publish(false, request, thinking_text, truncated);
            refresh_pet();
        };
    integration::DialogProcessSink process =
        [core, session_id, turn_id, stop, refresh_pet](const auto &raw_parts, const auto &timings) {
            if (stop.stop_requested())
                return;
            auto parts = raw_parts;
            conversation::bound_parts(parts);
            if (!conversation::valid_parts(parts)) {
                std::cerr << "mirage-service: invalid live process projection rejected\n";
                return;
            }
            ipc::ChatTurnUpdatedEvent event;
            bool phase_changed = false;
            {
                std::lock_guard lock(core->dialogs.mutex);
                const auto found = core->dialogs.sessions.find(session_id);
                if (found == core->dialogs.sessions.end())
                    return;
                auto &log = found->second;
                const auto record =
                    std::find_if(log.turns.begin(), log.turns.end(),
                                 [&](const auto &turn) { return turn.turn_id == turn_id; });
                if (record == log.turns.end() || record->status != "pending")
                    return;
                record->parts = parts;
                record->timings = timings;
                const auto previous_phase = record->pet_tool_phase;
                record->pet_tool_phase.clear();
                for (const auto &part : parts) {
                    if (part.kind == "tool" && part.status == "running") {
                        record->pet_tool_phase = pet::running_tool_phase(part.name);
                        break;
                    }
                }
                phase_changed = previous_phase != record->pet_tool_phase;
                event.session_id = session_id;
                ++record->process_sequence;
                project_dialog_turn(*record, event);
                event.replaces_turn_id = record->submission.replaces_turn_id;
            }
            core->events.publish_chat_turn(std::move(event));
            if (phase_changed)
                refresh_pet();
        };
    integration::DialogModelActivitySink activity = [core, session_id, turn_id, stop,
                                                     refresh_pet](bool active) {
        bool phase_changed = false;
        {
            std::lock_guard lock(core->dialogs.mutex);
            const auto found = core->dialogs.sessions.find(session_id);
            if (found == core->dialogs.sessions.end())
                return;
            auto &log = found->second;
            const auto record =
                std::find_if(log.turns.begin(), log.turns.end(),
                             [&](const auto &turn) { return turn.turn_id == turn_id; });
            if (record == log.turns.end() || record->status != "pending")
                return;
            const bool next = active && !record->cancel_requested && !stop.stop_requested();
            phase_changed = record->model_in_flight != next;
            record->model_in_flight = next;
        }
        if (phase_changed)
            refresh_pet();
    };
    std::shared_ptr<const mira::PendingFollowUp> pending;
    std::optional<mira::ManagedFollowUpBinding> follow_up;
    if (session_id == core->primary_history && core->follow_ups)
        follow_up.emplace(*core->follow_ups, core->follow_up_route, pending);
    mirage::integration::DialogCompletion completion =
        core->model_layer ? core->model_layer->complete_turn(
                                access, text, context, reasoning, preview, process, desktop_cancel,
                                activity, thinking_preview, session_id, history,
                                core->session_state_store ? core->workflow_learning.get() : nullptr,
                                follow_up ? &*follow_up : nullptr)
                          : mirage::integration::DialogCompletion{};
    completion.pending_follow_up = std::move(pending);
    {
        const auto settled =
            core->executor
                .submit_on(
                    core->serial,
                    [&] {
                        const auto result =
                            completion.cancelled
                                ? core->host.cancel_task(TaskIdentity{turn_id})
                                : core->host.complete_task(TaskIdentity{turn_id}, completion.ok,
                                                           completion.error);
                        if (result.ok && access != integration::DesktopAccess::Denied &&
                            core->workflow_learning && core->session_state_store &&
                            !completion.settlement_event_id.empty()) {
                            try {
                                learn({.session_id = session_id,
                                       .turn_id = turn_id,
                                       .task_id = turn_id,
                                       .event_id = completion.settlement_event_id,
                                       .outcome = completion.cancelled ? "cancelled"
                                                  : completion.ok      ? "completed"
                                                                       : "failed",
                                       .goal_digest = mira::digest_string(text).to_string(),
                                       .model_steps = completion.model_steps,
                                       .tool_calls = completion.tool_calls,
                                       .candidate_id = {}},
                                      completion.application_experience);
                            } catch (...) {
                                std::cerr << "mirage-service: Agent experience processing failed\n";
                            }
                        }
                        return result;
                    })
                .get();
        if (!settled.ok) {
            completion.ok = false;
            completion.failed = true;
            completion.error = "Agent control-plane settlement failed: " + settled.error.message;
        }
    }
    settle_dialog_turn(core, session_id, turn_id, completion);
    refresh_pet();
}

} // namespace

namespace detail {

static HostOutcome settle_unstarted_dialog(const std::shared_ptr<ServiceCore> &core,
                                           const std::string &session, const std::string &turn) {
    const auto result = core->host.cancel_task(TaskIdentity{turn});
    integration::DialogCompletion cancelled;
    cancelled.cancelled = true;
    // An explicitly closed log stays absent. No model or tool ran.
    settle_dialog_turn(core, session, turn, cancelled);
    return result;
}

HostOutcome cancel_dialog_driver(const std::shared_ptr<ServiceCore> &core,
                                 const std::string &session, const std::string &turn) {
    {
        std::lock_guard lock(core->drivers_mutex);
        const auto driver = core->drivers.find("dialog-" + turn);
        if (driver == core->drivers.end() ||
            core->executor.request_task_cancel(driver->second.handle).result !=
                kairo::TaskCancellationResult::RequestedBeforeStart)
            return {true, {}}; // Running or already settled by the driver.
    }
    return settle_unstarted_dialog(core, session, turn);
}

bool stop_drivers(const std::shared_ptr<ServiceCore> &core,
                  const decltype(ServiceCore::drivers) &drivers) {
    constexpr std::string_view prefix = "dialog-";
    std::set<std::string> queued;
    for (const auto &[key, driver] : drivers) {
        const auto stop = core->executor.request_task_cancel(driver.handle);
        if (stop.result == kairo::TaskCancellationResult::RequestedBeforeStart &&
            key.starts_with(prefix))
            queued.insert(key.substr(prefix.size()));
    }
    if (queued.empty())
        return true;
    try {
        return core->executor
            .submit_on(core->serial,
                       [core, queued = std::move(queued)] {
                           // A failed admission can leave a staged driver awaiting collection.
                           // Only active receipts still own a root task to settle.
                           std::vector<std::pair<std::string, std::string>> active;
                           {
                               std::lock_guard lock(core->dialogs.mutex);
                               for (const auto &[session, log] : core->dialogs.sessions)
                                   if (queued.contains(log.in_flight_turn_id))
                                       active.emplace_back(session, log.in_flight_turn_id);
                           }
                           bool clean = true;
                           for (const auto &[session, turn] : active)
                               if (!settle_unstarted_dialog(core, session, turn).ok)
                                   clean = false;
                           return clean;
                       })
            .get();
    } catch (...) {
        return false;
    }
}

/// Worker-thread-safe session state persist (M5-08, DEC-021 backlog ①):
/// snapshots the session registry, dialog threads and the raw journal appends
/// into individual session documents (DEC-101). File IO on the calling thread
/// matches the recovery persist precedent; failures are recorded on stderr once per
/// change of reason and never propagate.
persistence::SaveResult persist_session_state(const std::shared_ptr<ServiceCore> &core,
                                              const std::string &omit_session, bool keep_identity,
                                              bool caller_holds_state_lock,
                                              const std::string &only_session,
                                              const DialogTurnRecord *terminal,
                                              const DialogTurnRecord *append) {
    if (core->session_state_store == nullptr) {
        return {true, {}};
    }
    // Serializes concurrent persist entry (serial context, task drivers,
    // dialog settle): the stores' temp file names carry only the pid, so
    // unsynchronized saves would collide on O_EXCL and skip a snapshot.
    std::unique_lock state_lock(core->session_state_mutex, std::defer_lock);
    if (!caller_holds_state_lock)
        state_lock.lock();
    static std::mutex report_mutex;
    static std::string last_error;
    persistence::SessionState state;
    {
        // Canonical nesting order for these three mutexes (handle_session_close
        // nests dialogs.mutex -> journal_raw_mutex, the same relative order):
        // sessions.mutex -> dialogs.mutex -> journal_raw_mutex. Any other
        // order is a lock-order inversion (TSan reported exactly that cycle
        // against the previous journal_raw-first nesting here).
        std::lock_guard sessions_lock(core->sessions.mutex);
        std::lock_guard dialogs_lock(core->dialogs.mutex);
        std::lock_guard raw_lock(core->journal_raw_mutex);
        for (const auto &[session_id, created] : core->sessions.created_at_ms) {
            if ((!only_session.empty() && session_id != only_session) ||
                (session_id == omit_session && !keep_identity))
                continue;
            persistence::PersistedSession session;
            session.id = session_id;
            session.default_history = session_id == core->primary_history;
            session.created_at_ms = created;
            const auto raw = core->journal_raw.find(session_id);
            if (raw != core->journal_raw.end()) {
                session.journal = raw->second;
            }
            const auto dialogs = core->dialogs.sessions.find(session_id);
            if (dialogs != core->dialogs.sessions.end() && session_id != omit_session) {
                const auto &log = dialogs->second;
                if (terminal && (only_session != session_id || !log.active_turn() ||
                                 log.in_flight_turn_id != terminal->turn_id))
                    return {false, "missing dialog to settle"};
                const bool update_usage = terminal && terminal->status == "ok";
                const auto &usage = update_usage ? terminal->context_usage : log.context_usage;
                session.context_usage_sequence =
                    update_usage ? terminal->sequence : log.context_usage_sequence;
                if (usage)
                    session.context_usage = persistence::PersistedContextUsage{
                        usage->input_tokens, usage->window_tokens, usage->model, usage->estimated};
                for (const auto &current : log.turns) {
                    const auto &record =
                        terminal && current.turn_id == terminal->turn_id ? *terminal : current;
                    persistence::PersistedChatTurn turn;
                    turn.turn_id = record.turn_id;
                    turn.submission = record.submission;
                    turn.user_text = record.user_text;
                    turn.sequence = record.sequence;
                    turn.recorded_at_ms = record.recorded_at_ms;
                    if (record.status == "pending") {
                        // DEC-161: recovery is terminal. Never persist live previews or
                        // reissue an operation whose external effect is unknown.
                        turn.status = "failed";
                        turn.error = unconfirmed_dialog;
                        session.chat_turns.push_back(std::move(turn));
                        continue;
                    }
                    turn.status = record.status;
                    turn.reply_text = record.reply_text;
                    turn.parts = record.parts;
                    turn.timings = record.timings;
                    turn.settlement_event_id = record.settlement_event_id;
                    turn.speaker_source = record.speaker_source;
                    turn.event_trace = record.event_trace;
                    turn.process_sequence = record.process_sequence;
                    turn.error = record.error;
                    session.chat_turns.push_back(std::move(turn));
                }
            }
            if (append && session_id == only_session) {
                if (dialogs == core->dialogs.sessions.end())
                    return {false, "missing follow-up history"};
                if (session.chat_turns.size() >= dialogs->second.max_turns)
                    session.chat_turns.erase(session.chat_turns.begin());
                persistence::PersistedChatTurn turn;
                turn.turn_id = append->turn_id;
                turn.status = append->status;
                turn.sequence = append->sequence;
                turn.recorded_at_ms = append->recorded_at_ms;
                turn.reply_text = append->reply_text;
                session.chat_turns.push_back(std::move(turn));
            }
            // DEC-046: empty runtime equipment is not conversation history.
            if (!session.journal.empty() || !session.chat_turns.empty())
                state.sessions.push_back(std::move(session));
        }
    }
    if (!only_session.empty() && state.sessions.size() != 1)
        return {false, "missing session to persist"};
    const auto saved = only_session.empty()
                           ? core->session_state_store->save(state)
                           : core->session_state_store->save_session(state.sessions.front());
    if (!saved.ok) {
        std::lock_guard report_lock(report_mutex);
        if (last_error != saved.error) {
            last_error = saved.error;
            std::cerr << "mirage-service: session state persist failed: " << saved.error << '\n';
        }
    }
    return saved;
}

// A follow-up is an assistant-only history entry. Publish only after its
// durable snapshot. A simultaneous user turn keeps its own receipt and sequence.
mira::ReplyDelivery deliver_follow_up(const std::shared_ptr<ServiceCore> &core,
                                      const mira::ConversationReply &reply,
                                      const mira::OperationContext &op) {
    using Delivery = mira::ReplyDelivery;
    const auto &id = core->primary_history;
    std::lock_guard state_lock(core->session_state_mutex);
    if (reply.kind != mira::ConversationOutputKind::FollowUp || reply.text.empty() ||
        op.cancelled_or_expired(mira::Timestamp::now()))
        return Delivery::NotSent;
    DialogTurnRecord entry;
    entry.turn_id = reply.delivery_id.to_string();
    entry.status = "ok";
    entry.reply_text = reply.text;
    entry.recorded_at_ms = wall_now_ms();
    {
        std::lock_guard lock(core->dialogs.mutex);
        if (!core->dialogs.sessions.contains(id) && core->dialogs.full())
            return Delivery::NotSent;
        auto &log = core->dialogs.sessions[id];
        auto existing = std::ranges::find(log.turns, entry.turn_id, &DialogTurnRecord::turn_id);
        if (existing != log.turns.end())
            return existing->status == "ok" && existing->user_text.empty() &&
                           existing->reply_text == entry.reply_text
                       ? Delivery::Delivered
                       : Delivery::Uncertain;
        if (!log.max_turns ||
            (log.turns.size() >= log.max_turns && log.turns.front().status == "pending"))
            return Delivery::NotSent;
        entry.sequence = log.next_sequence;
    }
    ipc::ChatTurnUpdatedEvent event;
    project_dialog_turn(entry, event);
    event.session_id = id;
    if (op.cancelled_or_expired(mira::Timestamp::now()))
        return Delivery::NotSent;
    if (!persist_session_state(core, {}, false, true, id, nullptr, &entry).ok)
        return Delivery::Uncertain;
    {
        std::lock_guard lock(core->dialogs.mutex);
        auto &log = core->dialogs.sessions.at(id);
        if (log.turns.size() >= log.max_turns)
            log.turns.erase(log.turns.begin());
        entry.pet_completion_order = core->pet_completion_order.fetch_add(1) + 1;
        log.turns.push_back(std::move(entry));
        ++log.next_sequence;
        ++log.total_recorded;
    }
    core->events.publish_chat_turn(std::move(event));
    return Delivery::Delivered;
}

bool stop_follow_ups(ServiceCore &core) {
    if (!core.follow_ups)
        return true;
    auto stopped = core.follow_ups->close();
    core.follow_ups.reset();
    if (!stopped)
        std::cerr << "mirage-service: follow-up dispatch requires reconciliation: "
                  << stopped.error().safe_message << "\n";
    return stopped.has_value();
}

bool start_follow_ups(const std::shared_ptr<ServiceCore> &core, std::filesystem::path root) try {
    if (!core->session_state_store || !core->dispatch_environment || !core->model_layer)
        return true;
    // Empty histories have no durable ID. Wait for a saved admission before
    // opening a route, or every idle launch would orphan an empty database.
    {
        std::lock_guard lock(core->dialogs.mutex);
        const auto primary = core->dialogs.sessions.find(core->primary_history);
        if (primary == core->dialogs.sessions.end() || primary->second.turns.empty())
            return true;
    }
    const auto identity = core->host.agent_identity();
    auto provider = core->model_layer->follow_up_provider();
    if (!identity || !provider)
        return true;
    if (root.empty())
        root = persistence::default_state_directory();
    const auto &principal = identity->principal;
    // A changed local profile or replaced default history cannot claim the old route.
    root /= "follow-ups-" +
            mira::digest_string(principal.host_id.to_string() + "/" + core->primary_history)
                .to_string();
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    if (ec || !std::filesystem::is_directory(std::filesystem::symlink_status(root)))
        return false;
#ifndef _WIN32
    std::filesystem::permissions(root, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace, ec);
    if (ec)
        return false;
#endif
    core->follow_up_route = {principal, "mirage.local", core->primary_history};
    // Only this private route can admit a due interaction. The profile used for
    // memory and deployment tools remains grant-free.
    core->follow_up_route.principal.grants.push_back(
        {.capability = "mira.interaction.input", .resources = {}});
    const std::weak_ptr<ServiceCore> weak = core;
    mira::ConversationChannel channel{
        [weak](const auto &route) {
            auto owner = weak.lock();
            return owner && owner->model_available.load() &&
                   owner->primary_history == route.destination;
        },
        [weak](const auto &route, const auto &reply, const auto &operation) {
            auto owner = weak.lock();
            if (!owner || !owner->model_available.load() ||
                owner->primary_history != route.destination)
                return mira::ReplyDelivery::NotSent;
            return deliver_follow_up(owner, reply, operation);
        }};
    mira::ManagedConversationConfig config{
        .executor = core->executor,
        .data_directory = root,
        .agent_id = principal.host_id.value,
        .routes = {core->follow_up_route},
        .environment = core->dispatch_environment,
        .create_model = [provider]() -> mira::Result<std::shared_ptr<mira::IModelProvider>> {
            return provider;
        }};
    auto opened = mira::ManagedConversation::open_follow_ups(std::move(config), std::move(channel));
    if (!opened)
        return false;
    core->follow_ups = std::move(opened).value();
    return true;
} catch (...) {
    return false;
}

} // namespace detail

ServiceInfo runtime_service_info() {
    // The service owns the process's Executor and the hosted pinned runtime
    // and outlives any GUI (design doc section 12, EXEC-01, DEC-007).
    return {kServiceName, true};
}

struct RuntimeService::Impl {
    enum class Lifecycle { New, Running, Terminal };

    std::atomic_bool desktop_authorization_pending{false};
    std::shared_ptr<integration::ResidentDesktopPerception> resident_perception;
    desktop::CancelToken resident_stop;
    std::mutex resident_refresh_mutex;
    std::future<void> resident_refresh;
    ServiceConfig config;
    std::string socket_path;
    /// Fail-closed hook used when the config carries neither the DEC-020
    /// async hub nor a legacy confirmation handler (DEC-010): headless
    /// services reject every Confirm rule.
    permission::DenyAllConfirmation fail_closed_confirmation;
    /// Non-owning observer of the configured async confirmation surface
    /// (DEC-020); null unless config.confirmation_hub is set. The config
    /// shared_ptr owns the hub.
    permission::AsyncConfirmationHub *confirmation_hub = nullptr;
    std::shared_ptr<detail::ServiceCore> core = std::make_shared<detail::ServiceCore>();
    integration::McpDeployment mcp;
    std::unique_ptr<detail::PetProjectionRefresh> pet_refresh;
    /// Non-owning observer of the loop object; the executor's blocking
    /// worker owns the loop itself. Valid from a successful start_worker()
    /// until the lifecycle leaves Running (the run()/destructor path joins
    /// the loop before touching anything else).
    /// Atomic: request_shutdown() is legal from any thread, including while
    /// the owning thread's teardown has already detached the loop.
    std::atomic<detail::ServiceLoop *> loop{nullptr};
    /// Serializes request_shutdown's stop_serving() dereference against
    /// the teardown that detaches and destroys the loop.
    std::mutex loop_mutex;
    ipc::IpcListener listener;
    kairo::WorkerHandle loop_worker;
    /// Desktop Overlay presentation (M5-09, DEC-029): null without
    /// config.overlay_carrier. The presenter is owned here so the hub
    /// publish hook and the atom overlay feed hold stable raw pointers;
    /// the pump worker (executor-owned adapter) is joined by teardown()
    /// before this member is destroyed.
    std::unique_ptr<detail::OverlayPresenter> overlay;
    kairo::WorkerHandle overlay_worker;
    std::unique_ptr<detail::TrayPresenter> tray;
    kairo::WorkerHandle tray_worker, tray_actions_worker;
    std::atomic_bool product_failed{false}, product_stopping{false};
    std::atomic_bool product_maintenance_active{false};
    kairo::TimerHandle product_maintenance;
    // Serialized context only: UI window activation and exit prompt epochs.
    ipc::ProductState product;
    std::unique_ptr<detail::PetProcess> pet_process;
    /// M10-06 (DEC-095): bounded retained-command-output store; null without
    /// config.basic_output_directory (exec stays preview-only).
    std::unique_ptr<BasicOutputStore> basic_outputs;
    pet::Projection pet_projection{
        conversation::generate_id()}; // serial context, one presentation only
    std::uint64_t published_pet_revision = 0;
    pet::BubbleProjection bubble_projection; // serial-context-only
    std::optional<pet::Status> published_pet;
    std::promise<void> loop_done;
    std::future<void> loop_done_future;
    std::atomic<Lifecycle> lifecycle{Lifecycle::New};
    int shutdown_fd = -1;
    ServiceRunReport run_report;

    explicit Impl(ServiceConfig service_config)
        : config(std::move(service_config)),
          socket_path(config.socket_path.empty() ? ipc::default_socket_path()
                                                 : config.socket_path) {
        if (config.pet)
            pet_process = std::make_unique<detail::PetProcess>(core->executor, config.pet);
        if (!config.basic_output_directory.empty()) {
            BasicOutputStoreConfig store_config;
            store_config.directory = config.basic_output_directory;
            basic_outputs = std::make_unique<BasicOutputStore>(store_config);
        }
        core->mirage_version = config.mirage_version;
        core->max_steps_per_task = config.max_steps_per_task;
        core->max_task_records = config.max_task_records;
        core->max_sessions = config.max_sessions;
        core->max_history_entries = config.max_history_entries;
        core->max_result_bytes = config.max_result_bytes;
        core->step_timeout = config.step_timeout;
        core->command_wait = config.command_wait;
        core->visual_registry = config.visual_registry;
        {
            std::lock_guard lock(core->registry.mutex);
            core->registry.capacity = config.max_task_records;
        }
        {
            std::lock_guard lock(core->sessions.mutex);
            core->sessions.capacity = config.max_sessions;
        }
        // The conversation journal (DEC-021): bounded pinned in-memory event
        // store behind the pinned-free SessionJournal adapter; constructed
        // with the service, so the session.* faces are always served.
        core->journal = std::make_shared<mirage::integration::SessionJournal>();
        {
            std::lock_guard lock(core->workflows.mutex);
            core->workflows.capacity =
                std::min(config.max_workflow_definitions, persistence::kWorkflowCatalogMaxEntries);
        }
        {
            std::lock_guard lock(core->workflow_runs.mutex);
            core->workflow_runs.capacity = config.max_workflow_runs;
        }
        // The workflow event bridge (DEC-023): constructed with the service,
        // so the workflow.* faces are always served. Its sink publishes
        // directly into the hub — appends arrive on pinned drive threads and
        // may fire from within a serial handler (the publish gate drive), so
        // a serial re-submission would re-enter the serial domain; the Topic
        // is thread-safe and the per-connection queues stay bounded
        // (workflow.runs is the snapshot truth).
        core->workflow_bridge = std::make_shared<mirage::integration::WorkflowEventBridge>();
        core->workflow_bridge->set_sink([weak = std::weak_ptr<detail::ServiceCore>(core)](
                                            const mirage::integration::WorkflowRunEventView &view) {
            const auto live_core = weak.lock();
            if (!live_core) {
                return;
            }
            ipc::WorkflowRunUpdatedEvent event;
            event.run_id = view.run_id;
            event.workflow_id = view.workflow_id;
            event.state = view.state;
            if (view.state == "completed" || view.state == "failed" || view.state == "cancelled") {
                std::lock_guard lock(live_core->workflow_runs.mutex);
                const auto found = live_core->workflow_runs.runs.find(view.run_id);
                if (found != live_core->workflow_runs.runs.end() &&
                    !found->second.pet_completion_order)
                    found->second.pet_completion_order =
                        live_core->pet_completion_order.fetch_add(1) + 1;
            }
            event.run_epoch = view.run_epoch;
            if (!view.summary.empty()) {
                event.summary = view.summary;
            }
            live_core->events.publish_workflow_run(std::move(event));
        });
        // One controller for the whole service (DEC-010): the configured
        // policy plus the configured confirmation surface — the DEC-020
        // async hub, the legacy sync hook, or the fail-closed default.
        permission::ConfirmationHandler *handler = &fail_closed_confirmation;
        if (config.confirmation_hub != nullptr) {
            confirmation_hub = config.confirmation_hub.get();
            handler = confirmation_hub;
        } else if (config.confirmation) {
            handler = config.confirmation.get();
        }
        core->permission =
            std::make_shared<permission::PermissionController>(config.permission_policy, *handler);
        // The Desktop Overlay presenter (M5-09, DEC-029): constructed with
        // the service so the hub hook below (and later the atom overlay
        // feed) can hold a stable raw pointer. A null carrier keeps it
        // null and the service behaves exactly as before.
        if (config.overlay_carrier != nullptr) {
            detail::OverlayPresenter::Dependencies overlay_dependencies;
            overlay_dependencies.carrier = config.overlay_carrier.get();
            overlay_dependencies.events = core->events.subscribe(kOverlayEventQueueCapacity);
            overlay_dependencies.on_click = [raw =
                                                 this](const mirage::desktop::OverlayClick &click) {
                raw->deliver_overlay_click(click);
            };
            overlay_dependencies.is_pending =
                [hub = confirmation_hub](const std::string &request_id) {
                    return hub != nullptr ? hub->is_pending(request_id) : false;
                };
            overlay_dependencies.show_debug = config.overlay_debug;
            overlay = std::make_unique<detail::OverlayPresenter>(std::move(overlay_dependencies));
        }
        if (confirmation_hub != nullptr) {
            // The hub raises requests from the driver thread; the publish
            // rides the same serial-domain best-effort path as the task
            // events (DEC-020 decision 6). By-value core capture: the hook
            // may fire while teardown is draining drivers. The overlay
            // mirror (M5-09) publishes on the calling thread into the
            // presenter's LatestMailbox — bounded and never blocking.
            confirmation_hub->set_publish_hook([core = core, overlay = overlay.get()](
                                                   const permission::PendingConfirmation &pending) {
                ipc::PermissionRequestedEvent event;
                event.request_id = pending.request_id;
                event.capability = pending.capability;
                event.resource = pending.resource;
                event.task_id = pending.task_id;
                event.timeout_ms = pending.timeout_ms;
                detail::publish_permission_request_best_effort(core, std::move(event));
                if (overlay != nullptr) {
                    overlay->show_confirmation({pending.request_id, pending.capability,
                                                pending.resource, pending.timeout_ms});
                }
            });
        }
        loop_done_future = loop_done.get_future();
    }

    integration::PerceptionSessionOptions
    resident_options(desktop::CapturePresentation presentation = {}) const {
        integration::PerceptionSessionOptions options;
        options.source_id = "runtime-desktop-" + mira::OperationId::generate().to_string();
        options.cancelled = resident_stop;
        options.presentation = std::move(presentation);
        options.sample_period = std::chrono::milliseconds{config.perception_sample_period_ms};
        options.authorized = [actions = core->actions, permission = core->permission,
                              authority = core->actions->authority_epoch()] {
            return authority && actions->authority_epoch() == authority && permission &&
                   permission->policy().rule_for(permission::Capability::ScreenCapture) ==
                       permission::Rule::Allow;
        };
        return options;
    }

    void warm_resident_perception() const {
        auto *screen = core->environment ? core->environment->screen() : nullptr;
        if (!resident_perception || !screen || resident_stop.cancelled() ||
            !resident_options().authorized())
            return;
        const auto grant = screen->desktop_authorization(resident_stop);
        if (!grant.remembered)
            return; // Never acquire a new grant from a background worker.
        auto session = screen->create_desktop_interaction_session();
        if (session)
            (void)resident_perception->adopt(
                std::move(session), resident_options(harness_desktop_context().exclude_pet), true);
    }
    void queue_resident_refresh() {
        std::lock_guard lock(resident_refresh_mutex);
        if (!resident_perception || resident_stop.cancelled())
            return;
        try {
            if (resident_refresh.valid()) {
                if (resident_refresh.wait_for(std::chrono::milliseconds{0}) !=
                    std::future_status::ready)
                    return; // One visible finite refresh at a time.
                resident_refresh.get();
            }
            resident_refresh = core->executor.submit_auto([this] { warm_resident_perception(); });
        } catch (const std::exception &error) {
            std::cerr << "mirage-service: resident refresh failed: " << error.what() << '\n';
        }
    }

    integration::DesktopToolContext harness_desktop_context() const {
        integration::DesktopToolContext desktop;
        desktop.environment = core->environment;
        desktop.reuse_recent_observation = true;
        desktop.require_task_purpose =
            desktop.environment &&
            (desktop.environment->window() || desktop.environment->screen() ||
             desktop.environment->accessibility() || desktop.environment->input() ||
             desktop.environment->application());
        desktop.actions = core->actions;
        if (pet_process) {
            desktop.exclude_pet = [this](const desktop::CancelToken &cancel) {
                return core->executor
                    .submit_on(core->serial,
                               [this, cancel] { return pet_process->exclude_presentation(cancel); })
                    .get();
            };
        }
        desktop.output_retention = basic_outputs.get();
        desktop.basic_tools = config.basic_tools;
        if (core->ocr_pipeline && core->ocr_pipeline->running()) {
            desktop.mark = [pipeline = core->ocr_pipeline.get(),
                            presentation = desktop.exclude_pet](
                               const auto &crop, const auto &cancel, const auto &deadline) {
                return pipeline->mark(crop, cancel, deadline, presentation);
            };
            desktop.with_visual_reference =
                [pipeline = core->ocr_pipeline.get()](const auto &scope, const auto &ref,
                                                      const auto &action) {
                    return pipeline->registry().with_reference(scope, ref, action);
                };
            desktop.with_visual_references =
                [pipeline = core->ocr_pipeline.get()](const auto &scope, const auto &from,
                                                      const auto &to, const auto &action) {
                    return pipeline->registry().with_references(scope, from, to, action);
                };
            desktop.ocr_image = [pipeline = core->ocr_pipeline.get()](
                                    const auto &image, const auto &cancel, const auto &deadline) {
                return pipeline->read_image_ocr(image, cancel, deadline);
            };
            desktop.ocr_image_contextual =
                [pipeline = core->ocr_pipeline.get()](const auto &image, const auto &key,
                                                      const auto &cancel, const auto &deadline) {
                    return pipeline->read_image_ocr(image, cancel, deadline, key);
                };
            if (resident_perception) {
                desktop.resident_session = [resident = resident_perception](bool input,
                                                                            auto options) {
                    return resident->attach(input, std::move(options));
                };
                desktop.continuous_session = [this, resident = resident_perception,
                                              presentation = desktop.exclude_pet](auto session,
                                                                                  auto options) {
                    const bool input = session && session->input_supported();
                    return resident->connect(std::move(session), resident_options(presentation),
                                             std::move(options), input);
                };
            }
            desktop.query_image_state =
                [pipeline = core->ocr_pipeline.get()](const auto &key, const auto &cancel,
                                                      const auto &deadline) {
                    return pipeline->query_image_state(key, cancel, deadline);
                };
            desktop.ocr = [pipeline = core->ocr_pipeline.get(), presentation = desktop.exclude_pet](
                              const auto &cancel, const auto &deadline) {
                const auto begin = std::chrono::steady_clock::now();
                const auto fresh =
                    pipeline->refresh_presented(true, cancel, deadline, presentation);
                integration::DesktopOcrResult result;
                result.ok = fresh.captured && fresh.analyzed;
                result.cancelled = fresh.capture_cancelled || fresh.analysis_cancelled;
                result.error = fresh.captured ? fresh.analysis_error : fresh.capture_error;
                result.snapshot = fresh.publish.snapshot;
                result.display_id = fresh.display_id;
                result.model_revision = pipeline->model_revision();
                result.backend_calls = pipeline->backend_calls();
                result.display_geometry = fresh.display_geometry;
                result.capture_begin = begin;
                result.capture_end = std::chrono::steady_clock::now();
                return result;
            };
        }
        desktop.authorize = [permission = core->permission](
                                const std::string &capability, const std::string &resource,
                                const integration::AtomCancelProbe &cancelled,
                                const std::string &task_id, const std::string &operation_id) {
            const auto parsed = permission::capability_from_name(capability);
            if (!permission || !parsed)
                return false;
            permission::PermissionRequest request;
            request.capability = *parsed;
            request.resource = resource;
            request.task_id = task_id;
            request.operation_id = operation_id;
            return permission->authorize(request, cancelled).allowed;
        };
        return desktop;
    }

    ipc::ServiceIdentity identity() const {
        ipc::ServiceIdentity result;
        result.name = kServiceName;
        result.mirage_version = config.mirage_version.empty() ? "unknown" : config.mirage_version;
        result.mira_core_version = mira_core_version_string();
        result.host_status = host_status_name(core->host.status());
        result.protocol = ipc::kProtocolVersion;
        // DEC-012: an event-capable service always advertises the member.
        result.events = true;
        // DEC-020: the async confirmation face is advertised by presence and
        // value — a hub-equipped service is true, a headless one false.
        result.permissions = confirmation_hub != nullptr;
        // DEC-021: the session faces (list / open / history) are always
        // served; the journal is constructed with the service.
        result.sessions = true;
        // DEC-023: the workflow faces are always served; the bridge is
        // constructed with the service and the surface attaches at start().
        result.workflows = true;
        // DEC-026: the observation face is always served; a request before
        // an environment is bound fails closed with `unavailable`.
        result.observation = true;
        // DEC-027: the dialog face rides the configured model layer
        // (equipment-dependent, like the `permissions` bit).
        result.chat = core->model_available.load();
        // M5-07: the policy face is core equipment — always served.
        result.policy = true;
        result.pet_status = true;
        result.pet_bubbles = true;
        if (tray)
            result.tray = tray->ready();
        return result;
    }

    std::size_t active_product_work() {
        std::size_t active = 0;
        {
            std::lock_guard lock(core->registry.mutex);
            for (const auto &[id, record] : core->registry.tasks) {
                (void)id;
                if (!record.driver_done && record.final_progress.empty())
                    ++active;
            }
        }
        {
            std::lock_guard lock(core->dialogs.mutex);
            for (const auto &[id, dialog] : core->dialogs.sessions) {
                (void)id;
                if (!dialog.in_flight_turn_id.empty())
                    ++active;
            }
        }
        {
            std::lock_guard lock(core->workflow_runs.mutex);
            for (const auto &[id, record] : core->workflow_runs.runs) {
                (void)record;
                const auto view = core->host.workflow_run_view(id);
                if (!view.ok || (view.view.state != "completed" && view.view.state != "failed" &&
                                 view.view.state != "cancelled"))
                    ++active;
            }
        }
        return active;
    }
    pet::Status pet_snapshot() {
        std::vector<pet::Work> work;
        // Registries are already capacity-bounded; cap this ephemeral view too.
        const auto append = [&](pet::Work item) {
            if (work.size() <= pet::max_work_items)
                work.push_back(std::move(item)); // one extra marks capacity rejection
        };
        {
            std::vector<pet::Work> tasks;
            {
                std::lock_guard lock(core->registry.mutex);
                for (const auto &[id, record] : core->registry.tasks) {
                    if (record.from_recovery)
                        continue;
                    if (!record.final_progress.empty() &&
                        record.pet_completion_order <= pet_projection.completed_seen() &&
                        (pet_projection.current().source_kind != "task" ||
                         pet_projection.current().source_id != id))
                        continue;
                    if (tasks.size() > pet::max_work_items)
                        break;
                    tasks.push_back({"task", id, record.session_id,
                                     record.cancel.cancelled() && record.final_progress.empty()
                                         ? "cancelling"
                                     : record.final_progress == "Completed" &&
                                             (!record.has_success || !record.success)
                                         ? "Failed"
                                         : record.final_progress,
                                     "unknown", false, record.pet_completion_order});
                }
            }
            for (auto &item : tasks) {
                if (item.state.empty()) {
                    const auto view = core->host.task_view(TaskIdentity{item.source_id});
                    item.state = view.ok ? progress_name(view.view.progress) : "Unknown";
                    if (view.ok && item.state == "Completed" && !view.view.success)
                        item.state = "Failed";
                }
                item.state = item.state == "Completed"    ? "completed"
                             : item.state == "Failed"     ? "failed"
                             : item.state == "Cancelled"  ? "cancelled"
                             : item.state == "Paused"     ? "paused"
                             : item.state == "cancelling" ? "cancelling"
                                                          : "active";
                append(std::move(item));
            }
        }
        {
            std::lock_guard lock(core->dialogs.mutex);
            for (const auto &[session, log] : core->dialogs.sessions) {
                for (const auto &record : log.turns) {
                    // Live work, unseen settlements and the displayed terminal only;
                    // restored history has no current-owner completion watermark.
                    if (record.status != "pending" &&
                        record.pet_completion_order <= pet_projection.completed_seen() &&
                        (pet_projection.current().source_kind != "turn" ||
                         pet_projection.current().source_id != record.turn_id))
                        continue;
                    const auto state = record.status == "pending"
                                           ? (record.cancel_requested ? "cancelling" : "active")
                                       : record.was_cancelled  ? "cancelled"
                                       : record.status == "ok" ? "completed"
                                                               : "failed";
                    const auto phase = !record.pet_tool_phase.empty() ? record.pet_tool_phase
                                       : record.model_in_flight       ? "thinking"
                                                                      : "unknown";
                    append({"turn", record.turn_id, session, state, phase,
                            record.status == "pending" && phase != "unknown",
                            record.pet_completion_order});
                    if (work.size() > pet::max_work_items)
                        break;
                }
                if (work.size() > pet::max_work_items)
                    break;
            }
        }
        std::vector<std::string> runs;
        {
            std::lock_guard lock(core->workflow_runs.mutex);
            for (const auto &[id, record] : core->workflow_runs.runs) {
                (void)record;
                if (runs.size() > pet::max_work_items)
                    break;
                runs.push_back(id);
            }
        }
        bool waiting = confirmation_hub && !confirmation_hub->pending().empty();
        for (const auto &id : runs) {
            const auto view = core->host.workflow_run_view(id);
            std::string state = view.ok ? view.view.state : "running";
            std::uint64_t completion_order = 0;
            const bool terminal = state == "completed" || state == "failed" || state == "cancelled";
            if (terminal) {
                std::lock_guard lock(core->workflow_runs.mutex);
                auto &record = core->workflow_runs.runs.at(id);
                if (!record.pet_completion_order)
                    record.pet_completion_order = core->pet_completion_order.fetch_add(1) + 1;
                completion_order = record.pet_completion_order;
            }
            if ((state == "completed" || state == "failed" || state == "cancelled") &&
                completion_order <= pet_projection.completed_seen() &&
                (pet_projection.current().source_kind != "workflow" ||
                 pet_projection.current().source_id != id))
                continue;
            waiting = waiting || state == "waiting_user";
            if (state != "completed" && state != "failed" && state != "cancelled" &&
                state != "paused")
                state = "active";
            append({"workflow", id, {}, state, "unknown", false, completion_order});
        }
        auto snapshot =
            pet_projection.update(host_status_name(core->host.status()), work,
                                  core->actions && core->actions->authority_epoch() == 0, waiting,
                                  pet::Projection::Clock::now());
        pet::Preview thought, answer;
        bool model_active = false;
        std::string final_reply;
        std::shared_ptr<detail::PetTextFeed> feed;
        if (snapshot.source_kind == "turn") {
            std::lock_guard lock(core->dialogs.mutex);
            const auto session = core->dialogs.sessions.find(snapshot.session_id);
            if (session != core->dialogs.sessions.end())
                for (auto &record : session->second.turns)
                    if (record.turn_id == snapshot.source_id) {
                        model_active = record.model_in_flight && !record.cancel_requested;
                        if (record.status == "ok")
                            final_reply = record.reply_text;
                        feed = record.pet_text_feed;
                        if (record.status != "pending")
                            record.pet_text_feed.reset();
                        break;
                    }
        }
        const bool have_thought = feed && feed->thinking.try_load(thought);
        const bool have_answer = feed && feed->answer.try_load(answer);
        snapshot.bubble = bubble_projection.update(
            snapshot, model_active, final_reply, have_thought ? &thought : nullptr,
            have_answer ? &answer : nullptr, pet::BubbleProjection::Clock::now());
        // The escaped wire size, not just UTF-8 bytes, must fit the existing cap.
        while (snapshot.bubble && ipc::encode_event({1, ipc::PetUpdatedEvent{snapshot}}).size() >
                                      pet::max_status_wire_bytes - 64) {
            auto &bubble = *snapshot.bubble;
            if (bubble.text.size() <= 128) {
                snapshot.bubble.reset();
                break;
            }
            bubble.text = pet::bubble_line(bubble.text, bubble.text.size() - 128);
            bubble.truncated = true;
        }
        auto comparable = [](pet::Status value) {
            value.revision = value.elapsed_ms = 0;
            if (value.bubble)
                value.bubble->remaining_ms = 0;
            return value;
        };
        if (!published_pet || comparable(snapshot) != comparable(*published_pet)) {
            snapshot.revision = ++published_pet_revision;
            core->events.publish_pet_status({snapshot});
            published_pet = snapshot;
        } else
            snapshot.revision = published_pet_revision;
        return snapshot;
    }

    void refresh_pet_from_dialog() {
        if (product_stopping.load())
            return;
        pet_refresh->post();
    }

    ipc::ProductState product_snapshot() {
        auto result = product;
        result.frontend_pid = config.frontend ? config.frontend->pid() : 0;
        if (pet_process) {
            pet_process->poll();
            result.pet_pid = pet_process->pid();
            result.pet_state = pet_process->state();
            result.pet_diagnostic = pet_process->diagnostic();
        } else if (config.pet_expected) {
            result.pet_pid = 0;
            result.pet_state = "failed";
            result.pet_diagnostic = missing_pet_message;
        }
        if (result.frontend_pid == 0)
            product.frontend_ready = false;
        result.frontend_ready = product.frontend_ready;
        result.active_work = active_product_work();
        return result;
    }
    bool product_open(std::string &diagnostic) {
        if (!tray || !tray->ready() || !config.frontend) {
            diagnostic = "tray runtime is not ready";
            return false;
        }
        if (!config.frontend->pid())
            product.frontend_ready = false;
        if (!config.frontend->open(socket_path, diagnostic))
            return false;
        ++product.window_epoch;
        publish_host_status(core->host.status()); // wake subscribers; snapshot holds state
        return true;
    }
    bool product_action(const ipc::ProductControlRequest &request, std::string &diagnostic) {
        if (!tray || !tray->ready()) {
            diagnostic = "product actions require a registered tray runtime";
            return false;
        }
        if (request.action == "pet_start" || request.action == "pet_stop" ||
            request.action == "pet_ready") {
            if (product_stopping.load() || !pet_process) {
                diagnostic = !product_stopping.load() && config.pet_expected && !pet_process
                                 ? missing_pet_message
                                 : "pet carrier is unavailable or owner is closing";
                return false;
            }
            if (request.action == "pet_ready")
                return pet_process->ready(request.pet_pid, diagnostic);
            return request.action == "pet_start" ? pet_process->start(socket_path, diagnostic)
                                                 : pet_process->stop(diagnostic);
        }
        if (request.action == "frontend_ready") {
            if (!config.frontend || config.frontend->pid() != request.frontend_pid) {
                diagnostic = "frontend is not owned by this tray";
                return false;
            }
            product.frontend_ready = true;
        }
        if (request.action == "open")
            return product_open(diagnostic);
        if (request.action == "quit") {
            if (active_product_work() == 0) {
                request_loop_stop();
                return true;
            }
            if (!product.exit_pending)
                ++product.exit_epoch;
            product.exit_pending = true;
            return product_open(diagnostic); // also reopens a closed UI for confirmation
        }
        if (request.action == "confirm_quit" || request.action == "cancel_quit") {
            if (!product.exit_pending || request.exit_epoch != product.exit_epoch) {
                diagnostic = "exit confirmation is stale";
                return false;
            }
            product.exit_pending = false;
            if (request.action == "confirm_quit")
                request_loop_stop();
            else
                publish_host_status(core->host.status());
        }
        return true;
    }
    HostOutcome command_pause_resume(const std::string &task_id, bool pause) {
        {
            std::lock_guard lock(core->registry.mutex);
            const auto found = core->registry.tasks.find(task_id);
            if (found == core->registry.tasks.end())
                return {false, {"not_found", "unknown task id"}};
            if (found->second.from_recovery)
                return {false,
                        {"invalid_state",
                         "task belongs to a previous service run and is already settled"}};
        }
        if (!pause) {
            const auto view = core->host.task_view(TaskIdentity{task_id});
            if (view.ok && view.view.progress != TaskProgress::Paused &&
                !terminal_progress(view.view.progress))
                return {false, {"invalid_state", "task is not paused"}};
        }
        return pause ? core->host.pause_task(TaskIdentity{task_id})
                     : core->host.resume_task(TaskIdentity{task_id});
    }

    void handle_tray_action(detail::TrayPresenter::Action action) {
        // ActionWorker, never SDK callback: bounded admission, consumed future.
        auto future = core->executor.submit_on(core->serial, [this, action = std::move(action)] {
            std::string diagnostic;
            if (action.kind == desktop::TrayAction::OpenShell ||
                action.kind == desktop::TrayAction::Quit) {
                if (!product_action({action.kind == desktop::TrayAction::Quit ? "quit" : "open", 0},
                                    diagnostic))
                    std::cerr << "mirage-tray: " << diagnostic << '\n';
            } else if (action.kind == desktop::TrayAction::PetStart ||
                       action.kind == desktop::TrayAction::PetStop) {
                if (!product_action(
                        {action.kind == desktop::TrayAction::PetStart ? "pet_start" : "pet_stop",
                         0},
                        diagnostic))
                    std::cerr << "mirage-tray: " << diagnostic << '\n';
            } else if (!action.task_id.empty()) {
                const auto result =
                    command_pause_resume(action.task_id, action.kind == desktop::TrayAction::Pause);
                if (!result.ok)
                    std::cerr << "mirage-tray: " << result.error.message << '\n';
                else
                    detail::publish_task_updated(core, action.task_id);
            }
        });
        try {
            future.get();
        } catch (const std::exception &error) {
            std::cerr << "mirage-tray: action failed: " << error.what() << '\n';
            product_failed.store(true);
            request_loop_stop();
        }
    }

    // --- response helpers (loop thread via posted payloads) ---------------

    void respond(std::uint64_t connection_id, std::uint64_t correlation_id,
                 ipc::ResponsePayload payload) {
        ipc::Response response;
        response.ok = true;
        response.id = correlation_id;
        response.payload = std::move(payload);
        detail::ServiceLoop *active = loop.load(std::memory_order_acquire);
        if (active != nullptr) {
            active->post_response(connection_id, ipc::encode_response(response));
        }
    }

    void fail(std::uint64_t connection_id, std::uint64_t correlation_id, std::string code,
              std::string message, bool close_after = false) {
        ipc::Response response;
        response.ok = false;
        response.id = correlation_id;
        response.error = {std::move(code), std::move(message)};
        detail::ServiceLoop *active = loop.load(std::memory_order_acquire);
        if (active == nullptr) {
            return;
        }
        const std::string payload = ipc::encode_response(response);
        if (close_after) {
            active->post_response_and_close(connection_id, payload);
        } else {
            active->post_response(connection_id, payload);
        }
    }

    /// Host status transitions publish into the hub (DEC-012 decision 5):
    /// the LatestMailbox keeps the newest status for subscribe-time seeds
    /// and the change enters the Topic publish path. Bounded and
    /// thread-safe; also legal after the executor drained (teardown), where
    /// subscribers no longer exist but the mailbox stays truthful.
    void publish_host_status(HostStatus status) {
        ipc::HostStatusEvent event;
        event.status = host_status_name(status);
        core->events.publish_host_status(std::move(event));
    }

    // --- request handling --------------------------------------------------

    /// Overlay pump thread (M5-09, DEC-029): a confirm-entry click is a
    /// business decision, so it never resolves on the platform callback
    /// thread — it posts onto the serial domain and resolves through the
    /// hub's reply path (first-response-wins with IPC clients). Admission
    /// rejected during teardown means the click is a discarded interaction.
    void deliver_overlay_click(const mirage::desktop::OverlayClick &click) {
        permission::AsyncConfirmationHub *hub = confirmation_hub;
        if (hub == nullptr) {
            return; // no async face: the overlay shows no confirm entry
        }
        consume_best_effort(core->executor.submit_on(
            core->serial, [hub, request_id = click.request_id, approved = click.approved] {
                (void)hub->resolve(request_id, approved);
            }));
    }

    /// Loop thread: pushes the frame through the service's serial context so
    /// every request (and every host operation it performs) runs serialized
    /// on one thread, and waits for the bounded handler to finish.
    void handle_frame(std::uint64_t connection_id, const std::string &payload) {
        auto handled = core->executor.submit_on(core->serial, [this, connection_id, payload] {
            process_request(connection_id, payload);
        });
        try {
            handled.get();
        } catch (const std::exception &) {
            fail(connection_id, 0, "internal", "request was not admitted by the service runtime",
                 true);
        }
    }

    /// Serial thread: decode and dispatch one request.
    void process_request(std::uint64_t connection_id, const std::string &payload) {
        ipc::RequestDecode decoded = ipc::decode_request(payload);
        if (!decoded.ok) {
            fail(connection_id, 0, "protocol_error", decoded.error, true);
            return;
        }
        const std::uint64_t correlation_id = decoded.id;
        if (auto *request = std::get_if<ipc::HelloRequest>(&decoded.body)) {
            (void)request;
            respond(connection_id, correlation_id, identity());
            return;
        }
        if (std::holds_alternative<ipc::PetStatusRequest>(decoded.body)) {
            respond(connection_id, correlation_id, pet_snapshot());
            return;
        }
        if (auto *request = std::get_if<ipc::ProductControlRequest>(&decoded.body)) {
            std::string diagnostic;
            if (!product_action(*request, diagnostic))
                fail(connection_id, correlation_id, "invalid_state", diagnostic);
            else
                respond(connection_id, correlation_id, product_snapshot());
            return;
        }
        if (auto *request = std::get_if<ipc::SubmitTaskRequest>(&decoded.body)) {
            handle_submit(connection_id, correlation_id, std::move(*request));
            return;
        }
        if (auto *request = std::get_if<ipc::ListTasksRequest>(&decoded.body)) {
            (void)request;
            handle_list(connection_id, correlation_id);
            return;
        }
        if (auto *request = std::get_if<ipc::InspectTaskRequest>(&decoded.body)) {
            handle_inspect(connection_id, correlation_id, std::move(request->task_id));
            return;
        }
        if (auto *request = std::get_if<ipc::CancelTaskRequest>(&decoded.body)) {
            handle_cancel(connection_id, correlation_id, std::move(request->task_id));
            return;
        }
        if (auto *request = std::get_if<ipc::PauseTaskRequest>(&decoded.body)) {
            handle_pause_resume(connection_id, correlation_id, std::move(request->task_id),
                                /*pause=*/true);
            return;
        }
        if (auto *request = std::get_if<ipc::ResumeTaskRequest>(&decoded.body)) {
            handle_pause_resume(connection_id, correlation_id, std::move(request->task_id),
                                /*pause=*/false);
            return;
        }
        if (auto *request = std::get_if<ipc::ShutdownRequest>(&decoded.body)) {
            (void)request;
            respond(connection_id, correlation_id, ipc::ShutdownAccepted{});
            // The response above is queued; the loop flushes it on its
            // ordered exit (DEC-007 service.shutdown semantics).
            if (detail::ServiceLoop *active = loop.load(std::memory_order_acquire)) {
                active->stop_serving();
            }
            return;
        }
        if (auto *request = std::get_if<ipc::SubscribeEventsRequest>(&decoded.body)) {
            handle_subscribe(connection_id, correlation_id, request->chat_preview,
                             request->pet_status);
            return;
        }
        if (auto *request = std::get_if<ipc::UnsubscribeEventsRequest>(&decoded.body)) {
            (void)request;
            handle_unsubscribe(connection_id, correlation_id);
            return;
        }
        if (auto *request = std::get_if<ipc::RespondPermissionRequest>(&decoded.body)) {
            handle_permission_respond(connection_id, correlation_id, std::move(*request));
            return;
        }
        if (auto *request = std::get_if<ipc::ListPermissionsRequest>(&decoded.body)) {
            (void)request;
            handle_permission_list(connection_id, correlation_id);
            return;
        }
        if (auto *request = std::get_if<ipc::ListSessionsRequest>(&decoded.body)) {
            (void)request;
            handle_session_list(connection_id, correlation_id);
            return;
        }
        if (auto *request = std::get_if<ipc::OpenSessionRequest>(&decoded.body)) {
            (void)request;
            handle_session_open(connection_id, correlation_id);
            return;
        }
        if (auto *request = std::get_if<ipc::DeleteSessionRequest>(&decoded.body)) {
            handle_session_delete(connection_id, correlation_id, request->session_id);
            return;
        }
        if (auto *request = std::get_if<ipc::CloseSessionRequest>(&decoded.body)) {
            handle_session_close(connection_id, correlation_id, std::move(request->session_id));
            return;
        }
        if (std::holds_alternative<ipc::GetDesktopAuthorizationRequest>(decoded.body)) {
            handle_desktop_authorization(connection_id, correlation_id, nullptr);
            return;
        }
        if (const auto *request = std::get_if<ipc::SetDesktopAuthorizationRequest>(&decoded.body)) {
            handle_desktop_authorization(connection_id, correlation_id, request);
            return;
        }
        if (std::holds_alternative<ipc::GetVisionRequest>(decoded.body)) {
            handle_vision(connection_id, correlation_id, nullptr);
            return;
        }
        if (const auto *request = std::get_if<ipc::SetVisionRequest>(&decoded.body)) {
            handle_vision(connection_id, correlation_id, request);
            return;
        }
        if (std::holds_alternative<ipc::GetModelRequest>(decoded.body)) {
            handle_model_get(connection_id, correlation_id);
            return;
        }
        if (auto *request = std::get_if<ipc::ListModelsRequest>(&decoded.body)) {
            handle_model_list(connection_id, correlation_id, *request);
            return;
        }
        if (auto *request = std::get_if<ipc::SetModelRequest>(&decoded.body)) {
            handle_model_set(connection_id, correlation_id, *request);
            return;
        }
        if (auto *request = std::get_if<ipc::CancelChatRequest>(&decoded.body)) {
            if (request->session_id.empty())
                request->session_id = core->primary_history;
            std::string turn;
            {
                std::lock_guard lock(core->dialogs.mutex);
                const auto it = core->dialogs.sessions.find(request->session_id);
                if (it != core->dialogs.sessions.end() && !it->second.turns.empty()) {
                    auto *active = it->second.active_turn();
                    if (active) {
                        auto &record = *active;
                        if (record.turn_id == it->second.in_flight_turn_id &&
                            record.status == "pending" && !record.saving_terminal) {
                            turn = record.turn_id;
                            record.cancel_requested = true;
                            record.model_in_flight = false;
                            record.pet_text_feed.reset();
                        }
                    }
                }
            }
            if (turn.empty()) {
                fail(connection_id, correlation_id, "invalid_state", "no cancellable turn");
                return;
            }
            const auto result = detail::cancel_dialog_driver(core, request->session_id, turn);
            refresh_pet_from_dialog();
            if (!result.ok) {
                fail(connection_id, correlation_id, result.error.code, result.error.message);
                return;
            }
            respond(connection_id, correlation_id, ipc::DialogTurnAccepted{turn});
            return;
        }
        if (auto *request = std::get_if<ipc::ChatReceiptRequest>(&decoded.body)) {
            if (request->session_id.empty())
                request->session_id = core->primary_history;
            if (!reply_to_submission(connection_id, correlation_id, request->session_id,
                                     request->message_id, nullptr))
                fail(connection_id, correlation_id, "not_found", "no retained chat receipt");
            return;
        }
        if (auto *request = std::get_if<ipc::SessionChatRequest>(&decoded.body)) {
            if (request->session_id.empty())
                request->session_id = core->primary_history;
            handle_session_chat(connection_id, correlation_id, std::move(*request));
            return;
        }
        if (auto *request = std::get_if<ipc::ChatHistoryRequest>(&decoded.body)) {
            if (request->session_id.empty())
                request->session_id = core->primary_history;
            handle_session_chat_history(connection_id, correlation_id, std::move(*request));
            return;
        }
        if (auto *request = std::get_if<ipc::GetPolicyRequest>(&decoded.body)) {
            (void)request;
            handle_policy_get(connection_id, correlation_id);
            return;
        }
        if (auto *request = std::get_if<ipc::SetPolicyRequest>(&decoded.body)) {
            handle_policy_set(connection_id, correlation_id, std::move(*request));
            return;
        }
        if (auto *request = std::get_if<ipc::SessionHistoryRequest>(&decoded.body)) {
            handle_session_history(connection_id, correlation_id, std::move(*request));
            return;
        }
        if (auto *request = std::get_if<ipc::WorkflowListRequest>(&decoded.body)) {
            (void)request;
            handle_workflow_list(connection_id, correlation_id);
            return;
        }
        if (auto *request = std::get_if<ipc::WorkflowSaveRequest>(&decoded.body)) {
            handle_workflow_save(connection_id, correlation_id, std::move(*request));
            return;
        }
        if (auto *request = std::get_if<ipc::WorkflowPublishRequest>(&decoded.body)) {
            handle_workflow_publish(connection_id, correlation_id, std::move(*request));
            return;
        }
        if (auto *request = std::get_if<ipc::WorkflowDeleteRequest>(&decoded.body)) {
            handle_workflow_delete(connection_id, correlation_id, std::move(request->workflow_id));
            return;
        }
        if (auto *request = std::get_if<ipc::WorkflowAtomCatalogRequest>(&decoded.body)) {
            (void)request;
            handle_workflow_atom_catalog(connection_id, correlation_id);
            return;
        }
        if (auto *request = std::get_if<ipc::WorkflowRunsRequest>(&decoded.body)) {
            (void)request;
            handle_workflow_runs(connection_id, correlation_id);
            return;
        }
        if (auto *request = std::get_if<ipc::WorkflowRunRequest>(&decoded.body)) {
            handle_workflow_run(connection_id, correlation_id, std::move(*request));
            return;
        }
        if (auto *request = std::get_if<ipc::WorkflowCancelRunRequest>(&decoded.body)) {
            handle_workflow_cancel(connection_id, correlation_id, std::move(request->run_id));
            return;
        }
        if (const auto *request = std::get_if<ipc::WorkflowRecoveryRequest>(&decoded.body)) {
            auto result = detail::control_workflow_recovery(*core, *request);
            if (result.ok)
                respond(connection_id, correlation_id, std::move(result.payload));
            else
                fail(connection_id, correlation_id, result.error.code, result.error.message);
            return;
        }
        if (const auto *request = std::get_if<ipc::DisableSocialMemoryRequest>(&decoded.body)) {
            if (!request->confirm || !core->session_state_store || !core->workflow_learning) {
                fail(connection_id, correlation_id, "unavailable", "social memory unavailable");
                return;
            }
            auto erased = core->workflow_learning->disable_social_memory();
            if (!erased) {
                const bool busy = erased.error().code == mira::ErrorCode::InvalidState;
                fail(connection_id, correlation_id, busy ? "invalid_state" : "unavailable",
                     busy ? "social memory is in use" : "social erasure unconfirmed");
                return;
            }
            respond(connection_id, correlation_id, ipc::SocialMemoryDisabled{});
            return;
        }
        if (const auto *request = std::get_if<ipc::ForgetUserMemoryRequest>(&decoded.body)) {
            const auto operation = mira::OperationId::parse(request->operation_id);
            if (!request->confirm || !operation || operation->is_nil()) {
                fail(connection_id, correlation_id, "invalid_argument",
                     "invalid erasure confirmation");
                return;
            }
            if (!core->session_state_store || !core->workflow_learning) {
                fail(connection_id, correlation_id, "unavailable",
                     "persistent user memory disabled");
                return;
            }
            const auto erased = core->workflow_learning->forget_user_memory(*operation);
            if (!erased || erased.value().erasure.status != mira::ErasureStatus::Complete) {
                const bool busy = !erased && erased.error().code == mira::ErrorCode::InvalidState;
                fail(connection_id, correlation_id, busy ? "invalid_state" : "unavailable",
                     busy ? "user memory is in use"
                          : "erasure unconfirmed; retry the same operation");
                return;
            }
            respond(
                connection_id, correlation_id,
                ipc::UserMemoryForgotten{request->operation_id, erased.value().idempotent_replay});
            return;
        }
        if (const auto *request = std::get_if<ipc::WorkflowLearningStatusRequest>(&decoded.body)) {
            ipc::WorkflowLearningStatus status;
            if (core->workflow_learning) {
                const auto snapshot = core->workflow_learning->capacity_snapshot();
                if (!snapshot) {
                    fail(connection_id, correlation_id, "unavailable",
                         "workflow learning snapshot unavailable");
                    return;
                }
                const auto &value = snapshot.value();
                status = {true, value.file_bytes, value.limit_bytes, value.reserve_bytes,
                          value.peak_admitted_file_bytes};
            }
            if (!request->experience_turn_id.empty()) {
                if (!core->workflow_learning) {
                    fail(connection_id, correlation_id, "unavailable",
                         "workflow learning disabled");
                    return;
                }
                std::string error;
                auto metadata =
                    core->workflow_learning->find_agent_task(request->experience_turn_id, error);
                if (!metadata) {
                    fail(connection_id, correlation_id, error.empty() ? "not_found" : "unavailable",
                         error.empty() ? "Agent experience not found" : error);
                    return;
                }
                if (const auto *id = metadata->find("candidate_id"); id && id->as_string()) {
                    std::lock_guard lock(core->workflows.mutex);
                    const bool exists = core->workflows.workflows.contains(*id->as_string());
                    metadata->set("catalog_entry_present", exists);
                }
                status.agent_experience_json = mira::canonical_json_string(*metadata);
            }
            respond(connection_id, correlation_id, status);
            return;
        }
        if (auto *request = std::get_if<ipc::WorkflowGetRequest>(&decoded.body)) {
            handle_workflow_get(connection_id, correlation_id, std::move(request->workflow_id));
            return;
        }
        if (auto *request = std::get_if<ipc::CompileWorkflowExperienceRequest>(&decoded.body)) {
            handle_workflow_experience(connection_id, correlation_id, *request);
            return;
        }
        if (auto *request = std::get_if<ipc::ImportWorkflowExperienceRequest>(&decoded.body)) {
            handle_workflow_experience_import(connection_id, correlation_id, *request);
            return;
        }
        if (auto *request = std::get_if<ipc::DesktopObserveRequest>(&decoded.body)) {
            handle_desktop_observe(connection_id, correlation_id, *request);
            return;
        }
        fail(connection_id, correlation_id, "unsupported", "unknown request");
    }

    std::chrono::milliseconds
    effective_step_timeout(const std::optional<std::chrono::milliseconds> &requested) const {
        const std::chrono::milliseconds raw = requested.value_or(config.step_timeout);
        return std::clamp<std::chrono::milliseconds>(raw, std::chrono::milliseconds{1},
                                                     config.step_timeout);
    }

    void handle_submit(std::uint64_t connection_id, std::uint64_t correlation_id,
                       ipc::SubmitTaskRequest request) {
        if (request.goal.empty()) {
            fail(connection_id, correlation_id, "invalid_argument",
                 "task.submit requires a non-empty 'goal'");
            return;
        }
        if (request.goal.size() > kMaxGoalBytes) {
            fail(connection_id, correlation_id, "invalid_argument",
                 "goal exceeds " + std::to_string(kMaxGoalBytes) + " bytes");
            return;
        }
        if (request.steps.size() > core->max_steps_per_task) {
            fail(connection_id, correlation_id, "invalid_argument",
                 "task declares more than " + std::to_string(core->max_steps_per_task) + " steps");
            return;
        }
        for (const auto &step : request.steps) {
            if (step.argument.size() > kMaxArgumentBytes) {
                fail(connection_id, correlation_id, "invalid_argument",
                     "step argument exceeds " + std::to_string(kMaxArgumentBytes) + " bytes");
                return;
            }
        }
        const std::chrono::milliseconds step_timeout = effective_step_timeout(request.step_timeout);

        // Session resolution (DEC-021): the explicit binding must be a known
        // session; absence means the primary session (the M1 wire form).
        std::string session_id;
        {
            std::lock_guard lock(core->sessions.mutex);
            if (request.session_id) {
                if (!core->sessions.contains(*request.session_id)) {
                    fail(connection_id, correlation_id, "not_found", "unknown session id");
                    return;
                }
                session_id = *request.session_id;
            } else {
                session_id = core->primary_history;
            }
        }

        // On the serial thread: direct host call is the owner discipline.
        const TaskSubmissionResult submission = core->host.submit_task(request.goal);
        if (!submission.ok) {
            fail(connection_id, correlation_id, submission.error.code, submission.error.message);
            return;
        }
        {
            std::lock_guard lock(core->registry.mutex);
            if (core->registry.full()) {
                // Explicit bounded-registry rejection; the just-admitted
                // pinned task is rolled back instead of leaking (RULE-07).
                core->host.cancel_task(submission.task);
                fail(connection_id, correlation_id, "invalid_state",
                     "task registry at capacity (" + std::to_string(core->registry.capacity) + ")");
                return;
            }
            detail::TaskRecord record;
            record.id = submission.task.id;
            record.goal = request.goal;
            record.session_id = session_id;
            record.step_timeout = step_timeout;
            record.steps.reserve(request.steps.size());
            for (const auto &step : request.steps) {
                detail::StepRecord entry;
                entry.spec = step;
                record.steps.push_back(std::move(entry));
            }
            core->registry.tasks.emplace(record.id, std::move(record));
        }
        auto driver_submission = core->executor.submit_cancellable(
            [core = core, id = submission.task.id](kairo::StopToken stop) {
                detail::run_driver(stop, core, id);
            });
        {
            std::lock_guard lock(core->drivers_mutex);
            core->drivers.emplace(submission.task.id, std::move(driver_submission));
        }
        // The task goal enters the session conversation (DEC-021): the
        // journal record is the fact, the message event the notification.
        // Serial context, so the direct publish keeps event order aligned
        // with the serialized state change.
        if (core->journal != nullptr) {
            const auto appended =
                core->journal->append_user_message(session_id, submission.task.id, request.goal);
            if (appended.ok) {
                {
                    std::lock_guard raw_lock(core->journal_raw_mutex);
                    core->journal_raw[session_id].push_back(persistence::PersistedJournalEntry{
                        "user", submission.task.id, request.goal, {}, 0});
                }
                ipc::SessionMessageEvent message;
                message.session_id = session_id;
                message.task_id = submission.task.id;
                message.kind = "user";
                message.text = request.goal;
                message.sequence = appended.sequence;
                core->events.publish_session_message(std::move(message));
                detail::persist_session_state(core);
            }
        }
        // Creation event (DEC-012 decision 3); published before the
        // acknowledgement so a subscriber never observes the ack for a task
        // whose created event is still queued behind serial work.
        detail::publish_task_updated(core, submission.task.id);
        ipc::TaskSubmitted submitted;
        submitted.task_id = submission.task.id;
        submitted.session_id = session_id;
        respond(connection_id, correlation_id, std::move(submitted));
    }

    void handle_list(std::uint64_t connection_id, std::uint64_t correlation_id) {
        // Copy the fields the summary needs while holding the registry lock:
        // the blocking task_view call below must run outside the lock, and a
        // bare TaskRecord pointer would race mark_driver_done's
        // final_progress write once the lock is dropped (TSAN, CI run
        // 35504750823).
        struct ListedTask {
            std::string id;
            std::string goal;
            std::string final_progress;
        };
        std::vector<ListedTask> tasks;
        {
            std::lock_guard lock(core->registry.mutex);
            tasks.reserve(core->registry.tasks.size());
            for (const auto &entry : core->registry.tasks) {
                tasks.push_back({entry.first, entry.second.goal, entry.second.final_progress});
            }
        }
        ipc::TaskList list;
        list.tasks.reserve(tasks.size());
        for (auto &task : tasks) {
            ipc::TaskSummary summary;
            if (!task.final_progress.empty()) {
                // Settled (this run or hydrated from the M1-07 recovery
                // file): the recorded terminal name is the truth.
                summary.progress = task.final_progress;
            } else {
                const TaskViewResult view = core->host.task_view(TaskIdentity{task.id});
                summary.progress = view.ok ? progress_name(view.view.progress) : "Unknown";
            }
            summary.id = std::move(task.id);
            summary.goal = std::move(task.goal);
            list.tasks.push_back(std::move(summary));
        }
        respond(connection_id, correlation_id, std::move(list));
    }

    void handle_inspect(std::uint64_t connection_id, std::uint64_t correlation_id,
                        std::string task_id) {
        std::optional<detail::TaskRecord> snapshot;
        {
            std::lock_guard lock(core->registry.mutex);
            if (auto entry = core->registry.tasks.find(task_id);
                entry != core->registry.tasks.end()) {
                snapshot = entry->second;
            }
        }
        if (!snapshot) {
            fail(connection_id, correlation_id, "not_found", "unknown task id");
            return;
        }
        ipc::InspectTask inspect;
        inspect.id = snapshot->id;
        inspect.goal = snapshot->goal;
        if (!snapshot->final_progress.empty()) {
            // Settled (this run or hydrated from the M1-07 recovery file):
            // the recorded terminal name and outcome are the truth.
            inspect.progress = snapshot->final_progress;
            inspect.has_success = snapshot->has_success;
            inspect.success = snapshot->success;
        } else {
            const TaskViewResult view = core->host.task_view(TaskIdentity{snapshot->id});
            inspect.progress = view.ok ? progress_name(view.view.progress) : "Unknown";
            if (view.ok && terminal_progress(view.view.progress)) {
                inspect.has_success = true;
                inspect.success = view.view.success;
            }
        }
        inspect.steps.reserve(snapshot->steps.size());
        for (std::size_t index = 0; index < snapshot->steps.size(); ++index) {
            const detail::StepRecord &record = snapshot->steps[index];
            ipc::StepView step;
            step.index = static_cast<int>(index);
            step.kind = ipc::step_kind_name(record.spec.kind);
            step.status = record.status;
            step.operation_id = record.operation_id;
            step.permission = record.permission;
            step.ok = record.ok;
            step.exit_code = record.exit_code;
            step.result = record.result;
            step.result_truncated = record.result_truncated;
            step.error = record.error;
            inspect.steps.push_back(std::move(step));
        }
        respond(connection_id, correlation_id, std::move(inspect));
    }

    /// Serial thread: cooperative task cancellation (M1-05 cancellation
    /// path). The order matters: the desktop cancel token goes first so an
    /// in-flight provider action ends at its next observation point, then
    /// the driver's executor stop token stops between-step progress, and
    /// the pinned cancel settles the task — the pinned state stays
    /// authoritative and a terminal task is never revived.
    void handle_cancel(std::uint64_t connection_id, std::uint64_t correlation_id,
                       std::string task_id) {
        bool known = false;
        bool from_recovery = false;
        {
            std::lock_guard lock(core->registry.mutex);
            auto entry = core->registry.tasks.find(task_id);
            known = entry != core->registry.tasks.end();
            if (known) {
                from_recovery = entry->second.from_recovery;
                if (!from_recovery) {
                    entry->second.cancel.request_cancel();
                }
            }
        }
        if (!known) {
            fail(connection_id, correlation_id, "not_found", "unknown task id");
            return;
        }
        if (from_recovery) {
            // The task settled in an earlier service era (M1-07); this
            // service's pinned instance has no counterpart to cancel, and
            // a terminal task is never revived.
            fail(connection_id, correlation_id, "invalid_state",
                 "task belongs to a previous service run and is already "
                 "settled");
            return;
        }
        {
            std::lock_guard lock(core->drivers_mutex);
            if (auto driver = core->drivers.find(task_id);
                driver != core->drivers.end() && driver->second.handle.valid()) {
                core->executor.request_task_cancel(driver->second.handle);
            }
        }
        const HostOutcome cancelled = core->host.cancel_task(TaskIdentity{task_id});
        if (!cancelled.ok) {
            fail(connection_id, correlation_id, cancelled.error.code, cancelled.error.message);
            return;
        }
        ipc::TaskCancelled acknowledgement;
        acknowledgement.task_id = task_id;
        const TaskViewResult view = core->host.task_view(TaskIdentity{task_id});
        acknowledgement.progress = view.ok ? progress_name(view.view.progress) : "Unknown";
        // Cancellation admission is a progress advance (DEC-012 decision 3):
        // subscribers see "Cancelling" (or the terminal state the pinned
        // cancel already settled under) before the ack leaves.
        detail::publish_task_updated(core, task_id);
        respond(connection_id, correlation_id, std::move(acknowledgement));
    }

    /// Serial thread: task.pause / task.resume (M5-10, DEC-030) — the
    /// pinned pause family projected onto the wire. The registry guard
    /// mirrors handle_cancel (unknown id not_found; recovery-era tasks are
    /// terminal and never revived); the pinned rejection passes through
    /// verbatim otherwise. The admitted command is a progress advance
    /// (DEC-012 decision 3): subscribers see "Paused" / "Active" before
    /// the ack leaves, and the driving loop parks on / resumes from the
    /// next operation boundary.
    void handle_pause_resume(std::uint64_t connection_id, std::uint64_t correlation_id,
                             std::string task_id, bool pause) {
        // Shared with the tray: recovery/unknown/state guards cannot diverge.
        const HostOutcome commanded = command_pause_resume(task_id, pause);
        if (!commanded.ok) {
            fail(connection_id, correlation_id, commanded.error.code, commanded.error.message);
            return;
        }
        const TaskViewResult view = core->host.task_view(TaskIdentity{task_id});
        const char *progress = view.ok ? progress_name(view.view.progress) : "Unknown";
        if (pause) {
            ipc::TaskPaused acknowledgement;
            acknowledgement.task_id = task_id;
            acknowledgement.progress = progress;
            detail::publish_task_updated(core, task_id);
            respond(connection_id, correlation_id, std::move(acknowledgement));
        } else {
            ipc::TaskResumed acknowledgement;
            acknowledgement.task_id = task_id;
            acknowledgement.progress = progress;
            detail::publish_task_updated(core, task_id);
            respond(connection_id, correlation_id, std::move(acknowledgement));
        }
    }

    /// Serial thread: attach the connection to the service event stream
    /// (DEC-012). The bounded per-connection queue lives in the returned
    /// subscription; the loop drains it after the responses of each pass.
    /// The current host status seeds the stream (seq 1) so a fresh
    /// subscriber starts from the live state, mirroring the frontend mock.
    void handle_subscribe(std::uint64_t connection_id, std::uint64_t correlation_id,
                          bool chat_preview, bool pet_status) {
        detail::ServiceLoop *active = loop.load(std::memory_order_acquire);
        if (active == nullptr) {
            fail(connection_id, correlation_id, "internal", "service loop is not running");
            return;
        }
        auto subscription = core->events.subscribe(config.event_queue_capacity);
        std::optional<ipc::EventPayload> seed;
        if (auto status = core->events.current_host_status()) {
            seed = ipc::EventPayload{std::move(*status)};
        }
        respond(connection_id, correlation_id, ipc::ShutdownAccepted{});
        active->post_attach_events(connection_id, std::move(subscription), std::move(seed),
                                   chat_preview, pet_status);
    }

    /// Serial thread: drop the connection's subscription; idempotent.
    void handle_unsubscribe(std::uint64_t connection_id, std::uint64_t correlation_id) {
        detail::ServiceLoop *active = loop.load(std::memory_order_acquire);
        if (active == nullptr) {
            fail(connection_id, correlation_id, "internal", "service loop is not running");
            return;
        }
        active->post_detach_events(connection_id);
        respond(connection_id, correlation_id, ipc::ShutdownAccepted{});
    }

    /// Serial thread: resolve one pending permission confirmation (DEC-020).
    /// The hub is mutex-guarded, so the resolution order — and with it the
    /// first-response-wins winner — is whoever the serial context lets
    /// through first. Without the async surface the request face is
    /// explicitly `unavailable` instead of silently succeeding.
    void handle_permission_respond(std::uint64_t connection_id, std::uint64_t correlation_id,
                                   ipc::RespondPermissionRequest request) {
        if (confirmation_hub == nullptr) {
            fail(connection_id, correlation_id, "unavailable",
                 "permission confirmation surface is not active");
            return;
        }
        if (!confirmation_hub->resolve(request.request_id, request.approved)) {
            fail(connection_id, correlation_id, "not_found",
                 "unknown or already decided permission request id");
            return;
        }
        ipc::PermissionResponded responded;
        responded.request_id = std::move(request.request_id);
        respond(connection_id, correlation_id, std::move(responded));
    }

    /// Serial thread: the pending-confirmation snapshot (DEC-020) — the
    /// resync face of the permission confirmation stream (DEC-012 decision
    /// 4: events are notifications, snapshots are the source of truth).
    void handle_permission_list(std::uint64_t connection_id, std::uint64_t correlation_id) {
        if (confirmation_hub == nullptr) {
            fail(connection_id, correlation_id, "unavailable",
                 "permission confirmation surface is not active");
            return;
        }
        ipc::PermissionPendingList list;
        list.pending.reserve(confirmation_hub->pending().size());
        for (const auto &pending : confirmation_hub->pending()) {
            ipc::PendingPermission entry;
            entry.request_id = pending.request_id;
            entry.capability = pending.capability;
            entry.resource = pending.resource;
            entry.task_id = pending.task_id;
            entry.timeout_ms = pending.timeout_ms;
            list.pending.push_back(std::move(entry));
        }
        respond(connection_id, correlation_id, std::move(list));
    }

    /// Product history and availability, independent of execution sessions.
    void handle_session_list(std::uint64_t connection_id, std::uint64_t correlation_id) {
        std::vector<std::pair<std::string, std::int64_t>> registered;
        {
            std::lock_guard lock(core->sessions.mutex);
            registered.reserve(core->sessions.created_at_ms.size());
            for (const auto &entry : core->sessions.created_at_ms) {
                registered.emplace_back(entry.first, entry.second);
            }
        }
        ipc::SessionList list;
        list.sessions.reserve(registered.size());
        for (auto &session : registered) {
            ipc::SessionSummary summary;
            summary.id = session.first;
            summary.created_at_ms = session.second;
            summary.state = "autonomous";
            list.sessions.push_back(std::move(summary));
        }
        respond(connection_id, correlation_id, std::move(list));
    }

    /// Opening a history does not allocate runtime resources.
    void handle_session_open(std::uint64_t connection_id, std::uint64_t correlation_id) {
        {
            std::lock_guard lock(core->sessions.mutex);
            if (core->sessions.full()) {
                fail(connection_id, correlation_id, "unavailable",
                     "会话名额已满（" + std::to_string(core->sessions.capacity - 1) +
                         "）。请删除不再需要的历史会话后重试，输入草稿已保留。");
                return;
            }
        }
        const auto history = conversation::generate_id();
        {
            std::lock_guard lock(core->sessions.mutex);
            core->sessions.created_at_ms.emplace(history, wall_now_ms());
        }
        // The registry entry is the fact; the event the notification.
        ipc::SessionUpdatedEvent event;
        event.session_id = history;
        event.state = "autonomous";
        core->events.publish_session_update(std::move(event));
        detail::persist_session_state(core);
        respond(connection_id, correlation_id, ipc::SessionOpened{history});
    }

    /// Cancel only tasks associated with this product history. The shared
    /// execution environment remains available to other histories.
    void handle_session_close(std::uint64_t connection_id, std::uint64_t correlation_id,
                              std::string session_id) {
        if (core->primary_history == session_id) {
            fail(connection_id, correlation_id, "invalid_state",
                 "the primary session cannot be closed");
            return;
        }
        {
            std::lock_guard lock(core->sessions.mutex);
            if (!core->sessions.contains(session_id)) {
                fail(connection_id, correlation_id, "not_found", "unknown session id");
                return;
            }
        }
        // Cooperative interruption for the session's own drivers: the same
        // two-step (cancel token + executor task cancel) task.cancel uses,
        // so an in-flight desktop action ends at its next observation point
        // instead of outrunning the pinned cancel.
        {
            std::vector<std::string> driver_ids;
            {
                std::lock_guard lock(core->registry.mutex);
                for (auto &[task_id, record] : core->registry.tasks) {
                    if (record.session_id == session_id && !record.driver_done) {
                        record.cancel.request_cancel();
                        driver_ids.push_back(task_id);
                    }
                }
            }
            for (const auto &task_id : driver_ids) {
                const auto cancelled = core->host.cancel_task(TaskIdentity{task_id});
                if (!cancelled.ok) {
                    fail(connection_id, correlation_id, cancelled.error.code,
                         cancelled.error.message);
                    return;
                }
            }
            {
                std::lock_guard lock(core->drivers_mutex);
                for (const std::string &task_id : driver_ids) {
                    if (auto driver = core->drivers.find(task_id);
                        driver != core->drivers.end() && driver->second.handle.valid()) {
                        core->executor.request_task_cancel(driver->second.handle);
                    }
                }
            }
        }
        {
            std::lock_guard lock(core->sessions.mutex);
            core->sessions.created_at_ms.erase(session_id);
        }
        detail::persist_session_state(core);
        HostOutcome dialog_stop{true, {}};
        // The dialog thread dies with the session (DEC-027): the log entry is
        // removed (freeing the dialog registry slot for reuse) and any
        // in-flight turn's task is cancelled so it neither lingers nor
        // publishes into a closed session — its settle path finds the log
        // gone and swallows the outcome.
        {
            std::string in_flight_turn;
            {
                // dialogs.mutex -> journal_raw_mutex keeps the canonical
                // nesting order shared with persist_session_state (see the
                // comment there); sessions.mutex was already released above.
                std::lock_guard lock(core->dialogs.mutex);
                if (const auto found = core->dialogs.sessions.find(session_id);
                    found != core->dialogs.sessions.end()) {
                    in_flight_turn = found->second.in_flight_turn_id;
                    core->dialogs.sessions.erase(found);
                }
                std::lock_guard raw_lock(core->journal_raw_mutex);
                core->journal_raw.erase(session_id);
            }
            if (!in_flight_turn.empty())
                dialog_stop = detail::cancel_dialog_driver(core, session_id, in_flight_turn);
        }
        const std::string state = "closed";
        ipc::SessionUpdatedEvent event;
        event.session_id = session_id;
        event.state = state;
        core->events.publish_session_update(std::move(event));
        if (!dialog_stop.ok) {
            fail(connection_id, correlation_id, dialog_stop.error.code, dialog_stop.error.message);
            return;
        }
        respond(connection_id, correlation_id, ipc::SessionClosed{std::move(session_id), state});
    }

    void handle_session_delete(std::uint64_t connection, std::uint64_t correlation,
                               const std::string &id) {
        {
            std::lock_guard lock(core->sessions.mutex);
            if (!core->sessions.contains(id)) {
                fail(connection, correlation, "not_found", "unknown session id");
                return;
            }
        }
        {
            std::lock_guard lock(core->dialogs.mutex);
            const auto found = core->dialogs.sessions.find(id);
            if (found != core->dialogs.sessions.end() && !found->second.in_flight_turn_id.empty()) {
                fail(connection, correlation, "invalid_state",
                     "stop active turns before deleting session");
                return;
            }
        }
        {
            std::lock_guard lock(core->registry.mutex);
            for (const auto &[task, record] : core->registry.tasks) {
                (void)task;
                if (record.session_id == id && !record.driver_done) {
                    fail(connection, correlation, "invalid_state",
                         "stop active tasks before deleting session");
                    return;
                }
            }
        }
        std::unique_lock state_lock(core->session_state_mutex);
        const bool primary = id == core->primary_history;
        // Write the intended state before mutating identities. A failed disk
        // write leaves both the runtime and the visible history untouched.
        if (!detail::persist_session_state(core, id, primary, true).ok) {
            fail(connection, correlation, "internal", "cannot persist session deletion");
            return;
        }
        if (!primary) {
            std::lock_guard lock(core->sessions.mutex);
            core->sessions.created_at_ms.erase(id);
        }
        {
            std::lock_guard lock(core->dialogs.mutex);
            core->dialogs.sessions.erase(id);
        }
        if (!primary) {
            std::lock_guard lock(core->journal_raw_mutex);
            core->journal_raw.erase(id);
        }
        ipc::SessionUpdatedEvent event;
        event.session_id = id;
        event.state = primary ? "autonomous" : "closed";
        core->events.publish_session_update(std::move(event));
        respond(connection, correlation, ipc::SessionDeleted{id});
    }

    void handle_model_list(std::uint64_t connection, std::uint64_t correlation,
                           const ipc::ListModelsRequest &request) {
        mirage::integration::ModelLayerConfig validation;
        validation.endpoint_origin = request.endpoint_origin;
        validation.api_prefix = request.api_prefix;
        validation.dialect = request.dialect;
        validation.model_selector = "catalog";
        std::string reason;
        if (!validation.valid(reason) || request.endpoint_origin.empty() ||
            (request.dialect != "openai.responses.v1" &&
             request.dialect != "openai.chat-completions.v1" &&
             request.dialect != "anthropic.messages.v1")) {
            fail(connection, correlation, "invalid_argument",
                 reason.empty() ? "invalid model catalog endpoint" : reason);
            return;
        }
        mirage::integration::ModelCatalogQuery query;
        query.request_id = std::to_string(connection) + "-" + std::to_string(correlation);
        query.endpoint_origin = request.endpoint_origin;
        query.api_prefix = request.api_prefix;
        query.dialect = request.dialect;
        query.api_key = request.api_key;
        if (!query.api_key) {
            const auto saved = persistence::decode_settings(config.model_catalog_json);
            if (saved.ok) {
                const auto profile =
                    std::find_if(saved.settings.models.begin(), saved.settings.models.end(),
                                 [&](const auto &entry) {
                                     return entry.provider_id == request.provider_id &&
                                            entry.endpoint_origin == request.endpoint_origin &&
                                            entry.api_prefix == request.api_prefix &&
                                            entry.dialect == request.dialect;
                                 });
                if (profile != saved.settings.models.end()) {
                    query.credential_ref = profile->credential_ref;
                    query.credential_env = profile->credential_env;
                    query.credential_lookup = core->model.credential_lookup;
                }
            }
            if (query.credential_ref.empty() && query.credential_env.empty()) {
                fail(connection, correlation, "invalid_argument",
                     "请先填写 API Key；未保存的地址不能使用已存 Key。");
                return;
            }
        }
        {
            std::lock_guard lock(core->drivers_mutex);
            reap_finished_drivers_locked(*core, "catalog-");
            if (std::count_if(core->drivers.begin(), core->drivers.end(), [](const auto &entry) {
                    return entry.first.starts_with("catalog-");
                }) >= 2) {
                fail(connection, correlation, "unavailable", "模型列表请求繁忙，请稍后重试。");
                return;
            }
        }
        auto settled = std::make_shared<std::atomic_bool>(false);
        auto submission = core->executor.submit_cancellable(
            [this, shared = core, connection, correlation, settled,
             query = std::move(query)](kairo::StopToken stop) {
                try {
                    const auto result = mirage::integration::fetch_model_catalog(
                        shared->executor, query, [&stop] { return stop.stop_requested(); });
                    if (stop.stop_requested())
                        return;
                    settled->store(true);
                    if (result.ok())
                        respond(connection, correlation, ipc::ModelList{result.ids});
                    else
                        fail(connection, correlation, "unavailable", result.error);
                } catch (...) {
                    if (!settled->exchange(true))
                        fail(connection, correlation, "internal", "获取模型列表时发生错误。");
                    throw;
                }
            });
        if (submission.future.wait_for(std::chrono::milliseconds{0}) == std::future_status::ready) {
            try {
                submission.future.get();
            } catch (...) {
                if (!settled->exchange(true))
                    fail(connection, correlation, "unavailable", "模型列表任务未能进入 Executor。");
            }
            return;
        }
        std::lock_guard lock(core->drivers_mutex);
        core->drivers.emplace("catalog-" + std::to_string(connection) + "-" +
                                  std::to_string(correlation),
                              std::move(submission));
    }

    // DEC-078: serial-context preference publication; finite cancellable Portal I/O.
    void handle_desktop_authorization(std::uint64_t connection, std::uint64_t correlation,
                                      const ipc::SetDesktopAuthorizationRequest *request) {
        auto *screen = core->environment ? core->environment->screen() : nullptr;
        if (!screen) {
            if (!request)
                respond(connection, correlation, ipc::DesktopAuthorizationConfiguration{});
            else
                fail(connection, correlation, "unavailable", "当前桌面没有系统授权能力。");
            return;
        }
        {
            std::lock_guard lock(core->drivers_mutex);
            reap_finished_drivers_locked(*core, "desktop-authorization-");
        }
        if (desktop_authorization_pending.load()) {
            fail(connection, correlation, "desktop_authorization_busy",
                 "桌面授权正在处理，请稍后刷新。");
            return;
        }
        if (request) {
            if (!core->settings_store ||
                (request->remember && !screen->desktop_interaction_supported())) {
                fail(connection, correlation, "unavailable",
                     "当前桌面不支持记住授权或配置无法保存。");
                return;
            }
            const auto policy = core->permission->policy();
            if (request->remember &&
                (policy.rule_for(permission::Capability::ScreenCapture) == permission::Rule::Deny ||
                 policy.rule_for(permission::Capability::InputInject) == permission::Rule::Deny)) {
                fail(connection, correlation, "permission_denied",
                     "服务读屏或输入权限被禁止，请先调整权限策略。");
                return;
            }
            persistence::LocalSettings settings;
            const auto loaded = core->settings_store->load();
            if (loaded.status == persistence::LoadStatus::Loaded) {
                const auto decoded = persistence::decode_settings(loaded.body);
                if (!decoded.ok) {
                    fail(connection, correlation, "invalid_state",
                         "现有配置无效，未更改桌面授权。");
                    return;
                }
                settings = decoded.settings;
            } else if (loaded.status != persistence::LoadStatus::Absent) {
                fail(connection, correlation, "internal", "无法读取桌面授权配置。");
                return;
            }
            settings.remember_desktop_authorization = request->remember;
            if (!core->settings_store->save(persistence::encode_settings(settings)).ok) {
                fail(connection, correlation, "internal", "无法保存桌面授权偏好。");
                return;
            }
            screen->configure_desktop_authorization(request->remember);
            if (!request->remember && resident_perception)
                resident_perception->invalidate();
        }
        const std::optional<bool> manage =
            request ? std::optional<bool>{request->remember} : std::nullopt;
        desktop_authorization_pending.store(true);
        auto settled = std::make_shared<std::atomic_bool>(false);
        auto submission = core->executor.submit_cancellable([this, shared = core, screen,
                                                             connection, correlation, manage,
                                                             settled](kairo::StopToken stop) {
            struct Pending {
                std::atomic_bool &value;
                bool finished = false;
                void finish() {
                    if (!finished) {
                        value.store(false);
                        finished = true;
                    }
                }
                ~Pending() { finish(); }
            } pending{desktop_authorization_pending};
            try {
                const desktop::CancelToken cancel([&] { return stop.stop_requested(); });
                if (manage) {
                    const auto error = screen->manage_desktop_authorization(*manage, cancel);
                    if (!error.code.empty()) {
                        settled->store(true);
                        pending.finish();
                        fail(connection, correlation, error.code, error.message);
                        return;
                    }
                }
                const auto view = screen->desktop_authorization(cancel);
                if (manage && *manage && view.remembered)
                    warm_resident_perception();
                settled->store(true);
                pending.finish();
                respond(connection, correlation,
                        ipc::DesktopAuthorizationConfiguration{view.supported, view.remember,
                                                               view.remembered, view.state,
                                                               view.error.message});
            } catch (...) {
                pending.finish();
                if (!settled->exchange(true))
                    fail(connection, correlation, "internal", "桌面授权操作发生异常，请刷新状态。");
                throw;
            }
        });
        if (submission.future.wait_for(std::chrono::milliseconds{0}) == std::future_status::ready) {
            try {
                submission.future.get();
            } catch (...) {
                desktop_authorization_pending.store(false);
                if (!settled->exchange(true))
                    fail(connection, correlation, "unavailable", "桌面授权任务未能进入 Executor。");
            }
            return;
        }
        std::lock_guard lock(core->drivers_mutex);
        core->drivers.emplace("desktop-authorization-" + std::to_string(connection) + "-" +
                                  std::to_string(correlation),
                              std::move(submission));
    }

    // DEC-066: configuration only; the active pipeline stays owned until service shutdown.
    void handle_vision(std::uint64_t connection, std::uint64_t correlation,
                       const ipc::SetVisionRequest *request) {
        persistence::LocalSettings settings;
        const bool motion_supported =
            integration::PpOcrPipeline::supported() && config.perception_async_recognition;
        if (request && request->temporal_motion.value_or(false) && !motion_supported) {
            fail(connection, correlation, "unavailable", "当前运行模式暂不支持开启累计运动选帧。");
            return;
        }
        if (request && request->ocr_manifest && config.managed_vision_resources) {
            fail(connection, correlation, "invalid_argument", "本地视觉资源由 Mirage 自动管理。");
            return;
        }
        if (request && request->ocr_manifest &&
            !persistence::valid_ocr_manifest_path(*request->ocr_manifest)) {
            fail(connection, correlation, "invalid_argument",
                 "OCR manifest must be an absolute bounded path or empty");
            return;
        }
        if (request && !core->settings_store) {
            fail(connection, correlation, "unavailable", "vision settings storage is unavailable");
            return;
        }
        if (core->settings_store) {
            const auto loaded = core->settings_store->load();
            if (loaded.status == persistence::LoadStatus::Loaded) {
                const auto decoded = persistence::decode_settings(loaded.body);
                if (!decoded.ok) {
                    fail(connection, correlation, "invalid_state", "existing settings are invalid");
                    return;
                }
                settings = decoded.settings;
            } else if (loaded.status != persistence::LoadStatus::Absent) {
                fail(connection, correlation, "internal", "cannot read vision settings");
                return;
            }
        }
        if (request) {
            const bool motion = request->temporal_motion.value_or(
                settings.vision ? settings.vision->temporal_motion
                                : config.perception_temporal_motion);
            const auto path = request->ocr_manifest.value_or(
                settings.vision ? settings.vision->ocr_manifest : config.ocr_manifest.string());
            settings.vision = persistence::VisionSettings{path, motion};
            const auto saved = core->settings_store->save(persistence::encode_settings(settings));
            if (!saved.ok) {
                fail(connection, correlation, "internal", "cannot save vision settings");
                return;
            }
        }
        const auto active = config.ocr_manifest.string();
        const auto path = settings.vision && !config.managed_vision_resources
                              ? settings.vision->ocr_manifest
                              : active;
        const bool motion =
            settings.vision ? settings.vision->temporal_motion : config.perception_temporal_motion;
        respond(
            connection, correlation,
            ipc::VisionConfiguration{
                path, active, integration::PpOcrPipeline::supported(),
                core->ocr_pipeline && core->ocr_pipeline->running(),
                path != active || (motion_supported && motion != config.perception_temporal_motion),
                motion, config.perception_temporal_motion, motion_supported});
    }

    void handle_model_get(std::uint64_t connection, std::uint64_t correlation,
                          std::string warning = {}) {
        persistence::LocalSettings document;
        const auto &m = core->model;
        document.model =
            persistence::ModelSettings{m.enabled,
                                       m.dialect,
                                       m.display_name,
                                       m.endpoint_origin,
                                       m.api_prefix,
                                       m.model_selector,
                                       m.credential_env,
                                       m.context_window_tokens,
                                       m.supports_reasoning,
                                       m.credential_ref,
                                       !m.credential_ref.empty() || !m.credential_env.empty()};
        document.model->supports_images = m.supports_images;
        const auto catalog = persistence::decode_settings(config.model_catalog_json);
        if (catalog.ok)
            document.models = catalog.settings.models;
        document.models_present = true;
        for (const auto &profile : document.models)
            if (profile.display_name == document.model->display_name) {
                document.model->provider_id = profile.provider_id;
                document.model->provider_name = profile.provider_name;
            }
        for (auto &profile : document.models)
            profile.api_key_configured =
                !profile.credential_ref.empty() || !profile.credential_env.empty();
        auto project_options = [](auto &model) {
            model.reasoning_options.clear();
            for (const auto &option : mirage::integration::reasoning_options(
                     model.dialect, model.model_selector, model.supports_reasoning))
                model.reasoning_options.push_back(option.value);
        };
        project_options(*document.model);
        for (auto &model : document.models)
            project_options(model);
        respond(
            connection, correlation,
            ipc::ModelConfiguration{persistence::encode_settings(document), std::move(warning)});
    }

    void handle_model_set(std::uint64_t connection, std::uint64_t correlation,
                          const ipc::SetModelRequest &request) {
        if (core->workflow_recovery_bound) {
            fail(connection, correlation, "invalid_state",
                 "workflow recovery has bound this model; restart service before changing model");
            return;
        }
        auto decoded = persistence::decode_settings(request.settings_json);
        if (decoded.ok) {
            if (decoded.settings.model)
                decoded.settings.model->reasoning_options.clear();
            for (auto &model : decoded.settings.models)
                model.reasoning_options.clear();
        }
        if (!decoded.ok || !decoded.settings.model || !decoded.settings.socket_path.empty() ||
            !decoded.settings.read_roots.empty() || !decoded.settings.permission_rules.empty() ||
            decoded.settings.confirmation || decoded.settings.runtime || decoded.settings.vision) {
            fail(connection, correlation, "invalid_argument",
                 "model.set requires only a valid model block");
            return;
        }
        {
            std::lock_guard lock(core->dialogs.mutex);
            for (const auto &[id, log] : core->dialogs.sessions) {
                (void)id;
                if (!log.in_flight_turn_id.empty()) {
                    fail(connection, correlation, "invalid_state",
                         "stop active turns before changing model");
                    return;
                }
            }
        }
        if (request.api_key && !core->settings_store) {
            fail(connection, correlation, "unavailable", "model settings storage is unavailable");
            return;
        }
        auto &m = *decoded.settings.model;
        if (!request.api_key && m.credential_ref.empty() &&
            m.display_name == core->model.display_name && !core->model.credential_ref.empty()) {
            m.credential_ref = core->model.credential_ref;
            m.credential_env.clear();
        }
        const auto previous_catalog = persistence::decode_settings(config.model_catalog_json);
        const auto old_reference = m.credential_ref;
        if (request.api_key && !config.credential_write) {
            fail(connection, correlation, "unavailable",
                 "system credential storage is unavailable");
            return;
        }
        if (request.api_key) {
            m.credential_ref =
                request.api_key->empty() ? "" : mira::ModelProfileId::generate().to_string();
            m.credential_env.clear();
        }
        m.api_key_configured = !m.credential_ref.empty() || !m.credential_env.empty();
        for (auto &profile : decoded.settings.models)
            if (profile.display_name == m.display_name)
                profile = m;
            else if (!m.provider_id.empty() && profile.provider_id == m.provider_id) {
                profile.provider_name = m.provider_name;
                profile.endpoint_origin = m.endpoint_origin;
                profile.api_prefix = m.api_prefix;
                profile.dialect = m.dialect;
                profile.credential_ref = m.credential_ref;
                profile.credential_env = m.credential_env;
                profile.api_key_configured = m.api_key_configured;
            }
        auto next_config = core->model;
        next_config.enabled = m.enabled;
        next_config.supports_reasoning = m.supports_reasoning;
        next_config.supports_images = m.supports_images;
        next_config.dialect = m.dialect.empty() ? "openai.responses.v1" : m.dialect;
        next_config.display_name = m.display_name;
        next_config.endpoint_origin = m.endpoint_origin;
        next_config.api_prefix = m.api_prefix;
        next_config.model_selector = m.model_selector;
        next_config.credential_env = m.credential_env;
        next_config.credential_ref = m.credential_ref;
        next_config.context_window_tokens = m.context_window_tokens;
        std::string reason;
        if (!next_config.valid(reason) || (m.enabled && m.endpoint_origin.empty())) {
            fail(connection, correlation, "invalid_argument",
                 reason.empty() ? "endpoint is required" : reason);
            return;
        }
        std::unique_ptr<mirage::integration::ModelLayer> next;
        if (m.enabled) {
            try {
                next = std::make_unique<mirage::integration::ModelLayer>(
                    core->executor, next_config, config.model_provider_override.get(),
                    harness_desktop_context());
            } catch (...) {
                fail(connection, correlation, "internal", "cannot assemble model layer");
                return;
            }
            if (!next->running()) {
                fail(connection, correlation, "unavailable", "cannot start model layer");
                return;
            }
        }
        persistence::LocalSettings saved;
        if (core->settings_store) {
            const auto loaded = core->settings_store->load();
            if (loaded.status == persistence::LoadStatus::Loaded) {
                const auto old = persistence::decode_settings(loaded.body);
                if (!old.ok) {
                    fail(connection, correlation, "invalid_state", "existing settings are invalid");
                    return;
                }
                saved = old.settings;
            } else if (loaded.status != persistence::LoadStatus::Absent) {
                fail(connection, correlation, "internal", "cannot read existing settings");
                return;
            }
            saved.model = m;
            if (decoded.settings.models_present || !decoded.settings.models.empty()) {
                saved.models = decoded.settings.models;
                saved.models_present = true;
            }
            for (auto &profile : saved.models)
                if (profile.display_name == m.display_name)
                    profile = m;
            if (request.api_key && !request.api_key->empty()) {
                const auto stored = config.credential_write(m.credential_ref, *request.api_key);
                if (!stored.ok) {
                    fail(connection, correlation, "unavailable", stored.error);
                    return;
                }
            }
            const auto written = core->settings_store->save(persistence::encode_settings(saved));
            if (!written.ok) {
                std::string error = written.error;
                if (request.api_key && !request.api_key->empty() &&
                    !config.credential_write(m.credential_ref, "").ok)
                    error += "; cannot remove unused credential";
                fail(connection, correlation, "internal", error);
                return;
            }
        }
        const bool dispatch_clean = detail::stop_follow_ups(*core);
        core->model_layer = std::move(next);
        core->model = next_config;
        core->model_available.store(m.enabled);
        config.model = next_config;
        if (core->settings_store)
            config.model_catalog_json = persistence::encode_settings(saved);
        else if (decoded.settings.models_present || !decoded.settings.models.empty())
            config.model_catalog_json = persistence::encode_settings(decoded.settings);
        std::string warning;
        if (!dispatch_clean || !detail::start_follow_ups(core, config.session_state_directory))
            warning = "跟进服务不可用，请检查本地档案和承诺记录";
        if (request.api_key && !old_reference.empty() && old_reference != m.credential_ref) {
            const bool retained =
                std::any_of(saved.models.begin(), saved.models.end(), [&](const auto &profile) {
                    return profile.credential_ref == old_reference;
                });
            if (!retained && !config.credential_write(old_reference, "").ok)
                warning =
                    "配置已保存；旧 API Key 清理失败，可在系统钥匙环中移除未使用的 Mirage 凭据。";
        }
        // DEC-042: deleting a provider also releases keys that no remaining
        // provider/model or active configuration references, after persistence.
        if (previous_catalog.ok && config.credential_write) {
            std::vector<std::string> cleaned;
            for (const auto &profile : previous_catalog.settings.models) {
                const auto &reference = profile.credential_ref;
                if (reference.empty() || reference == old_reference ||
                    reference == m.credential_ref ||
                    std::find(cleaned.begin(), cleaned.end(), reference) != cleaned.end())
                    continue;
                const bool retained =
                    std::any_of(saved.models.begin(), saved.models.end(), [&](const auto &entry) {
                        return entry.credential_ref == reference;
                    });
                if (!retained) {
                    cleaned.push_back(reference);
                    if (!config.credential_write(reference, "").ok)
                        warning = "配置已保存；已删除服务的API Key清理失败";
                }
            }
        }
        handle_model_get(connection, correlation, std::move(warning));
    }

    // Admission and removal are serialized on the service loop. Never recreate a
    // task to resolve a receipt, even after model settings or permissions change.
    bool reply_to_submission(std::uint64_t connection_id, std::uint64_t correlation_id,
                             const std::string &session, const std::string &message,
                             const ipc::SessionChatRequest *retry) {
        ipc::DialogTurnAccepted receipt;
        using Conversation = mira::ManagedConversation;
        std::optional<Conversation::TurnContent> replay;
        if (retry)
            replay = Conversation::TurnContent{retry->text, retry->access, retry->reasoning,
                                               retry->replace_turn_id};
        std::optional<mira::ErrorCode> error;
        {
            std::lock_guard sessions_lock(core->sessions.mutex);
            if (!core->sessions.contains(session))
                return false;
            std::lock_guard dialogs_lock(core->dialogs.mutex);
            const auto log = core->dialogs.sessions.find(session);
            if (log == core->dialogs.sessions.end())
                return false;
            const auto &turns = log->second.turns;
            const auto resolved =
                Conversation::resolve_turn(message, replay, turns.size(), [&](std::size_t i) {
                    const auto &turn = turns[i];
                    const auto &submission = turn.submission;
                    return Conversation::RetainedInput{submission.message_id,
                                                       {turn.user_text, submission.access,
                                                        submission.reasoning,
                                                        submission.replaces_turn_id}};
                });
            if (!resolved) {
                error = resolved.error().code;
            } else if (resolved.value()) {
                const auto &turn = turns[*resolved.value()];
                receipt = {turn.turn_id, turn.submission.replaces_turn_id};
            } else {
                return false;
            }
        }
        if (error == mira::ErrorCode::AlreadyExists)
            fail(connection_id, correlation_id, "invalid_argument",
                 "chat message identity conflict");
        else if (error)
            fail(connection_id, correlation_id, "unavailable", "chat receipt lookup failed");
        else
            respond(connection_id, correlation_id, std::move(receipt));
        return true;
    }

    /// Serial thread: accept one dialog turn (DEC-027, M5-06; DEC-025
    /// backlog item 3). The model inference is a bounded long-running work
    /// unit, so the handler only validates, registers the pending turn and
    /// submits a cancellable executor task — the ack carries the turn id,
    /// and the settled reply/error rides session.chat_updated +
    /// session.chat.history. One turn per session at a time; the task
    /// settles through the model layer's own deadlines and cancellation.
    void handle_session_chat(std::uint64_t connection_id, std::uint64_t correlation_id,
                             ipc::SessionChatRequest request) {
        if (reply_to_submission(connection_id, correlation_id, request.session_id,
                                request.message_id, &request))
            return;
        { // Consume finished task outcomes before reusing bounded driver slots.
            std::lock_guard lock(core->drivers_mutex);
            reap_finished_drivers_locked(*core, "dialog-", "mirage-service: model driver failed");
        }
        if (core->model_layer == nullptr || !core->model_layer->running()) {
            fail(connection_id, correlation_id, "unavailable", "model layer is not configured");
            return;
        }
        const auto recovery = detail::refresh_workflow_recovery(*core);
        if (!recovery.ok || !core->recovering_workflow_run.empty()) {
            fail(connection_id, correlation_id, "unavailable",
                 "workflow recovery is still settling");
            return;
        }
        const auto options = mirage::integration::reasoning_options(
            core->model.dialect, core->model.model_selector, core->model.supports_reasoning);
        if (!conversation::valid_access(request.access) ||
            std::none_of(options.begin(), options.end(),
                         [&](const auto &entry) { return entry.value == request.reasoning; })) {
            fail(connection_id, correlation_id, "invalid_argument",
                 "selected thinking option is not supported by this model");
            return;
        }
        const auto access = request.access == "default"     ? integration::DesktopAccess::Full
                            : request.access == "read_only" ? integration::DesktopAccess::ReadOnly
                                                            : integration::DesktopAccess::Denied;
        const bool desktop = access != integration::DesktopAccess::Denied;
        std::string turn_id;
        auto pet_feed = std::make_shared<detail::PetTextFeed>();
        std::string host_session_id;
        std::uint64_t sequence = 0;
        std::optional<detail::SessionDialogLog> previous_log;
        std::optional<detail::DialogTurnRecord> evicted;
        // DEC-039/161: no competing snapshot may observe provisional admission.
        std::unique_lock state_lock(core->session_state_mutex);
        {
            std::lock_guard lock(core->dialogs.mutex);
            for (const auto &[id, log] : core->dialogs.sessions) {
                (void)id;
                if (log.in_flight_turn_id.empty())
                    continue;
                const auto active =
                    std::find_if(log.turns.begin(), log.turns.end(), [&log](const auto &turn) {
                        return turn.turn_id == log.in_flight_turn_id;
                    });
                if (desktop ||
                    (active != log.turns.end() && active->submission.access != "chat_only")) {
                    fail(connection_id, correlation_id, "invalid_state",
                         "another model turn is active");
                    return;
                }
            }
        }
        {
            std::lock_guard lock(core->sessions.mutex);
            if (!core->sessions.contains(request.session_id)) {
                fail(connection_id, correlation_id, "not_found", "unknown session id");
                return;
            }
        }
        {
            std::lock_guard lock(core->dialogs.mutex);
            auto found = core->dialogs.sessions.find(request.session_id);
            if (found == core->dialogs.sessions.end()) {
                // Lazy first-turn creation (the session itself is known — the
                // session registry check above passed); the dialog registry
                // is capacity-bounded alongside it.
                if (core->dialogs.full()) {
                    fail(connection_id, correlation_id, "unavailable",
                         "dialog registry capacity exhausted (" +
                             std::to_string(core->dialogs.capacity) + ")");
                    return;
                }
                found =
                    core->dialogs.sessions.emplace(request.session_id, detail::SessionDialogLog{})
                        .first;
            }
            auto &log = found->second;
            (void)found;
            if (!log.in_flight_turn_id.empty()) {
                fail(connection_id, correlation_id, "invalid_state",
                     "a dialog turn is already in flight for this session");
                return;
            }
            if (!request.replace_turn_id.empty()) {
                if (log.turns.empty() || log.turns.back().turn_id != request.replace_turn_id ||
                    log.turns.back().status == "pending") {
                    fail(connection_id, correlation_id, "invalid_state",
                         "only the latest settled turn can be replaced");
                    return;
                }
                previous_log = log;
            }
            const auto hosted = core->host.submit_task(request.text);
            if (!hosted.ok) {
                fail(connection_id, correlation_id, hosted.error.code, hosted.error.message);
                return;
            }
            host_session_id = hosted.execution_session.id;
            if (previous_log)
                log.turns.pop_back();
            else if (log.turns.size() >= log.max_turns) {
                evicted = std::move(log.turns.front());
                log.turns.erase(log.turns.begin());
            }
            detail::DialogTurnRecord record;
            record.pet_text_feed = pet_feed;
            record.submission = {request.message_id, request.access, request.reasoning,
                                 request.replace_turn_id};
            record.turn_id = hosted.task.id; // One Mira root task per admitted input.
            record.status = "pending";
            record.user_text = request.text;
            record.sequence = log.next_sequence++;
            if (previous_log) {
                log.context_usage.reset();
                log.context_usage_sequence = record.sequence;
            }
            record.recorded_at_ms = wall_now_ms();
            log.in_flight_turn_id = record.turn_id;
            log.turns.push_back(record);
            turn_id = record.turn_id;
            sequence = record.sequence;
        }
        // Bounded worker: the pinned model stack enforces its own transport
        // deadlines; the executor stop token ends the wait on teardown.
        const std::string session_id = request.session_id;
        auto history = snapshot_dialog_history(core, session_id);
        const auto stage = [&](mira::ManagedConversation::TurnPermit permit) {
            auto dialog_submission = core->executor.submit_cancellable(
                [core = core, permit = std::move(permit), session_id, turn_id,
                 history = std::move(history), pet_feed, text = request.text, access,
                 host_session_id, reasoning = request.reasoning,
                 raw = this](kairo::StopToken stop) {
                    auto intake = mira::make_control_context();
                    intake.cancellation_requested = [stop] { return stop.stop_requested(); };
                    if (!permit(intake)) {
                        if (stop.stop_requested()) {
                            (void)core->executor
                                .submit_on(core->serial,
                                           [core, turn_id] {
                                               return core->host.cancel_task(TaskIdentity{turn_id});
                                           })
                                .get();
                            integration::DialogCompletion cancelled;
                            cancelled.cancelled = true;
                            settle_dialog_turn(core, session_id, turn_id, cancelled);
                            raw->refresh_pet_from_dialog();
                        }
                        return;
                    }
                    try {
                        run_dialog_turn(
                            core, session_id, turn_id, history, text, stop, access, reasoning,
                            host_session_id, [raw] { raw->refresh_pet_from_dialog(); }, pet_feed,
                            [raw](const auto &experience, const auto &step) {
                                raw->learn_agent_task(experience, step);
                            });
                    } catch (...) {
                        mirage::integration::DialogCompletion failed;
                        failed.failed = true;
                        failed.error = "model task failed unexpectedly";
                        (void)core->executor
                            .submit_on(core->serial,
                                       [core, turn_id] {
                                           return core->host.complete_task(
                                               TaskIdentity{turn_id}, false,
                                               "Agent driver exception");
                                       })
                            .get();
                        settle_dialog_turn(core, session_id, turn_id, failed);
                        raw->refresh_pet_from_dialog();
                        throw; // Executor failure remains observable.
                    }
                });
            if (dialog_submission.future.wait_for(std::chrono::milliseconds{0}) ==
                std::future_status::ready) {
                dialog_submission.future.get();
                return false;
            }
            std::lock_guard lock(core->drivers_mutex);
            return core->drivers.try_emplace("dialog-" + turn_id, std::move(dialog_submission))
                .second;
        };
        const auto persist = [&] {
            using Storage = mira::ManagedConversation::TurnPersistence;
            const auto saved = detail::persist_session_state(core, {}, false, true, session_id);
            if (saved.ok) {
                // The admitted driver is gated until acknowledge. Only the
                // default history driver borrows this owner.
                if (session_id == core->primary_history && !core->follow_ups &&
                    !detail::start_follow_ups(core, config.session_state_directory))
                    std::cerr << "mirage-service: follow-up dispatch unavailable\n";
                return Storage::Accepted;
            }
            return saved.durability_uncertain ? Storage::Uncertain : Storage::NotWritten;
        };
        const auto acknowledge = [&] {
            state_lock.unlock();
            // The pending notification leaves before the acknowledgement so a
            // subscriber never observes the ack for a turn whose creation event
            // is still queued (DEC-012 decision 3 ordering precedent).
            ipc::ChatTurnUpdatedEvent pending;
            pending.session_id = request.session_id;
            pending.turn_id = turn_id;
            pending.status = "pending";
            pending.user_text = request.text;
            pending.sequence = sequence;
            pending.replaces_turn_id = request.replace_turn_id;
            core->events.publish_chat_turn(std::move(pending));
            ipc::DialogTurnAccepted accepted;
            accepted.turn_id = turn_id;
            accepted.replaces_turn_id = request.replace_turn_id;
            respond(connection_id, correlation_id, std::move(accepted));
        };
        const auto admission = mira::ManagedConversation::admit_turn(stage, persist, acknowledge);
        if (admission)
            return;
        const bool uncertain = admission.error().code == mira::ErrorCode::ExecutionUncertain;
        if (!uncertain) {
            std::lock_guard lock(core->dialogs.mutex);
            auto &log = core->dialogs.sessions.at(session_id);
            if (previous_log)
                log = std::move(*previous_log);
            else {
                log.turns.pop_back();
                if (evicted)
                    log.turns.insert(log.turns.begin(), std::move(*evicted));
                log.next_sequence = sequence;
                log.in_flight_turn_id.clear();
            }
        }
        if (state_lock.owns_lock())
            state_lock.unlock();
        (void)core->host.complete_task(TaskIdentity{turn_id}, false, "Dialog admission failed");
        if (uncertain) {
            // A stored receipt must remain queryable. Settle without tool execution.
            mirage::integration::DialogCompletion failure;
            failure.failed = true;
            failure.error = admission.error().safe_message;
            settle_dialog_turn(core, session_id, turn_id, failure);
        }
        fail(connection_id, correlation_id, "unavailable", admission.error().safe_message);
    }

    /// Serial thread: one session's dialog thread snapshot (DEC-027) — the
    /// resync face of the session.chat_updated stream.
    void handle_session_chat_history(std::uint64_t connection_id, std::uint64_t correlation_id,
                                     ipc::ChatHistoryRequest request) {
        {
            std::lock_guard lock(core->sessions.mutex);
            if (!core->sessions.contains(request.session_id)) {
                fail(connection_id, correlation_id, "not_found", "unknown session id");
                return;
            }
        }
        const std::size_t requested =
            request.limit ? static_cast<std::size_t>(*request.limit) : kDefaultHistoryLimit;
        ipc::DialogHistory history;
        history.session_id = request.session_id;
        {
            std::lock_guard lock(core->dialogs.mutex);
            const auto found = core->dialogs.sessions.find(request.session_id);
            if (found == core->dialogs.sessions.end()) {
                respond(connection_id, correlation_id, std::move(history));
                return;
            }
            auto &log = found->second;
            history.context_usage = log.context_usage;
            history.context_usage_sequence = log.context_usage_sequence;
            const std::size_t count = std::min(requested, log.turns.size());
            history.turns.reserve(count);
            auto encoded_size = [correlation_id](const ipc::DialogHistory &snapshot) {
                ipc::Response response;
                response.ok = true;
                response.id = correlation_id;
                response.payload = snapshot;
                return ipc::encode_response(response).size();
            };
            const auto envelope_bytes = encoded_size(history);
            std::size_t wire_bytes = envelope_bytes;
            for (std::size_t index = log.turns.size(); index > log.turns.size() - count; --index) {
                const detail::DialogTurnRecord &record = log.turns[index - 1];
                ipc::DialogTurnEntry entry;
                project_dialog_turn(record, entry);
                entry.recorded_at_ms = record.recorded_at_ms;
                ipc::DialogHistory sample;
                sample.session_id = history.session_id;
                sample.context_usage = history.context_usage;
                sample.context_usage_sequence = history.context_usage_sequence;
                sample.turns.push_back(entry);
                const auto entry_bytes =
                    encoded_size(sample) - envelope_bytes + (history.turns.empty() ? 0 : 1);
                if (wire_bytes + entry_bytes > ipc::kMaxFrameBytes) {
                    if (history.turns.empty()) {
                        fail(connection_id, correlation_id, "unavailable",
                             "latest chat turn exceeds IPC response budget");
                        return;
                    }
                    break;
                }
                wire_bytes += entry_bytes;
                history.turns.push_back(std::move(entry));
            }
            std::reverse(history.turns.begin(), history.turns.end());
            history.truncated = log.turns.size() > history.turns.size() ||
                                log.total_recorded > history.turns.size();
        }
        respond(connection_id, correlation_id, std::move(history));
    }

    /// Serial thread: the live desktop permission policy (M5-07, DEC-010) —
    /// the full DEC-010 rule set projected from the controller plus the
    /// read-roots resource scope mirror. Always served.
    void handle_policy_get(std::uint64_t connection_id, std::uint64_t correlation_id) {
        ipc::PolicyView view;
        const permission::PermissionPolicy policy = core->permission->policy();
        project_permission_rules(policy, view.rules);
        view.read_roots = core->read_roots;
        respond(connection_id, correlation_id, std::move(view));
    }

    /// Serial thread: apply a new rule set (M5-07, DEC-010) and persist the
    /// merged settings document (DEC-011 Desktop Permissions entry). Rules
    /// take effect immediately (the controller is shared with every task
    /// driver and the atom toolset gate); read roots take effect for the
    /// bound provider at the next start and are persisted as scope state.
    void handle_policy_set(std::uint64_t connection_id, std::uint64_t correlation_id,
                           ipc::SetPolicyRequest request) {
        // Validate coverage before touching anything: the wire face carries
        // the full DEC-010 set (strict decode above already validated the
        // vocabulary).
        permission::PermissionPolicy policy;
        bool coverage_ok = true;
        for (std::size_t index = 0;
             index < static_cast<std::size_t>(permission::Capability::NotificationPost) + 1 &&
             coverage_ok;
             ++index) {
            const auto capability = static_cast<permission::Capability>(index);
            const auto found = request.rules.find(permission::capability_name(capability));
            if (found == request.rules.end()) {
                coverage_ok = false;
                break;
            }
            const auto rule = permission::rule_from_name(found->second);
            if (!rule) {
                coverage_ok = false;
                break;
            }
            policy.rules[index] = *rule;
        }
        if (!coverage_ok) {
            fail(connection_id, correlation_id, "invalid_argument",
                 "policy.set 'rules' must cover every DEC-010 capability");
            return;
        }
        if (request.read_roots.size() > kMaxPolicyReadRoots) {
            fail(connection_id, correlation_id, "invalid_argument",
                 "policy.set 'read_roots' exceeds " + std::to_string(kMaxPolicyReadRoots) +
                     " entries");
            return;
        }

        // Live effect first: the controller is shared with every task driver
        // and the atom toolset gate, so the new rules govern the next
        // authorize() call.
        core->actions->invalidate_authority();
        core->permission->set_policy(std::move(policy));
        queue_resident_refresh();
        if (request.has_read_roots) {
            core->read_roots = request.read_roots;
        }

        // Persistence (DEC-011 Desktop Permissions entry): read-modify-write
        // the settings document, preserving the members this face does not
        // own (socket, confirmation). A corrupt or unreadable existing
        // document refuses the write instead of overwriting user state
        // (DEC-011's fail-closed posture for user-authoritative input).
        if (core->settings_store == nullptr) {
            // Write-back disabled (tests): the live effect above still holds.
            ipc::PolicyView view;
            const permission::PermissionPolicy applied = core->permission->policy();
            project_permission_rules(applied, view.rules);
            view.read_roots = core->read_roots;
            respond(connection_id, correlation_id, std::move(view));
            return;
        }
        std::string persist_error;
        if (!persist_policy_document(core, core->read_roots, &persist_error)) {
            fail(connection_id, correlation_id, "internal",
                 "policy persistence failed: " + persist_error);
            return;
        }
        ipc::PolicyView view;
        const permission::PermissionPolicy applied = core->permission->policy();
        project_permission_rules(applied, view.rules);
        view.read_roots = core->read_roots;
        respond(connection_id, correlation_id, std::move(view));
    }

    /// Read-modify-write of the settings document (DEC-011): carries the new
    /// rule set and read roots, preserves every other member. Returns false
    /// with a stable reason when the existing document cannot be trusted.
    static bool persist_policy_document(const std::shared_ptr<detail::ServiceCore> &core,
                                        const std::vector<std::string> &read_roots,
                                        std::string *error) {
        persistence::LocalSettings document;
        if (const auto loaded = core->settings_store->load();
            loaded.status == persistence::LoadStatus::Loaded) {
            const auto decoded = persistence::decode_settings(loaded.body);
            if (!decoded.ok) {
                *error = "existing settings document is invalid: " + decoded.error;
                return false;
            }
            document = decoded.settings;
        } else if (loaded.status == persistence::LoadStatus::IoError) {
            // Absent is fine (defaults); a real read failure refuses.
            *error = "existing settings document cannot be read: " + loaded.error;
            return false;
        }
        document.permission_rules.clear();
        const permission::PermissionPolicy applied = core->permission->policy();
        project_permission_rules(applied, document.permission_rules);
        document.read_roots = read_roots;
        const auto saved = core->settings_store->save(persistence::encode_settings(document));
        if (!saved.ok) {
            *error = saved.error;
            return false;
        }
        return true;
    }

    /// Serial thread: one session's conversation history (DEC-021) — the
    /// resync face of the session.message stream, rebuilt from the journal
    /// through the pinned conversation projection.
    void handle_session_history(std::uint64_t connection_id, std::uint64_t correlation_id,
                                ipc::SessionHistoryRequest request) {
        {
            std::lock_guard lock(core->sessions.mutex);
            if (!core->sessions.contains(request.session_id)) {
                fail(connection_id, correlation_id, "not_found", "unknown session id");
                return;
            }
        }
        const std::size_t requested =
            request.limit ? static_cast<std::size_t>(*request.limit) : kDefaultHistoryLimit;
        const std::size_t limit = std::clamp<std::size_t>(requested, 1, core->max_history_entries);
        const auto history = core->journal->history(request.session_id, limit);
        if (!history.ok) {
            fail(connection_id, correlation_id, "internal", history.error);
            return;
        }
        ipc::SessionHistory response;
        response.session_id = std::move(request.session_id);
        response.truncated = history.truncated;
        response.entries.reserve(history.entries.size());
        for (const auto &entry : history.entries) {
            ipc::SessionHistoryEntry item;
            item.kind = entry.kind;
            item.text = entry.text;
            item.sequence = entry.sequence;
            item.recorded_at_ms = entry.recorded_at_ms;
            response.entries.push_back(std::move(item));
        }
        respond(connection_id, correlation_id, std::move(response));
    }

    // --- workflow face (DEC-023) -------------------------------------------

    /// Serial thread: the workflow catalog snapshot (DEC-023) — the resync
    /// face of the product catalog. Identity and validation are registry
    /// state written by save/publish; the pinned library stays the
    /// execution-side authority.
    void handle_workflow_list(std::uint64_t connection_id, std::uint64_t correlation_id) {
        if (!workflow_catalog_available(connection_id, correlation_id))
            return;
        std::map<std::string, WorkflowCatalogEntry> entries;
        {
            std::lock_guard lock(core->workflows.mutex);
            entries = core->workflows.workflows;
        }
        ipc::WorkflowList list;
        list.workflows.reserve(entries.size());
        for (auto &[workflow_id, entry] : entries) {
            ipc::WorkflowSummary summary;
            summary.workflow_id = workflow_id;
            summary.name = entry.name;
            summary.head_digest = entry.head_digest;
            summary.validation = entry.validation;
            summary.runnable = entry.runnable;
            summary.updated_at_ms = entry.updated_at_ms;
            list.workflows.push_back(std::move(summary));
        }
        respond(connection_id, correlation_id, std::move(list));
    }

    /// DEC-151: the serial owner validates/stores drafts without modifying the
    /// runnable library. File failure leaves the previous catalog/calls intact.
    std::unique_ptr<persistence::WorkflowCatalogStore> workflow_store;
    std::map<std::string, std::set<std::string>> workflow_committed;
    bool workflow_catalog_healthy = true; // serial owner, startup precedes listener
    bool workflow_catalog_available(std::uint64_t connection, std::uint64_t correlation) {
        if (workflow_catalog_healthy)
            return true;
        fail(connection, correlation, "unavailable",
             "workflow catalog activation failed; restart service");
        return false;
    }
    persistence::WorkflowCatalog workflow_catalog_snapshot() {
        persistence::WorkflowCatalog result;
        std::lock_guard lock(core->workflows.mutex);
        for (const auto &[id, entry] : core->workflows.workflows)
            result[id] = {entry.definition_json,  entry.head_digest, entry.published_json,
                          entry.published_digest, entry.runnable,    entry.callable,
                          entry.updated_at_ms};
        return result;
    }
    static std::map<std::string, WorkflowCatalogEntry>
    workflow_catalog_projection(const persistence::WorkflowCatalog &records) {
        std::map<std::string, WorkflowCatalogEntry> result;
        for (const auto &[id, record] : records) {
            const auto document = integration::read_workflow_document(record.head_json);
            WorkflowCatalogEntry entry;
            entry.name = document.document.name;
            entry.head_digest = record.head_digest;
            entry.definition_json = record.head_json;
            entry.runnable = record.head_published;
            entry.validation = record.head_published ? "dry_run_passed" : "not_validated";
            entry.published_json = record.published_json;
            entry.published_digest = record.published_digest;
            entry.callable = record.callable;
            entry.updated_at_ms = record.updated_at_ms;
            result.emplace(id, std::move(entry));
        }
        return result;
    }
    HostOutcome commit_workflow_catalog_records(const persistence::WorkflowCatalog &records,
                                                const std::string &remove) {
        // Build the visible projection before durable commit; swapping it cannot allocate.
        auto projection = workflow_catalog_projection(records);
        auto committed = workflow_committed;
        std::erase_if(committed, [&](const auto &entry) { return !records.contains(entry.first); });
        for (const auto &[id, record] : records)
            if (!record.published_digest.empty())
                committed[id].insert(record.published_digest);
        std::size_t versions = 0;
        for (const auto &[id, hashes] : committed) {
            (void)id;
            versions += hashes.size();
        }
        if (versions > 1024) {
            core->host.discard_workflow_publication();
            return {false, {"unavailable", "committed workflow version capacity exhausted"}};
        }
        persistence::SaveResult stored{true, {}};
        if (workflow_store)
            stored = workflow_store->save(records);
        else {
            const auto checked = persistence::decode_workflow_catalog(
                persistence::encode_workflow_catalog(records), core->workflows.capacity);
            stored = {checked.ok, checked.error};
        }
        if (!stored.ok) {
            core->host.discard_workflow_publication();
            return {false, {"io_error", stored.error}};
        }
        const auto activated = remove.empty() ? core->host.activate_workflow_publication()
                                              : core->host.remove_workflow_call(remove);
        if (!activated.ok) {
            core->host.discard_workflow_publication();
            workflow_catalog_healthy = false;
            return {false, {"unavailable", "workflow catalog activation failed; restart service"}};
        }
        std::lock_guard lock(core->workflows.mutex);
        core->workflows.workflows.swap(projection);
        workflow_committed.swap(committed);
        return {true, {}};
    }
    bool commit_workflow_catalog(std::uint64_t connection, std::uint64_t correlation,
                                 const persistence::WorkflowCatalog &records,
                                 const std::string &remove = {}) {
        const auto result = commit_workflow_catalog_records(records, remove);
        if (!result.ok)
            fail(connection, correlation, result.error.code, result.error.message);
        return result.ok;
    }

    // DEC-156: one scoped metadata record per settled turn, independently
    // of the optional catalog draft. Never overwrite a user's draft or publish a tool.
    void learn_agent_task(integration::AgentTaskExperience experience,
                          const std::optional<integration::AgentApplicationExperience> &step) {
        bool eligible = false;
        {
            std::lock_guard lock(core->dialogs.mutex);
            const auto session = core->dialogs.sessions.find(experience.session_id);
            if (session == core->dialogs.sessions.end() ||
                session->second.in_flight_turn_id != experience.turn_id ||
                session->second.turns.empty())
                return;
            const auto *active = session->second.active_turn();
            if (!active)
                return;
            const auto &turn = *active;
            if (turn.turn_id != experience.turn_id || turn.status != "pending")
                return;
            eligible = step && experience.outcome == "completed" && !turn.cancel_requested;
        }
        integration::AgentWorkflowDraft draft;
        if (eligible)
            draft = integration::compile_agent_application_draft(*step);
        experience.candidate_id = draft.id;

        std::string error;
        if (!core->workflow_learning->record_agent_task(experience, error)) {
            std::cerr << "mirage-service: " << error << '\n';
            return;
        }
        if (draft.id.empty() || !workflow_store)
            return;
        if (!workflow_catalog_healthy) {
            std::cerr << "mirage-service: Agent Workflow draft catalog unavailable\n";
            return;
        }
        auto records = workflow_catalog_snapshot();
        if (records.contains(draft.id))
            return;
        if (records.size() >= core->workflows.capacity) {
            std::cerr << "mirage-service: Agent Workflow draft catalog is full\n";
            return;
        }
        const auto document = integration::read_workflow_document(draft.definition_json);
        if (!document || document.document.id != draft.id) {
            std::cerr << "mirage-service: Agent Workflow draft failed validation\n";
            return;
        }
        auto &record = records[draft.id];
        record.head_json = std::move(draft.definition_json);
        record.head_digest = document.document.digest;
        record.updated_at_ms = wall_now_ms();
        const auto stored = commit_workflow_catalog_records(records, {});
        if (!stored.ok)
            std::cerr << "mirage-service: Agent Workflow draft persistence failed ("
                      << stored.error.code << ")\n";
    }
    HostOutcome restore_workflow_catalog() {
        if (!config.persist_workflow_state)
            return {true, {}};
        const auto root = config.session_state_directory.empty()
                              ? persistence::default_state_directory()
                              : config.session_state_directory;
        const auto directory = config.workflow_state_directory.empty()
                                   ? root / "workflows"
                                   : config.workflow_state_directory;
        workflow_store = std::make_unique<persistence::WorkflowCatalogStore>(
            directory, core->workflows.capacity);
        const auto loaded = workflow_store->load();
        if (!loaded.ok)
            return {false, {"workflow_catalog", loaded.error}};
        auto projection = workflow_catalog_projection(loaded.entries);
        for (const auto &id : loaded.publish_order) {
            const auto &record = loaded.entries.at(id);
            workflow_committed[id].insert(record.published_digest);
            const auto restored = core->host.publish_workflow_definition(
                record.published_json, "restore durable workflow", record.callable);
            if (!restored.ok || restored.digest != record.published_digest)
                return {
                    false,
                    {"workflow_catalog", "cannot revalidate published workflow " + id +
                                             (restored.ok ? "" : ": " + restored.error.message)}};
        }
        std::lock_guard lock(core->workflows.mutex);
        core->workflows.workflows.swap(projection);
        return {true, {}};
    }

    bool workflow_edit_preflight(std::uint64_t connection_id, std::uint64_t correlation_id,
                                 const std::string &json,
                                 const std::optional<std::string> &expected) {
        if (!workflow_catalog_available(connection_id, correlation_id))
            return false;
        const auto parsed = integration::read_workflow_document(json);
        if (!parsed) {
            fail(connection_id, correlation_id, "invalid_argument", parsed.error);
            return false;
        }
        std::lock_guard lock(core->workflows.mutex);
        const auto found = core->workflows.workflows.find(parsed.document.id);
        if (expected && ((found == core->workflows.workflows.end() && !expected->empty()) ||
                         (found != core->workflows.workflows.end() &&
                          found->second.head_digest != *expected))) {
            fail(connection_id, correlation_id, "conflict",
                 "workflow head changed; reopen before saving");
            return false;
        }
        if (found == core->workflows.workflows.end() && core->workflows.full()) {
            fail(connection_id, correlation_id, "unavailable",
                 "workflow registry capacity exhausted");
            return false;
        }
        return true;
    }

    void handle_workflow_save(std::uint64_t connection_id, std::uint64_t correlation_id,
                              ipc::WorkflowSaveRequest request) {
        if (request.definition_json.size() > kMaxWorkflowDefinitionBytes) {
            fail(connection_id, correlation_id, "invalid_argument",
                 "workflow definition exceeds the " + std::to_string(kMaxWorkflowDefinitionBytes) +
                     " byte budget");
            return;
        }
        if (!workflow_edit_preflight(connection_id, correlation_id, request.definition_json,
                                     request.expected_head))
            return;
        const auto document = integration::read_workflow_document(request.definition_json).document;
        auto records = workflow_catalog_snapshot();
        auto &record = records[document.id];
        record.head_json = request.definition_json;
        record.head_digest = document.digest;
        record.head_published = false;
        record.updated_at_ms = wall_now_ms();
        if (!commit_workflow_catalog(connection_id, correlation_id, records))
            return;
        respond(connection_id, correlation_id, ipc::WorkflowSaved{document.id, document.digest});
    }

    /// Serial thread: run the pinned publish gate on the definition (DEC-023).
    /// The gate dry-runs synchronously on this (serial) context; the run
    /// registry is untouched. Capacity rules match workflow.save.
    void handle_workflow_publish(std::uint64_t connection_id, std::uint64_t correlation_id,
                                 ipc::WorkflowPublishRequest request) {
        if (request.definition_json.size() > kMaxWorkflowDefinitionBytes) {
            fail(connection_id, correlation_id, "invalid_argument",
                 "workflow definition exceeds the " + std::to_string(kMaxWorkflowDefinitionBytes) +
                     " byte budget");
            return;
        }
        if (!workflow_edit_preflight(connection_id, correlation_id, request.definition_json,
                                     request.expected_head))
            return;
        const auto published = core->host.publish_workflow_definition(
            request.definition_json, "workflow.publish gate", request.reusable, true);
        if (!published.ok) {
            fail(connection_id, correlation_id, published.error.code, published.error.message);
            return;
        }
        auto records = workflow_catalog_snapshot();
        auto &record = records[published.workflow_id];
        record.head_json = request.definition_json;
        record.head_digest = published.digest;
        record.published_json = request.definition_json;
        record.published_digest = published.digest;
        record.head_published = true;
        record.callable = record.callable || request.reusable;
        record.updated_at_ms = wall_now_ms();
        if (!commit_workflow_catalog(connection_id, correlation_id, records))
            return;
        ipc::WorkflowPublished payload;
        payload.workflow_id = published.workflow_id;
        payload.digest = published.digest;
        payload.dry_run_id = published.dry_run_id;
        payload.idempotent = published.idempotent;
        respond(connection_id, correlation_id, std::move(payload));
    }

    /// Serial thread: remove the product catalog entry (DEC-023). The pinned
    /// append-only history is untouched; a workflow with non-terminal runs
    /// refuses deletion (the runs still reference their content).
    void handle_workflow_delete(std::uint64_t connection_id, std::uint64_t correlation_id,
                                std::string workflow_id) {
        if (!workflow_catalog_available(connection_id, correlation_id))
            return;
        auto records = workflow_catalog_snapshot();
        if (!records.contains(workflow_id)) {
            fail(connection_id, correlation_id, "not_found", "unknown workflow id");
            return;
        }
        if (workflow_has_non_terminal_runs(workflow_id)) {
            fail(connection_id, correlation_id, "invalid_state", "workflow has non-terminal runs");
            return;
        }
        for (const auto &[id, record] : records) {
            if (id == workflow_id || record.published_json.empty())
                continue;
            const auto document = integration::read_workflow_document(record.published_json);
            for (const auto &node : document.document.nodes)
                if (node.called_workflow_id == workflow_id) {
                    fail(connection_id, correlation_id, "invalid_state",
                         "workflow is referenced by a published workflow");
                    return;
                }
        }
        records.erase(workflow_id);
        if (!commit_workflow_catalog(connection_id, correlation_id, records, workflow_id))
            return;
        respond(connection_id, correlation_id, ipc::WorkflowDeleted{std::move(workflow_id)});
    }

    /// Serial thread: the exposed view of the hosted BuiltIn tool registry
    /// (DEC-022 decision 1, DEC-023) — the desktop atom toolset built at
    /// start() (DEC-024). Empty only when the bound environment carries no
    /// mapped providers; the wire shape is the contract.
    void handle_workflow_atom_catalog(std::uint64_t connection_id, std::uint64_t correlation_id) {
        if (!workflow_catalog_available(connection_id, correlation_id))
            return;
        ipc::WorkflowAtomCatalog catalog;
        catalog.safe_workflow_editor = true;
        catalog.durable_catalog = workflow_store != nullptr;
        if (core->workflow_tools) {
            const auto atoms = core->workflow_tools->exposed_atoms();
            catalog.tools.reserve(atoms.size());
            for (const auto &atom : atoms) {
                if (atom.wire_name.starts_with("workflow.")) {
                    const auto records = workflow_catalog_snapshot();
                    const auto found = records.find(atom.wire_name.substr(9));
                    if (found == records.end() || !found->second.callable)
                        continue;
                }
                ipc::ExposedTool tool;
                tool.wire_name = atom.wire_name;
                tool.version = atom.version;
                tool.description = atom.description;
                tool.has_side_effects = atom.has_side_effects;
                tool.parameters_schema_json = atom.parameters_schema_json;
                catalog.tools.push_back(std::move(tool));
            }
        }
        respond(connection_id, correlation_id, std::move(catalog));
    }

    /// Serial thread: the run registry snapshot (DEC-023) — the resync face
    /// of the workflow.run_updated stream. States re-project live from the
    /// pinned runtime; a failed snapshot surfaces the conservative `failed`.
    void handle_workflow_runs(std::uint64_t connection_id, std::uint64_t correlation_id) {
        std::map<std::string, WorkflowRunRecord> runs;
        {
            std::lock_guard lock(core->workflow_runs.mutex);
            runs = core->workflow_runs.runs;
        }
        ipc::WorkflowRunList list;
        list.runs.reserve(runs.size());
        for (auto &[run_id, record] : runs) {
            ipc::WorkflowRunSummary summary;
            summary.run_id = run_id;
            summary.workflow_id = record.workflow_id;
            summary.state = "failed";
            summary.created_at_ms = record.created_at_ms;
            const WorkflowRunViewResult view = core->host.workflow_run_view(run_id);
            if (view.ok) {
                summary.state = view.view.state;
                summary.run_epoch = view.view.run_epoch;
            }
            list.runs.push_back(std::move(summary));
        }
        respond(connection_id, correlation_id, std::move(list));
    }

    /// Serial thread: admit one asynchronous run (DEC-023). The version pins
    /// by digest (the registry head when absent); the run registry evicts
    /// terminal entries before refusing admission.
    void handle_workflow_run(std::uint64_t connection_id, std::uint64_t correlation_id,
                             ipc::WorkflowRunRequest request) {
        if (!workflow_catalog_available(connection_id, correlation_id))
            return;
        std::string digest = request.digest;
        {
            std::lock_guard lock(core->workflows.mutex);
            const auto entry = core->workflows.workflows.find(request.workflow_id);
            if (entry == core->workflows.workflows.end()) {
                fail(connection_id, correlation_id, "not_found", "unknown workflow id");
                return;
            }
            if (digest.empty()) {
                if (!entry->second.runnable) {
                    fail(connection_id, correlation_id, "invalid_state",
                         "workflow head is not published");
                    return;
                }
                digest = entry->second.head_digest;
            }
        }
        const auto published = workflow_committed.find(request.workflow_id);
        if (published == workflow_committed.end() || !published->second.contains(digest)) {
            fail(connection_id, correlation_id, "invalid_state",
                 "workflow version is not committed");
            return;
        }
        if (!make_room_for_run()) {
            fail(connection_id, correlation_id, "unavailable",
                 "workflow run registry capacity exhausted (" +
                     std::to_string(core->workflow_runs.capacity) + ")");
            return;
        }
        const auto started = core->host.start_workflow_run(request.workflow_id, digest,
                                                           request.parameters_json, request.policy);
        if (!started.ok) {
            fail(connection_id, correlation_id, started.error.code, started.error.message);
            return;
        }
        {
            std::lock_guard lock(core->workflow_runs.mutex);
            WorkflowRunRecord record;
            record.workflow_id = request.workflow_id;
            record.created_at_ms = wall_now_ms();
            core->workflow_runs.runs[started.run_id] = std::move(record);
        }
        respond(connection_id, correlation_id, ipc::WorkflowRunStarted{started.run_id});
    }

    /// Serial thread: idempotent run cancellation (DEC-023); the reply
    /// carries the pinned view's post-call state.
    void handle_workflow_cancel(std::uint64_t connection_id, std::uint64_t correlation_id,
                                std::string run_id) {
        const WorkflowRunCancelResult cancelled = core->host.cancel_workflow_run(run_id);
        if (!cancelled.ok) {
            fail(connection_id, correlation_id, cancelled.error.code, cancelled.error.message);
            return;
        }
        ipc::WorkflowRunCancelled payload;
        payload.run_id = std::move(run_id);
        payload.state = cancelled.state;
        respond(connection_id, correlation_id, std::move(payload));
    }

    /// DEC-141: preflight before mutating Mira; imported history is never
    /// promoted to current-service Run evidence. All catalog writers use
    /// this same serial request context.
    void handle_workflow_experience_import(std::uint64_t connection_id,
                                           std::uint64_t correlation_id,
                                           const ipc::ImportWorkflowExperienceRequest &request) {
        const auto archive = ipc::decode_response(request.archive_json);
        const auto *draft = std::get_if<ipc::WorkflowExperienceDraft>(&archive.response.payload);
        if (!archive.ok || !archive.response.ok || !draft ||
            request.archive_json.size() > ipc::kWorkflowExperienceArchiveBytes) {
            fail(connection_id, correlation_id, "invalid_argument",
                 "invalid workflow experience archive");
            return;
        }
        {
            std::lock_guard lock(core->workflows.mutex);
            if (core->workflows.contains(draft->workflow_id)) {
                fail(connection_id, correlation_id, "invalid_state", "workflow already exists");
                return;
            }
            if (core->workflows.full()) {
                fail(connection_id, correlation_id, "unavailable",
                     "workflow registry capacity exhausted");
                return;
            }
        }
        if (!workflow_edit_preflight(connection_id, correlation_id, draft->definition_json,
                                     std::string{}))
            return;
        const auto document = integration::read_workflow_document(draft->definition_json);
        if (!document || document.document.id != draft->workflow_id ||
            document.document.digest != draft->digest) {
            fail(connection_id, correlation_id, "invalid_argument",
                 "workflow experience identity mismatch");
            return;
        }
        auto records = workflow_catalog_snapshot();
        records[draft->workflow_id] = {
            document.document.json, document.document.digest, {}, {}, false, false, wall_now_ms()};
        if (!commit_workflow_catalog(connection_id, correlation_id, records))
            return;
        respond(connection_id, correlation_id,
                ipc::WorkflowSaved{draft->workflow_id, draft->digest});
    }

    /// DEC-139: bounded capture/compile on the existing serial request
    /// context. The sensitive IR goes only to this requesting connection.
    void handle_workflow_experience(std::uint64_t connection_id, std::uint64_t correlation_id,
                                    const ipc::CompileWorkflowExperienceRequest &request) {
        auto source_ids = request.additional_run_ids;
        source_ids.insert(source_ids.begin(), request.source_run_id);
        const auto draft =
            request.additional_run_ids.empty()
                ? core->host.compile_workflow_experience(request.source_run_id,
                                                         request.target_workflow_id, request.name,
                                                         request.summary)
                : core->host.induce_workflow_experience(source_ids, request.target_workflow_id,
                                                        request.name, request.summary);
        if (!draft.ok) {
            fail(connection_id, correlation_id, draft.error.code, draft.error.message);
            return;
        }
        if (draft.definition_json.size() > ipc::kWorkflowExperienceDefinitionBytes) {
            fail(connection_id, correlation_id, "unavailable",
                 "workflow experience exceeds wire budget");
            return;
        }
        ipc::WorkflowExperienceDraft payload{draft.source_run_id, draft.source_workflow_id,
                                             draft.source_digest, draft.workflow_id,
                                             draft.digest,        draft.definition_json};
        for (const auto &source : draft.sources) {
            payload.sources.push_back(
                {source.source_run_id, source.source_workflow_id, source.source_digest});
        }
        payload.parameter_candidates_json = draft.parameter_candidates_json;
        respond(connection_id, correlation_id, std::move(payload));
    }

    /// Serial thread: the definition read face (DEC-026, DEC-023 backlog
    /// item 1) — the head definition content the service last saved or
    /// published for the workflow, projected from the product catalog. The
    /// pinned library keeps version records only (W-03 content addressing,
    /// no body read API), so the catalog content is the only honest read
    /// source; an unknown id is the same stable not_found as workflow.run.
    void handle_workflow_get(std::uint64_t connection_id, std::uint64_t correlation_id,
                             std::string workflow_id) {
        if (!workflow_catalog_available(connection_id, correlation_id))
            return;
        WorkflowCatalogEntry entry;
        {
            std::lock_guard lock(core->workflows.mutex);
            const auto found = core->workflows.workflows.find(workflow_id);
            if (found == core->workflows.workflows.end()) {
                fail(connection_id, correlation_id, "not_found", "unknown workflow id");
                return;
            }
            entry = found->second;
        }
        ipc::WorkflowDefinitionView view;
        view.workflow_id = std::move(workflow_id);
        view.digest = std::move(entry.head_digest);
        view.definition_json = std::move(entry.definition_json);
        respond(connection_id, correlation_id, std::move(view));
    }

    /// Serial thread: one on-demand desktop observation (DEC-026, M5-06) —
    /// the assembler's projection enters the UI observation face, visual
    /// generation included when one is published and the request asks for
    /// it. Requested components are mandatory (the assembler's fail-closed
    /// discipline): a component the environment cannot deliver fails the
    /// request with the stable `unavailable` error naming the component,
    /// and the client re-asks without it. The capture is bounded by the
    /// providers' own budgets; there is no event form (DEC-026: the M1
    /// driver form has no observation producer to stream from).
    void handle_desktop_observe(std::uint64_t connection_id, std::uint64_t correlation_id,
                                const ipc::DesktopObserveRequest &request) {
        if (!core->environment) {
            fail(connection_id, correlation_id, "unavailable", "no desktop environment bound");
            return;
        }
        detail::DesktopObservationSource source{*core->environment};
        source.registry = core->visual_registry;
        source.pipeline = core->ocr_pipeline.get();
        source.actions = core->actions.get();
        source.authorize_visual = [permission =
                                       core->permission](const desktop::CancelToken &cancel) {
            permission::PermissionRequest gate;
            gate.capability = permission::Capability::ScreenCapture;
            gate.resource = "ocr:configured-display";
            return permission->authorize(gate, [cancel] { return cancel.cancelled(); }).allowed;
        };
        if (pet_process) {
            // This handler already owns serial. Re-entering its submit/get
            // callback would self-wait; admit directly on the same owner.
            source.exclude_pet = [this](const desktop::CancelToken &cancel) {
                return pet_process->exclude_presentation(cancel);
            };
        }
        const auto outcome = detail::read_desktop_observation(
            source, request.semantic, request.visual, {},
            std::chrono::steady_clock::now() + std::chrono::seconds{5});
        if (!outcome.ok) {
            fail(connection_id, correlation_id, outcome.error.code, outcome.error.message);
            return;
        }
        respond(connection_id, correlation_id, project_observation(outcome.observation, request));
    }

    /// Projects a captured DesktopObservation onto the wire view (DEC-026).
    /// The semantic component is capped at the wire node budget with the
    /// explicit `truncated` mark — the service-side snapshot stays whole
    /// (assembler budget), the wire view is bounded (RULE-07). Producer
    /// confidence stays off the wire: no UI consumer today (DEC-023
    /// add-what-is-consumed discipline).
    static ipc::ObservationView
    project_observation(const mirage::desktop::DesktopObservation &source,
                        const ipc::DesktopObserveRequest &request) {
        ipc::ObservationView view;
        view.active_application = source.active_application;
        view.active_window = source.active_window;
        view.window_geometry = {source.window_geometry.x, source.window_geometry.y,
                                source.window_geometry.width, source.window_geometry.height};
        view.window_focused = source.window_focused;
        view.focused_element = source.focused_element;
        view.pointer_x = source.pointer_state.x;
        view.pointer_y = source.pointer_state.y;
        view.environment_state = source.environment_state;
        if (request.semantic) {
            ipc::ObservationSemantic semantic;
            semantic.application = source.semantic_snapshot.application;
            semantic.window_title = source.semantic_snapshot.window_title;
            const auto &nodes = source.semantic_snapshot.nodes;
            const auto budget =
                std::min<std::size_t>(nodes.size(), ipc::kObservationNodeWireBudget);
            semantic.nodes.reserve(budget);
            for (std::size_t index = 0; index < budget; ++index) {
                const auto &node = nodes[index];
                ipc::ObservationNode projected;
                projected.ref = node.ref;
                projected.role = node.role;
                projected.name = node.name;
                projected.description = node.description;
                projected.parent = node.parent == mirage::desktop::kNoParent
                                       ? -1
                                       : static_cast<std::int64_t>(node.parent);
                projected.geometry = {node.geometry.x, node.geometry.y, node.geometry.width,
                                      node.geometry.height};
                projected.focused = node.focused;
                projected.enabled = node.enabled;
                semantic.nodes.push_back(std::move(projected));
            }
            semantic.truncated = nodes.size() > budget;
            view.semantic = std::move(semantic);
        }
        if (request.visual) {
            // The pair is set together or not at all: an empty scope ref
            // means no generation was captured, which the assembler already
            // reports as a failed component above.
            if (!source.visual_snapshot.scope_ref.empty()) {
                view.visual_snapshot_ref = source.visual_snapshot.scope_ref;
                std::vector<ipc::ObservationRegion> regions;
                regions.reserve(source.visual_snapshot.regions.size());
                for (const auto &region : source.visual_snapshot.regions) {
                    ipc::ObservationRegion projected;
                    projected.ref = region.ref;
                    switch (region.source) {
                    case mirage::desktop::VisualRegionSource::kOcr:
                        projected.source = "ocr";
                        break;
                    case mirage::desktop::VisualRegionSource::kDetector:
                        projected.source = "detector";
                        break;
                    case mirage::desktop::VisualRegionSource::kTemplate:
                        projected.source = "template";
                        break;
                    case mirage::desktop::VisualRegionSource::kGeometry:
                        projected.source = "geometry";
                        break;
                    }
                    projected.geometry = {region.bounds.x, region.bounds.y, region.bounds.width,
                                          region.bounds.height};
                    projected.text = region.text;
                    projected.template_id = region.template_id;
                    regions.push_back(std::move(projected));
                }
                view.visual_regions = std::move(regions);
            }
        }
        return view;
    }

    /// Serial thread: true when at least one run of the workflow sits in a
    /// non-terminal pinned state (live projection).
    bool workflow_has_non_terminal_runs(const std::string &workflow_id) {
        std::vector<std::string> run_ids;
        {
            std::lock_guard lock(core->workflow_runs.mutex);
            for (const auto &[run_id, record] : core->workflow_runs.runs) {
                if (record.workflow_id == workflow_id) {
                    run_ids.push_back(run_id);
                }
            }
        }
        for (const auto &run_id : run_ids) {
            const WorkflowRunViewResult view = core->host.workflow_run_view(run_id);
            if (!view.ok) {
                continue; // unknown runs are not live obstacles
            }
            if (view.view.state != "completed" && view.view.state != "failed" &&
                view.view.state != "cancelled") {
                return true;
            }
        }
        return false;
    }

    /// Serial thread: evict oldest terminal entries until the run registry
    /// has room; false when the registry is full of non-terminal runs. Host
    /// views are read under the registry mutex — both are leaves on the
    /// serial thread and nothing else takes them together.
    bool make_room_for_run() {
        std::lock_guard lock(core->workflow_runs.mutex);
        if (!core->workflow_runs.full()) {
            return true;
        }
        for (auto entry = core->workflow_runs.runs.begin();
             entry != core->workflow_runs.runs.end();) {
            if (!core->workflow_runs.full()) {
                return true;
            }
            const WorkflowRunViewResult view = core->host.workflow_run_view(entry->first);
            const bool terminal =
                view.ok && (view.view.state == "completed" || view.view.state == "failed" ||
                            view.view.state == "cancelled");
            entry = terminal ? core->workflow_runs.runs.erase(entry) : std::next(entry);
        }
        return !core->workflow_runs.full();
    }

    // --- lifecycle ---------------------------------------------------------

    void request_loop_stop() {
        core->actions->takeover();
        if (lifecycle.load(std::memory_order_acquire) != Lifecycle::Running) {
            return;
        }
        std::lock_guard lock(loop_mutex);
        detail::ServiceLoop *active = loop.load(std::memory_order_acquire);
        if (active != nullptr) {
            active->stop_serving();
        } else if (loop_worker.started()) {
            loop_worker.request_stop();
        }
    }

    bool shutdown_executor(bool drain) {
        const bool clean = mcp.close();
        if (!clean)
            std::cerr << "mirage-service: MCP close failed\n";
        core->executor.shutdown(drain);
        return clean;
    }

    void teardown() {
        mcp.revoke();
        product_stopping.store(true);
        resident_stop.request_cancel();
        if (resident_perception)
            resident_perception->stop();
        {
            std::lock_guard lock(resident_refresh_mutex);
            if (resident_refresh.valid()) {
                try {
                    resident_refresh.get();
                } catch (const std::exception &error) {
                    std::cerr << "mirage-service: resident refresh drain failed: " << error.what()
                              << '\n';
                }
            }
        }
        if (pet_refresh)
            pet_refresh->stop();
        if (product_maintenance.valid())
            (void)product_maintenance.cancel();
        // Product producers stop first; no action worker may submit during drain.
        if (tray_actions_worker.started())
            tray_actions_worker.stop();
        if (tray_worker.started())
            tray_worker.stop();
        tray_actions_worker = kairo::WorkerHandle{};
        tray_worker = kairo::WorkerHandle{};
        // Ordered shutdown (AGENTS.md rule 7): producers are already stopped
        // (loop exited, listener closed by run()). Recover the blocking
        // worker, cancel drivers and tasks, drain the executor, then release
        // the hosted pinned runtime on this (non-worker) thread.
        {
            // Detach and destroy the loop under the mutex so a concurrent
            // request_shutdown never dereferences a dying loop (TSan-clean).
            std::lock_guard lock(loop_mutex);
            loop.store(nullptr, std::memory_order_release);
            if (loop_worker.started()) {
                loop_worker.stop();
            }
        }
        {
            // The overlay pump joins before the drivers are cancelled
            // (DEC-029 decision 6): the surface is gone from the screen
            // while in-flight work still settles, and the pump thread never
            // outlives the presenter whose raw pointers the hub hook and
            // the atom feed hold.
            if (overlay_worker.started()) {
                overlay_worker.stop();
            }
            overlay_worker = kairo::WorkerHandle{};
        }
        decltype(core->drivers) drivers;
        {
            std::lock_guard lock(core->drivers_mutex);
            drivers.swap(core->drivers);
        }
        std::vector<std::string> ids;
        {
            // Release provider waits before queued dialog settlement needs the serial lane.
            std::lock_guard lock(core->registry.mutex);
            ids = core->registry.ids();
            for (auto &[id, record] : core->registry.tasks)
                record.cancel.request_cancel();
        }
        const bool dialogs_clean = detail::stop_drivers(core, drivers);
        for (const auto &id : ids) {
            // By-value id capture: a timed-out wait abandons the future and
            // the closure may run after this loop iteration ended.
            auto cancelled = core->executor.submit_on(core->serial, [core = core, id] {
                return core->host.cancel_task(TaskIdentity{id});
            });
            try {
                if (cancelled.valid() &&
                    cancelled.wait_for(core->command_wait) == std::future_status::ready) {
                    cancelled.get();
                }
            } catch (const std::exception &) {
                // Terminal or already cancelled tasks surface pinned
                // rejections here; the drain below settles the rest.
            }
        }
        bool frontend_clean = true;
        bool pet_clean = true;
        if (pet_process) {
            try {
                auto fence = core->executor.submit_on(core->serial,
                                                      [this] { pet_process->begin_shutdown(); });
                fence.get();
                // teardown() runs on the external Runtime owner thread. The
                // bounded 5.2 s exit clip must not occupy the serial worker.
                std::string diagnostic;
                pet_clean = pet_process->finish_shutdown(diagnostic);
                if (!pet_clean)
                    std::cerr << "mirage-tray: pet shutdown failed: " << diagnostic << '\n';
            } catch (const std::exception &error) {
                pet_clean = false;
                std::cerr << "mirage-tray: pet shutdown failed: " << error.what() << '\n';
            }
        }
        if (config.frontend) {
            // Loop has closed all UI connections. Child normally exits itself;
            // the platform fallback and OS-handle reaping are bounded.
            auto stopped = core->executor.submit_on(core->serial, [this] {
                std::string diagnostic;
                const bool clean = config.frontend->stop(diagnostic);
                if (!clean)
                    std::cerr << "mirage-tray: " << diagnostic << '\n';
                return clean;
            });
            try {
                frontend_clean = stopped.get();
            } catch (const std::exception &error) {
                frontend_clean = false;
                std::cerr << "mirage-tray: frontend shutdown failed: " << error.what() << '\n';
            }
        }
        // Dialog drivers settle experience on the serial lane, including
        // cancelled turns. Keep learning storage and tool connections alive
        // until every dialog releases its view and finishes that write.
        for (auto &[key, driver] : drivers)
            if (key.starts_with("dialog-") && driver.future.valid())
                driver.future.wait();
        // The workflow surface converges before its Executor (DEC-023 pinned
        // order: WorkflowRuntime shutdown -> MiraRuntime stop -> Executor
        // shutdown): cancel active runs and drain their drives while the
        // executor can still settle them.
        const bool dispatch_clean = detail::stop_follow_ups(*core);
        const auto workflow_down = core->host.shutdown_workflow_surface();
        bool learning_clean = workflow_down.ok && dispatch_clean;
        if (workflow_down.ok && core->workflow_learning) {
            std::string storage_error;
            learning_clean = core->workflow_learning->close(storage_error) && learning_clean;
        }
        // The model layer's transport workers are executor-backed (DEC-027):
        // settle their in-flight exchanges while the executor can still
        // drain them, before the executor itself shuts down.
        core->model_available.store(false);
        if (core->model_layer) {
            core->model_layer->shutdown();
        }
        if (core->ocr_pipeline)
            core->ocr_pipeline->stop();
        // M5-08: the final session state snapshot lands while the executor
        // can still settle the write (same ordering rationale as recovery).
        persist_session_state(core);
        const bool mcp_clean = shutdown_executor(true);
        for (auto &[key, driver] : drivers) {
            try {
                if (driver.future.valid()) {
                    driver.future.get();
                }
            } catch (const std::exception &) {
            }
        }
        // M1-07: drivers settled (or gave up on) every task above; the
        // final snapshot captures the exact terminal state this era leaves
        // behind, including tasks cancelled by the teardown itself.
        if (config.persist_recovery_state) {
            core->recovery.persist(core->registry);
        }
        // Host status transitions after the loop is gone have no live
        // subscribers, but the hub's LatestMailbox stays truthful for the
        // record (and for any hub-observing diagnostics).
        publish_host_status(HostStatus::Stopping);
        const ShutdownResult host_shutdown = core->host.shutdown();
        publish_host_status(host_shutdown.ok && host_shutdown.report.clean ? HostStatus::Stopped
                                                                           : HostStatus::Failed);
        core->serial.shutdown();
        run_report.clean = dialogs_clean && mcp_clean && learning_clean && host_shutdown.ok &&
                           host_shutdown.report.clean && frontend_clean && pet_clean &&
                           !product_failed.load() && core->actions->input_released();
        if (!run_report.clean) {
            run_report.diagnostic =
                host_shutdown.ok ? host_shutdown.report.diagnostic : host_shutdown.error.message;
        }
        if (!dialogs_clean)
            run_report.diagnostic = "queued dialog cancellation failed";
        if (!mcp_clean)
            run_report.diagnostic = "MCP close failed";
        if (!learning_clean)
            run_report.diagnostic = "follow-up, workflow learning or workflow drain failed";
        if (!frontend_clean || !pet_clean || product_failed.load())
            run_report.diagnostic = "product carrier/action/frontend/pet teardown failed";
        if (!core->actions->input_released())
            run_report.diagnostic = "desktop input release did not complete";
        run_report.host_shutdown = host_shutdown.report;
        lifecycle.store(Lifecycle::Terminal, std::memory_order_release);
    }
};

RuntimeService::RuntimeService(ServiceConfig config)
    : impl_(std::make_unique<Impl>(std::move(config))) {}

RuntimeService::~RuntimeService() {
    if (impl_->lifecycle.load(std::memory_order_acquire) == Impl::Lifecycle::Running) {
        impl_->request_loop_stop();
        impl_->loop_done_future.wait();
        impl_->listener.close();
        impl_->teardown();
    }
}

const std::string &RuntimeService::socket_path() const { return impl_->socket_path; }

void RuntimeService::request_shutdown() { impl_->request_loop_stop(); }
void RuntimeService::request_desktop_takeover() { impl_->core->actions->takeover(); }
bool RuntimeService::resume_desktop() {
    const bool resumed =
        impl_->lifecycle.load(std::memory_order_acquire) == Impl::Lifecycle::Running &&
        impl_->core->actions->resume();
    if (resumed)
        impl_->queue_resident_refresh();
    return resumed;
}

void RuntimeService::register_shutdown_fd(int fd) { impl_->shutdown_fd = fd; }

ipc::ServiceIdentity RuntimeService::identity() const { return impl_->identity(); }

HostOutcome
RuntimeService::start(std::shared_ptr<mirage::integration::DesktopEnvironmentBinding> binding) {
    HostOutcome outcome;
    if (impl_->lifecycle.load(std::memory_order_acquire) != Impl::Lifecycle::New) {
        outcome.error = {"invalid_state", "service already started or terminal"};
        return outcome;
    }
    if (impl_->config.pet &&
        (!impl_->config.tray_carrier || impl_->config.pet == impl_->config.frontend)) {
        outcome.error = {"invalid_argument",
                         "pet needs a tray owner and a distinct process handle"};
        impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
        return outcome;
    }
    const auto refresh = impl_->config.perception_recognition_refresh_ms;
    if (impl_->config.perception_temporal_motion && !impl_->config.perception_async_recognition) {
        outcome.error = {"invalid_argument",
                         "motion temporal selection requires layered perception"};
        impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
        return outcome;
    }
    if (refresh < 0 || refresh > 5000 || (refresh > 0 && refresh < 100) ||
        ((impl_->config.perception_object_tracking || impl_->config.perception_async_recognition) &&
         refresh == 0)) {
        outcome.error = {"invalid_argument",
                         "recognition refresh expects 0 or "
                         "100..5000 ms; tracking/async recognition requires nonzero"};
        impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
        return outcome;
    }
    if (!binding) {
        outcome.error = {"invalid_argument", "binding is null"};
        impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
        return outcome;
    }
    if (impl_->config.step_timeout <= std::chrono::milliseconds::zero() ||
        impl_->config.max_steps_per_task == 0 || impl_->config.max_task_records == 0 ||
        impl_->config.max_result_bytes == 0 || impl_->config.event_queue_capacity == 0) {
        outcome.error = {"invalid_argument", "service config limits are empty"};
        impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
        return outcome;
    }
    if (impl_->config.confirmation != nullptr && impl_->config.confirmation_hub != nullptr) {
        // DEC-020 decision 9: the surfaces are mutually exclusive — a
        // double-configured service would resolve Confirm rules through an
        // ambiguous path.
        outcome.error = {"invalid_argument",
                         "confirmation and confirmation_hub are mutually exclusive"};
        impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
        return outcome;
    }
    if (impl_->config.confirmation_hub != nullptr &&
        impl_->config.confirmation_hub->wait_budget() <= std::chrono::milliseconds::zero()) {
        // A non-positive confirmation budget would converge every request to
        // TimedOut before any client can answer; refused instead (DEC-020).
        outcome.error = {"invalid_argument", "confirmation_hub wait budget must be positive"};
        impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
        return outcome;
    }

    // M1-07 recovery persistence: point the writer at the configured (or
    // default) state directory, then hydrate the terminal records of the
    // previous service era into the registry before any new task can be
    // admitted. A broken recovery file degrades loudly (writer records the
    // reason on stderr) instead of failing the start.
    if (impl_->config.persist_recovery_state) {
        const std::filesystem::path directory = impl_->config.recovery_directory.empty()
                                                    ? persistence::default_state_directory()
                                                    : impl_->config.recovery_directory;
        impl_->core->recovery.enable(
            persistence::LocalStateStore(directory, "task-recovery.json",
                                         persistence::kMaxRecoveryFileBytes),
            impl_->config.mirage_version, impl_->config.max_result_bytes);
        const std::size_t recovered =
            impl_->core->recovery.hydrate(impl_->core->registry, impl_->config.max_task_records);
        if (recovered > 0) {
            std::cerr << "mirage-service: recovered " << recovered << " task(s) from "
                      << (directory / "task-recovery.json").string() << '\n';
        }
    }

    impl_->core->environment = binding->bound_environment();
    if (!impl_->core->environment) {
        outcome.error = {"invalid_argument", "binding does not expose a mirage desktop "
                                             "environment; the M1 service cannot drive tasks"};
        impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
        return outcome;
    }

    kairo::ExecutorConfig executor_config;
    if (impl_->config.executor_threads > 0) {
        // A fixed pool: the floor is the point. With an adaptive minimum the
        // pool may start with as few as two workers on a small machine, and
        // the first workflow ToolCall run deadlocks (the drive blocks on its
        // nested dispatch future while holding its worker; DEC-024).
        executor_config.min_threads = impl_->config.executor_threads;
        executor_config.max_threads = impl_->config.executor_threads;
    }
    const auto initialized = impl_->core->executor.initialize(executor_config);
    if (!initialized.ok) {
        outcome.error = {"internal", "executor initialization failed: " + initialized.message};
        impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
        return outcome;
    }

    impl_->pet_refresh = std::make_unique<detail::PetProjectionRefresh>(
        impl_->core->executor, impl_->core->serial,
        [raw = impl_.get()] {
            if (!raw->product_stopping.load())
                (void)raw->pet_snapshot();
        },
        [](const std::exception &error) {
            std::cerr << "mirage-service: pet projection refresh failed: " << error.what() << '\n';
        });
    if (!impl_->pet_refresh->start()) {
        outcome.error = {"unavailable", "pet projection timer admission failed"};
        impl_->pet_refresh->stop();
        impl_->shutdown_executor(true);
        impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
        return outcome;
    }

    if (!impl_->config.ocr_manifest.empty()) {
        if (impl_->config.visual_registry || !impl_->core->environment->screen()) {
            outcome.error = {"invalid_argument",
                             "OCR requires Screen Provider and an owned registry"};
            if (impl_->core->ocr_pipeline)
                impl_->core->ocr_pipeline->stop();
            impl_->shutdown_executor(true);
            impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
            return outcome;
        }
        std::string error;
        try {
            auto initialized_ocr = impl_->core->executor.submit_auto([&] {
                return integration::PpOcrPipeline::create(
                    impl_->core->executor, *impl_->core->environment->screen(),
                    impl_->config.ocr_manifest, error,
                    impl_->config.perception_recognition_refresh_ms,
                    impl_->config.perception_object_tracking,
                    impl_->config.perception_async_recognition);
            });
            impl_->core->ocr_pipeline = initialized_ocr.get();
        } catch (...) {
            error = "OCR initialization rejected or failed";
        }
        if (!impl_->core->ocr_pipeline) {
            outcome.error = {"unavailable",
                             impl_->config.managed_vision_resources
                                 ? "Mirage 本地视觉资源不可用，请修复或重新安装 Mirage。" + error
                                 : error};
            impl_->shutdown_executor(true);
            impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
            return outcome;
        }
        impl_->core->visual_registry = &impl_->core->ocr_pipeline->registry();
        impl_->resident_perception = std::make_shared<integration::ResidentDesktopPerception>(
            [pipeline = impl_->core->ocr_pipeline.get(), executor = &impl_->core->executor,
             async = impl_->config.perception_async_recognition,
             temporal_motion = impl_->config.perception_temporal_motion,
             tracking = impl_->config.perception_object_tracking,
             refresh = std::chrono::milliseconds{impl_->config.perception_recognition_refresh_ms}](
                auto session, auto options) {
                options.temporal_motion = temporal_motion;
                if (async)
                    return integration::connect_layered_desktop(
                        *executor, std::move(session), std::move(options),
                        [pipeline](const auto &image, const auto &key, const auto &focus,
                                   const auto &cancel, auto deadline, auto captured_at,
                                   auto generation, const auto &work) {
                            return pipeline->observe_image(image, key, focus, cancel, deadline,
                                                           captured_at, generation, work);
                        },
                        refresh, tracking);
                return integration::connect_continuous_desktop(
                    *executor, std::move(session), std::move(options),
                    [pipeline](const auto &image, const auto &key, const auto &focus,
                               const auto &cancel, const auto &deadline) {
                        return pipeline->observe_image(image, key, focus, cancel, deadline);
                    });
            });
    }

    // Model layer (DEC-027): assembled once the executor is up (its pinned
    // transport runs blocking I/O workers on it) and before the host starts.
    // An enabled-but-invalid config fails start() closed; an enabled-but-
    // unassemblable one does too (a half-wired dialog face would be worse
    // than a dark one). A disabled config leaves the layer null.
    impl_->core->model = impl_->config.model;
    if (impl_->config.mcp_deployment_json || !impl_->config.mcp_executable.empty()) {
        std::string error;
        auto &tools = impl_->core->model.deployment_tools;
        if (tools)
            error = "conflicting deployment tool sources";
        else if (!impl_->config.mcp_deployment_json)
            error = "MCP executable requires a deployment file";
        else
            tools = impl_->mcp.open(impl_->core->executor, *impl_->config.mcp_deployment_json,
                                    impl_->config.mcp_executable, error);
        if (!error.empty()) {
            outcome.error = {"invalid_argument", error};
            if (impl_->core->ocr_pipeline)
                impl_->core->ocr_pipeline->stop();
            impl_->shutdown_executor(true);
            impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
            return outcome;
        }
    }
    if (impl_->core->model.enabled) {
        std::string model_error;
        if (!impl_->core->model.valid(model_error)) {
            outcome.error = {"invalid_argument", model_error};
            if (impl_->core->ocr_pipeline)
                impl_->core->ocr_pipeline->stop();
            impl_->shutdown_executor(true);
            impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
            return outcome;
        }
        impl_->core->model_layer = std::make_unique<mirage::integration::ModelLayer>(
            impl_->core->executor, impl_->core->model, impl_->config.model_provider_override.get(),
            impl_->harness_desktop_context());
        if (!impl_->core->model_layer->running()) {
            outcome.error = {"internal", "model layer assembly failed"};
            impl_->core->model_layer->shutdown();
            if (impl_->core->ocr_pipeline)
                impl_->core->ocr_pipeline->stop();
            impl_->shutdown_executor(true);
            impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
            return outcome;
        }
    }
    {
        std::lock_guard lock(impl_->core->dialogs.mutex);
        impl_->core->dialogs.capacity = impl_->config.max_sessions;
    }
    // M5-07 policy face: the settings write-back store (DEC-011 Desktop
    // Permissions entry). The directory is created by the store's save
    // path; a null store (write-back disabled) keeps policy.set live-only.
    impl_->core->read_roots = impl_->config.read_roots;
    if (!impl_->config.settings_directory.empty() && impl_->config.persist_settings) {
        impl_->core->settings_store =
            std::make_unique<mirage::runtime::persistence::LocalStateStore>(
                impl_->config.settings_directory, impl_->config.settings_file_name,
                mirage::runtime::persistence::kMaxSettingsFileBytes);
    }
    if (impl_->core->settings_store && impl_->core->environment->screen()) {
        const auto loaded = impl_->core->settings_store->load();
        if (loaded.status == persistence::LoadStatus::Loaded) {
            const auto decoded = persistence::decode_settings(loaded.body);
            if (decoded.ok)
                impl_->core->environment->screen()->configure_desktop_authorization(
                    decoded.settings.remember_desktop_authorization);
        }
    }
    // DEC-101: each session history has its own atomic JSON document.
    // SessionStateStore also reads the legacy aggregate during migration.
    if (impl_->config.persist_session_state) {
        const std::filesystem::path session_directory =
            impl_->config.session_state_directory.empty() ? persistence::default_state_directory()
                                                          : impl_->config.session_state_directory;
        impl_->core->session_state_store =
            std::make_unique<mirage::runtime::persistence::SessionStateStore>(session_directory);
    }

    impl_->core->model_available.store(impl_->core->model_layer &&
                                       impl_->core->model_layer->running());
    impl_->publish_host_status(HostStatus::Starting);

    // M5-08 session state hydration (DEC-021 backlog ①): re-register the
    // persisted sessions, re-append their conversation entries into the
    // journal (the pinned store re-derives the same per-session sequence
    // numbers from append order) and rebuild the dialog threads. A broken
    // session state file degrades loudly instead of failing the start.
    if (impl_->config.persist_session_state) {
        const std::filesystem::path session_directory =
            impl_->config.session_state_directory.empty() ? persistence::default_state_directory()
                                                          : impl_->config.session_state_directory;
        const auto decoded = impl_->core->session_state_store->load();
        if (!decoded.error.empty())
            std::cerr << "mirage-service: session state load: " << decoded.error << '\n';
        if (decoded.ok) {
            std::size_t other_histories = 0;
            bool ambiguous = false;
            for (const auto &session : decoded.state.sessions) {
                if (session.default_history) {
                    if (!impl_->core->primary_history.empty())
                        ambiguous = true;
                    impl_->core->primary_history = session.id;
                } else if (!session.journal.empty() || !session.chat_turns.empty()) {
                    ++other_histories;
                }
            }
            if (ambiguous || (impl_->core->sessions.capacity != 0 &&
                              other_histories >= impl_->core->sessions.capacity)) {
                outcome.error = {"unavailable",
                                 ambiguous
                                     ? "multiple default histories in saved state"
                                     : "saved conversation history exceeds configured session "
                                       "capacity; increase the configured limit before restarting"};
                if (impl_->core->model_layer)
                    impl_->core->model_layer->shutdown();
                if (impl_->core->ocr_pipeline)
                    impl_->core->ocr_pipeline->stop();
                impl_->shutdown_executor(true);
                impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
                return outcome; // Never partially restore and overwrite nonempty history.
            }
            std::size_t restored_count = 0;
            for (const auto &session : decoded.state.sessions) {
                if (!session.default_history && session.journal.empty() &&
                    session.chat_turns.empty())
                    continue;
                impl_->core->sessions.created_at_ms.emplace(session.id, session.created_at_ms);
                ++restored_count;
                // Preserve the raw inputs used by the next persistence snapshot,
                // including journal-only histories restored from legacy files.
                impl_->core->journal_raw.emplace(session.id, session.journal);
                for (const auto &entry : session.journal) {
                    if (entry.kind == "user") {
                        (void)impl_->core->journal->append_user_message(session.id, entry.task_id,
                                                                        entry.text);
                    } else {
                        (void)impl_->core->journal->append_outcome(session.id, entry.task_id,
                                                                   entry.outcome, entry.steps);
                    }
                }
                if (!session.chat_turns.empty()) {
                    std::lock_guard lock(impl_->core->dialogs.mutex);
                    auto &log = impl_->core->dialogs.sessions[session.id];
                    log.context_usage_sequence = session.context_usage_sequence;
                    if (session.context_usage)
                        log.context_usage = ipc::ContextUsage{session.context_usage->input_tokens,
                                                              session.context_usage->window_tokens,
                                                              session.context_usage->model,
                                                              session.context_usage->estimated};
                    std::uint64_t next_sequence = session.context_usage_sequence + 1;
                    for (const auto &turn : session.chat_turns) {
                        detail::DialogTurnRecord record;
                        record.turn_id = turn.turn_id;
                        record.submission = turn.submission;
                        record.status = turn.status;
                        record.user_text = turn.user_text;
                        record.reply_text = turn.reply_text;
                        record.parts = turn.parts;
                        record.timings = turn.timings;
                        record.settlement_event_id = turn.settlement_event_id;
                        record.speaker_source = turn.speaker_source;
                        record.event_trace = turn.event_trace;
                        record.process_sequence = turn.process_sequence;
                        record.error = turn.error;
                        record.sequence = turn.sequence;
                        record.recorded_at_ms = turn.recorded_at_ms;
                        next_sequence = std::max(next_sequence, turn.sequence + 1);
                        log.turns.push_back(std::move(record));
                    }
                    log.next_sequence = next_sequence;
                    log.total_recorded = log.turns.size();
                }
            }
            if (!decoded.state.sessions.empty()) {
                std::cerr << "mirage-service: hydrated " << restored_count << " session(s) from "
                          << (session_directory / "sessions").string() << '\n';
            }
        }
    }

    if (auto desktop = std::dynamic_pointer_cast<integration::MiraEnvironmentBinding>(binding);
        desktop && impl_->resident_perception) {
        std::weak_ptr<integration::ResidentDesktopPerception> resident = impl_->resident_perception;
        desktop->bind_resident([resident] {
            if (auto source = resident.lock())
                return source->attach(false, {});
            return integration::PerceptionConnection{};
        });
    }
    const auto profile = impl_->core->session_state_store
                             ? impl_->core->session_state_store->local_profile()
                             : std::optional<std::string>{std::string{}};
    const HostOutcome hosted =
        profile ? impl_->core->host.start(binding, *profile)
                : HostOutcome{false, {"unavailable", "local profile unavailable"}};
    if (!hosted.ok) {
        impl_->publish_host_status(HostStatus::Failed);
        if (impl_->core->model_layer) {
            impl_->core->model_layer->shutdown();
        }
        if (impl_->core->ocr_pipeline)
            impl_->core->ocr_pipeline->stop();
        if (impl_->core->workflow_learning) {
            std::string storage_error;
            (void)impl_->core->workflow_learning->close(storage_error);
        }
        impl_->shutdown_executor(false);
        outcome.error = hosted.error;
        impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
        return outcome;
    }
    // The workflow surface rides the Running host (DEC-023): pinned
    // WorkflowRuntime over the service executor and the primary session,
    // with the bridge as its event store. The desktop atom toolset (DEC-024)
    // is built over the same environment with the shared RULE-05 gate, so
    // ToolCall steps dispatch through the same permission face as the task
    // drivers. A failure here fails start() closed — the workflow faces are
    // core equipment, not optional. With the overlay presenter live (M5-09,
    // DEC-029), the atom overlay feed mirrors the desktop-position actions
    // (upcoming action + target highlight) and the observation debug face
    // onto the overlay surface.
    mirage::integration::AtomOverlayFeed overlay_feed;
    if (impl_->overlay != nullptr) {
        overlay_feed.show_action =
            [overlay = impl_->overlay.get()](const mirage::integration::AtomOverlayAction &action) {
                overlay->show_action(action.hint, action.highlights);
            };
        overlay_feed.show_observation =
            [overlay = impl_->overlay.get()](const mirage::desktop::SemanticSnapshot &snapshot) {
                overlay->show_observation(snapshot);
            };
    }
    auto workflow_desktop = impl_->harness_desktop_context();
    workflow_desktop.overlay = overlay_feed;
    workflow_desktop.gate = [permission = impl_->core->permission](
                                const std::string &capability, const std::string &resource,
                                const mirage::integration::AtomCancelProbe &cancelled) {
        if (!permission) {
            return false; // Fail closed: no controller, no capability use.
        }
        const auto parsed = permission::capability_from_name(capability);
        if (!parsed) {
            return false; // Fail closed: outside the judged vocabulary.
        }
        permission::PermissionRequest request;
        request.capability = *parsed;
        request.resource = resource;
        return permission->authorize(request, cancelled).allowed;
    };
    if (impl_->config.workflow_learning_enabled) {
        const auto directory = impl_->config.workflow_learning_directory.empty()
                                   ? persistence::default_state_directory() / "workflow-learning"
                                   : impl_->config.workflow_learning_directory;
        std::string error;
        impl_->core->workflow_learning = mirage::integration::WorkflowLearningStore::open(
            impl_->core->executor, directory, impl_->config.workflow_learning_max_bytes, error,
            impl_->core->host.agent_identity());
        if (!impl_->core->workflow_learning) {
            impl_->core->host.shutdown();
            if (impl_->core->model_layer)
                impl_->core->model_layer->shutdown();
            if (impl_->core->ocr_pipeline)
                impl_->core->ocr_pipeline->stop();
            if (impl_->core->workflow_learning) {
                std::string storage_error;
                (void)impl_->core->workflow_learning->close(storage_error);
            }
            impl_->shutdown_executor(false);
            outcome.error = {"internal", error};
            impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
            return outcome;
        }
    }
    HostOutcome workflow_surface{false, {"invalid_argument", "workflow tool admission failed"}};
    try {
        impl_->core->workflow_tools = mirage::integration::DesktopAtomToolset::build(
            workflow_desktop, impl_->core->model.deployment_tools.get());
    } catch (...) {
        // Reject the deployment through the usual startup rollback path.
    }
    if (impl_->core->workflow_tools)
        workflow_surface = impl_->core->host.attach_workflow_surface(
            impl_->core->executor, impl_->core->workflow_bridge, impl_->core->workflow_tools,
            impl_->core->workflow_learning ? impl_->core->workflow_learning->binding() : nullptr);
    if (workflow_surface.ok)
        workflow_surface = impl_->restore_workflow_catalog();
    if (!workflow_surface.ok) {
        impl_->core->host.shutdown();
        if (impl_->core->model_layer)
            impl_->core->model_layer->shutdown();
        impl_->publish_host_status(impl_->core->host.status());
        if (impl_->core->ocr_pipeline)
            impl_->core->ocr_pipeline->stop();
        if (impl_->core->workflow_learning) {
            std::string storage_error;
            (void)impl_->core->workflow_learning->close(storage_error);
        }
        impl_->shutdown_executor(false);
        outcome.error = workflow_surface.error;
        impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
        return outcome;
    }

    impl_->publish_host_status(HostStatus::Running);

    {
        std::lock_guard lock(impl_->core->sessions.mutex);
        if (impl_->core->primary_history.empty())
            impl_->core->primary_history = conversation::generate_id();
        impl_->core->sessions.created_at_ms.emplace(impl_->core->primary_history, wall_now_ms());
    }

    if (impl_->config.tray_carrier) {
        impl_->tray = std::make_unique<detail::TrayPresenter>(
            impl_->config.tray_carrier, impl_->core->events.subscribe(128),
            [raw = impl_.get()] {
                raw->product_failed.store(true);
                raw->request_loop_stop();
            },
            impl_->config.tray_icon_path);
    }
    std::string diagnostic;
    impl_->listener = ipc::IpcListener::bind(impl_->socket_path, diagnostic);
    if (!impl_->listener.valid()) {
        impl_->core->host.shutdown();
        impl_->publish_host_status(impl_->core->host.status());
        if (impl_->core->ocr_pipeline)
            impl_->core->ocr_pipeline->stop();
        if (impl_->core->workflow_learning) {
            std::string storage_error;
            (void)impl_->core->workflow_learning->close(storage_error);
        }
        impl_->shutdown_executor(false);
        outcome.error = {"internal", std::move(diagnostic)};
        impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
        return outcome;
    }

    impl_->core->dispatch_environment = std::dynamic_pointer_cast<mira::IEnvironment>(binding);
    if (!detail::start_follow_ups(impl_->core, impl_->config.session_state_directory))
        std::cerr << "mirage-service: follow-up dispatch unavailable\n";
    detail::ServiceLoop::Dependencies dependencies;
    dependencies.listener = &impl_->listener;
    dependencies.max_connections = impl_->config.max_connections;
    dependencies.on_frame = [raw = impl_.get()](std::uint64_t connection_id, std::string payload) {
        raw->handle_frame(connection_id, payload);
    };
    dependencies.on_exit = [raw = impl_.get()] { raw->loop_done.set_value(); };
    auto owned_loop = std::make_unique<detail::ServiceLoop>(std::move(dependencies));
    if (impl_->shutdown_fd >= 0) {
        owned_loop->register_shutdown_fd(impl_->shutdown_fd);
    }
    impl_->loop.store(owned_loop.get(), std::memory_order_release);

    kairo::BlockingWorkerSpec spec;
    spec.name = "mirage-ipc-loop";
    spec.config.thread_name = "mirage-ipc-loop";
    // The executor's blocking worker owns the loop from here on; Impl keeps
    // only the observer pointer above.
    spec.worker = std::move(owned_loop);
    impl_->loop_worker = impl_->core->executor.start_worker(std::move(spec));
    if (!impl_->loop_worker.started()) {
        impl_->loop.store(nullptr, std::memory_order_release);
        impl_->listener.close();
        detail::stop_follow_ups(*impl_->core);
        impl_->core->host.shutdown();
        impl_->publish_host_status(impl_->core->host.status());
        if (impl_->core->ocr_pipeline)
            impl_->core->ocr_pipeline->stop();
        if (impl_->core->workflow_learning) {
            std::string storage_error;
            (void)impl_->core->workflow_learning->close(storage_error);
        }
        impl_->shutdown_executor(false);
        outcome.error = {"internal", "blocking worker start failed: " +
                                         impl_->loop_worker.start_result().message};
        impl_->lifecycle.store(Impl::Lifecycle::Terminal, std::memory_order_release);
        return outcome;
    }

    // The Desktop Overlay pump (M5-09, DEC-029): started last, once every
    // producer it mirrors is live. The executor owns the pump adapter; the
    // presenter stays Impl-owned (the hub hook and the atom feed hold raw
    // pointers into it). An admission failure degrades loudly but does not
    // fail the start: the overlay is a presentation surface, not a
    // capability the service's faces depend on (the DEC-011 loud-degradation
    // posture).
    if (impl_->overlay != nullptr) {
        kairo::BlockingWorkerSpec overlay_spec;
        overlay_spec.name = "mirage-overlay";
        overlay_spec.config.thread_name = "mirage-overlay";
        overlay_spec.worker = std::make_unique<detail::OverlayPumpWorker>(impl_->overlay.get());
        impl_->overlay_worker = impl_->core->executor.start_worker(std::move(overlay_spec));
        if (!impl_->overlay_worker.started()) {
            std::cerr << "mirage-service: overlay worker start failed ("
                      << impl_->overlay_worker.start_result().message
                      << "); the service continues without the overlay surface\n";
            impl_->overlay_worker = kairo::WorkerHandle{};
        }
    }
    impl_->lifecycle.store(Impl::Lifecycle::Running, std::memory_order_release);
    if (impl_->tray) {
        // Registration readiness != worker admission. Gate belongs to Executor.
        kairo::BlockingWorkerSpec pump;
        pump.name = "mirage-tray-carrier";
        pump.config.thread_name = "mirage-tray-carrier";
        struct Pump final : kairo::IBlockingIoWorker {
            detail::TrayPresenter *tray;
            explicit Pump(detail::TrayPresenter *value) : tray(value) {}
            void run(kairo::StopToken stop) override { tray->run(stop); }
            void wakeup() noexcept override { tray->wakeup(); }
        };
        pump.worker = std::make_unique<Pump>(impl_->tray.get());
        impl_->tray_worker = impl_->core->executor.start_worker(std::move(pump));
        kairo::BlockingWorkerSpec actions;
        actions.name = "mirage-tray-actions";
        actions.config.thread_name = "mirage-tray-actions";
        actions.worker = std::make_unique<detail::TrayPresenter::ActionWorker>(
            *impl_->tray,
            [raw = impl_.get()](auto action) { raw->handle_tray_action(std::move(action)); });
        impl_->tray_actions_worker = impl_->core->executor.start_worker(std::move(actions));
        impl_->product_maintenance =
            impl_->core->executor.submit_periodic(500, [raw = impl_.get()] {
                if (raw->product_stopping.load())
                    return;
                // Periodic callbacks may overlap. One maintenance waiter leaves
                // capacity for the workflow drive, monitor and nested observation
                // in the fixed four-worker pool (DEC-069). Skip obsolete ticks;
                // the admitted callback reads current product state on the serial
                // context, so there is no queued state or missed transition.
                if (raw->product_maintenance_active.exchange(true))
                    return;
                struct ReleaseAdmission {
                    std::atomic_bool &active;
                    ~ReleaseAdmission() { active.store(false); }
                } release{raw->product_maintenance_active};
                try {
                    auto reaped = raw->core->executor.submit_on(raw->core->serial, [raw] {
                        if (!raw->product_stopping.load()) {
                            (void)raw->pet_snapshot();
                            if (raw->pet_process) {
                                raw->pet_process->poll();
                                raw->tray->set_pet_state(raw->pet_process->state(),
                                                         raw->pet_process->pid() != 0);
                            } else if (raw->config.pet_expected) {
                                raw->tray->set_pet_state("failed", false);
                            }
                        }
                        if (raw->product_stopping.load() || !raw->config.frontend)
                            return;
                        raw->tray->set_active_work(raw->active_product_work());
                        if (!raw->config.frontend->pid() && raw->product.frontend_ready) {
                            raw->product.frontend_ready = false;
                            raw->publish_host_status(raw->core->host.status());
                        }
                    });
                    reaped.get();
                } catch (...) {
                    raw->product_failed.store(true);
                    raw->request_loop_stop();
                    throw; // Executor periodic failure is the fact source
                }
            });
        std::string failure;
        if (!impl_->product_maintenance.valid())
            failure = "frontend monitor timer admission failed";
        else if (!impl_->tray_worker.started() || !impl_->tray_actions_worker.started())
            failure = "tray worker admission failed";
        else if (!impl_->tray->wait_ready() || !impl_->tray->ready())
            failure = "tray indicator registration failed or timed out";
        else if (impl_->config.open_frontend) {
            auto opened = impl_->core->executor.submit_on(impl_->core->serial, [raw = impl_.get()] {
                std::string open_diagnostic;
                if (!raw->product_open(open_diagnostic))
                    return open_diagnostic;
                return std::string{};
            });
            try {
                failure = opened.get();
            } catch (const std::exception &error) {
                failure = error.what();
            }
        }
        if (!failure.empty()) {
            impl_->request_loop_stop();
            impl_->loop_done_future.get();
            impl_->listener.close();
            impl_->teardown();
            outcome.error = {"unavailable", failure};
            return outcome;
        }
        if (impl_->config.pet) {
            auto opened = impl_->core->executor.submit_on(impl_->core->serial, [raw = impl_.get()] {
                std::string pet_diagnostic;
                const bool ok = raw->pet_process->start(raw->socket_path, pet_diagnostic);
                return ok ? std::string{} : pet_diagnostic;
            });
            try {
                const auto pet_diagnostic = opened.get();
                if (!pet_diagnostic.empty())
                    std::cerr << "mirage-tray: pet unavailable: " << pet_diagnostic << '\n';
            } catch (const std::exception &error) {
                std::cerr << "mirage-tray: pet admission failed: " << error.what() << '\n';
            }
        }
    }
    if (impl_->resident_perception) {
        try {
            auto warm = impl_->core->executor.submit_auto(
                [raw = impl_.get()] { raw->warm_resident_perception(); });
            warm.get();
        } catch (const std::exception &error) {
            std::cerr << "mirage-service: resident perception startup failed: " << error.what()
                      << '\n';
        }
    }
    outcome.ok = true;
    return outcome;
}

ServiceRunReport RuntimeService::run() {
    ServiceRunReport report;
    if (impl_->lifecycle.load(std::memory_order_acquire) != Impl::Lifecycle::Running) {
        report.diagnostic = "service is not running";
        return report;
    }
    // Blocks until the loop exits (shutdown requested via IPC, signal fd,
    // request_shutdown or executor stop), then tears down on this thread.
    impl_->loop_done_future.get();
    impl_->listener.close();
    impl_->teardown();
    return impl_->run_report;
}

} // namespace mirage::runtime
