#pragma once

#include <kairo/stop_token.hpp>

#include <future>
#include <memory>
#include <string>

#include "service_core.hpp"

namespace mirage::runtime::detail {

/// Serial lane. A queued cancellation bypasses the worker's settlement path.
HostOutcome cancel_dialog_driver(const std::shared_ptr<ServiceCore> &core,
                                 const std::string &session, const std::string &turn);

/// External owner only, after stopping intake. Request every stop before
/// waiting for queued dialog settlement. The owner still consumes all futures.
bool stop_drivers(const std::shared_ptr<ServiceCore> &core,
                  const decltype(ServiceCore::drivers) &drivers);

/// Body of one M1 task driver, running as a cancellable executor task
/// (DEC-007 item 5/7). Walks the task's scripted steps in order; every
/// desktop action is bracketed with the host operation surface
/// (begin_operation / admit_operation_completion posted onto the service's
/// serial context) so it enters the pinned control plane with an operation
/// id, and the structured Provider result is recorded per step. The first
/// failed step settles the task as failed (fail-fast); cooperative
/// cancellation is observed between steps. The function never throws:
/// unexpected failures are recorded on the task and settle it failed, and
/// the pinned task state stays authoritative via MiraHost.
void run_driver(kairo::StopToken stop_token, std::shared_ptr<ServiceCore> core,
                std::string task_id);

/// Publishes one `task.updated` snapshot for the task (DEC-012 decision 3).
/// Serial-context only: reads the registry record and, for a task that has
/// not settled, the live pinned progress (the same projection task.inspect
/// reports), then hands the snapshot to the service's event hub.
void publish_task_updated(const std::shared_ptr<ServiceCore> &core, const std::string &task_id);

/// Driver-thread entry: posts the publish onto the serial context so event
/// publication order matches the serialized service state changes. The
/// publish is a notification, not a reliable delivery (DEC-012 decision 4):
/// a rejected, drained or late post is dropped instead of blocking the
/// driver.
void publish_task_updated_best_effort(const std::shared_ptr<ServiceCore> &core,
                                      const std::string &task_id);

/// Driver-thread entry for a raised permission confirmation (DEC-020): the
/// same serial-domain best-effort publish discipline as the task snapshot,
/// so the permission.request broadcast keeps the established event ordering
/// and backpressure semantics. A dropped publish is covered by the
/// permission.list snapshot (the hub's pending set stays authoritative).
void publish_permission_request_best_effort(const std::shared_ptr<ServiceCore> &core,
                                            ipc::PermissionRequestedEvent event);

/// Worker-thread-safe session state persist (M5-08, DEC-021 backlog ①):
/// snapshots the session registry, dialog threads and raw journal appends
/// into the state document. Called after journal appends; never throws.
persistence::SaveResult persist_session_state(const std::shared_ptr<ServiceCore> &core,
                                              const std::string &omit_session = {},
                                              bool keep_identity = false,
                                              bool caller_holds_state_lock = false,
                                              const std::string &only_session = {},
                                              const DialogTurnRecord *terminal = nullptr,
                                              const DialogTurnRecord *append = nullptr);

/// Driver-thread entry for the DEC-021 session event set (session.updated /
/// session.message / session.turn / session.output): the same serial-domain
/// best-effort publish discipline as the task snapshot. A dropped publish is
/// covered by the snapshot faces (session.list / session.history), which
/// stay the source of truth.
void publish_session_event_best_effort(const std::shared_ptr<ServiceCore> &core,
                                       ipc::EventPayload event);

/// Consumes a settled best-effort future, swallowing its exception: the
/// observable task state lives in the pinned runtime, and settlement
/// failures (for example, cancelling an already cancelled task) must not
/// kill the caller (the shared driver/teardown discipline).
template <typename T> void consume_best_effort(std::future<T> future) {
    try {
        if (future.valid()) {
            (void)future.get();
        }
    } catch (const std::exception &) {
    } catch (...) {
    }
}

} // namespace mirage::runtime::detail
