#pragma once

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include <mirage/desktop/frontend_process.hpp>
#include <mirage/desktop/overlay_carrier.hpp>
#include <mirage/desktop/tray_carrier.hpp>
#include <mirage/desktop/visual_reference_registry.hpp>
#include <mirage/integration/desktop_tool_context.hpp>
#include <mirage/integration/mira_adapter.hpp>
#include <mirage/integration/model_layer.hpp>
#include <mirage/runtime/ipc/protocol.hpp>
#include <mirage/runtime/mira_host.hpp>
#include <mirage/runtime/permission/confirmation_hub.hpp>
#include <mirage/runtime/permission/permission.hpp>

namespace mirage::runtime {

/// Identity of the Mirage background runtime service (design doc section
/// 12); reported by the CLI --version surface.
struct ServiceInfo {
    std::string name;
    bool background_capable = false;
};

ServiceInfo runtime_service_info();

/// Platform credential write result; no platform or persistence types cross
/// the Runtime Service public configuration boundary.
struct CredentialWriteResult {
    bool ok = false;
    std::string error;
};

/// Configuration of the Mirage background runtime service (design doc
/// section 12, DEC-007). Every bound carries a capacity or budget: the
/// registry, the step count, the step wall clock and the per-step result
/// size all reject or truncate explicitly instead of growing without bound.
struct ServiceConfig {
    // DEC-045 product embedding. Null keeps the headless developer host.
    std::shared_ptr<desktop::TrayCarrier> tray_carrier;
    std::shared_ptr<desktop::FrontendProcess> frontend;
    std::shared_ptr<desktop::FrontendProcess> pet;
    /// DEC-092: native product expects a pet even when discovery failed.
    /// Headless callers leave false; availability differs from status projection.
    bool pet_expected = false;
    bool open_frontend = true;
    std::string tray_icon_path;
    /// DEC-038: finite platform save/remove, called only by the serialized
    /// Executor handler. Empty value removes; failure does not activate a new ref.
    std::function<CredentialWriteResult(const std::string &, const std::string &)> credential_write;
    /// Local IPC endpoint. Empty selects the DEC-007 default
    /// ($XDG_RUNTIME_DIR/mirage/mirage-service.sock with a /tmp fallback).
    std::string socket_path;
    /// Product version reported by hello (set by the embedding executable).
    std::string mirage_version;
    HostConfig host;
    /// Executor async pool size for the service process; 0 lets the executor
    /// adapt. The service owns this process's only Executor instance
    /// (EXEC-01). The pool is FIXED at this size (min = max): the floor
    /// covers the pinned workflow drive structure (DEC-024) — one async
    /// drive occupies a worker for the run's duration while its step monitor
    /// and the nested tool-dispatch / verification observations each need a
    /// worker of their own — and an adaptive minimum would start the pool
    /// under-provisioned on a small machine, deadlocking the first ToolCall
    /// run.
    std::size_t executor_threads = 4;
    std::size_t max_connections = 16;
    std::size_t max_steps_per_task = 64;
    std::size_t max_task_records = 256;
    /// DEC-101: zero removes the session count limit. Nonzero values opt in
    /// to an explicit capacity, including the primary session.
    std::size_t max_sessions = 0;
    /// Upper bound for one session.history response; larger requested limits
    /// are clamped to it.
    std::size_t max_history_entries = 200;
    /// Workflow catalog capacity (DEC-023): workflow.save refuses new ids at
    /// the bound instead of growing without bound; saves and publishes of a
    /// known id are upserts that do not grow the registry.
    std::size_t max_workflow_definitions = 128;
    /// Workflow run registry capacity (DEC-023): workflow.run first evicts
    /// the oldest entries whose pinned state is terminal, then refuses
    /// admission with the stable `unavailable` error at the bound.
    std::size_t max_workflow_runs = 256;
    /// Capacity of one connection's bounded event queue (DEC-012 decision
    /// 5, drop-oldest). Overflowing surfaces as an `events.overflow` marker
    /// instead of growing without bound; snapshots remain the source of
    /// truth.
    std::size_t event_queue_capacity = 256;
    /// Upper bound for one process.execute step (client-requested budgets
    /// are clamped to it). Filesystem reads are bounded by their provider
    /// contract, not by this value.
    std::chrono::milliseconds step_timeout{30000};
    /// Cap for one step's structured result carried back by task.inspect.
    std::size_t max_result_bytes = 8192;
    /// Upper bound for waiting on one serialized host command (for example
    /// in teardown cancels).
    std::chrono::milliseconds command_wait{4000};
    /// Desktop permission policy judged before every desktop action
    /// (RULE-05, DEC-010). Defaults keep the M1 development topology
    /// working: filesystem.read and process.execute allowed, everything
    /// else denied.
    permission::PermissionPolicy permission_policy;
    /// Confirmation hook for Confirm rules (DEC-010). Null selects the
    /// fail-closed DenyAllConfirmation; the service only keeps this handle,
    /// so the pointed-to handler must outlive every run() of this service.
    std::shared_ptr<permission::ConfirmationHandler> confirmation;
    /// IPC async confirmation surface (DEC-020, M5-03): when set, Confirm
    /// rules resolve through the hub — a bounded wait broadcast to
    /// subscribed clients as permission.request events and answered via the
    /// permission.respond / permission.list request face — and hello
    /// advertises the `permissions` capability. Mutually exclusive with
    /// `confirmation` (start() fails closed when both are set); the hub's
    /// wait budget must be positive. The service keeps the handle, so the
    /// hub must outlive every run() of this service.
    std::shared_ptr<permission::AsyncConfirmationHub> confirmation_hub;
    /// Directory of the Runtime Recovery State file (design doc section 16,
    /// DEC-011, file name "task-recovery.json"). Empty selects the
    /// persistence module's default state directory.
    std::filesystem::path recovery_directory;
    /// Visual reference registry the desktop.observe face projects the
    /// visual generation from (DEC-026, M5-06). Non-owning; must outlive
    /// every run() of this service. Null keeps the visual component dark:
    /// a desktop.observe request asking for it fails closed with the stable
    /// `unavailable` error (DEC-016 decision 2 — the surface is never
    /// claimed that is not wired). A configured pet owner additionally requires
    /// a fresh visual pipeline capture; a cached generation alone cannot prove
    /// exclusion preceded capture (DEC-103).
    mirage::desktop::VisualReferenceRegistry *visual_registry = nullptr;
    /// DEC-057: explicit local PP-OCR artifact manifest. Empty disables OCR;
    /// unavailable build/resources fail start instead of claiming perception.
    std::filesystem::path ocr_manifest;
    /// DEC-153: product-owned bundled resources. Ignore saved path overrides and
    /// reject IPC path changes; function preferences remain independently writable.
    bool managed_vision_resources = false;
    /// DEC-118: continuous perception sampling period in milliseconds.
    /// Linux defaults to 200ms (DEC-128); explicit 0 retains the legacy
    /// 250ms fallback. Accepted periods are 100–1000ms. Target rates are
    /// configuration, not a platform-independent realtime guarantee.
#ifdef _WIN32
    int perception_sample_period_ms = 0;
#else
    int perception_sample_period_ms = 200;
#endif
    /// DEC-128: production Linux profile; Windows retains the legacy default
    /// pending its target-platform gate. 0 disables deferral on the legacy route.
#ifdef _WIN32
    int perception_recognition_refresh_ms = 0;
    bool perception_object_tracking = false;
    bool perception_async_recognition = false;
#else
    int perception_recognition_refresh_ms = 5000;
    bool perception_object_tracking = true;
    bool perception_async_recognition = true;
#endif
    /// DEC-152: bounded temporal selection experiment; requires layered sampling.
    bool perception_temporal_motion = false;
    /// Model layer configuration (DEC-027, M5-06): when `enabled` and valid,
    /// start() assembles the pinned model stack and the session.chat dialog
    /// face is served (hello `chat` = true). An enabled-but-invalid config
    /// fails start() closed; a disabled config keeps the face dark
    /// (`unavailable`, hello without the `chat` member).
    /// Filesystem read roots mirror (M5-07 policy face): populated by the
    /// embedding from settings/flags so policy.get reports the live resource
    /// scope; the roots themselves apply to the bound provider at start.
    std::vector<std::string> read_roots;
    /// Settings write-back directory / file name (DEC-011 Desktop
    /// Permissions entry, M5-07): policy.set persists the merged document
    /// here. Empty directory disables write-back (tests).
    std::filesystem::path settings_directory;
    std::string settings_file_name = "service.json";
    /// When false, policy.set stays live-only and never writes the settings
    /// document (tests).
    bool persist_settings = true;
    /// Session state persistence (M5-08, DEC-021 backlog ①): directory of
    /// the per-session `sessions/<id>.json` documents (DEC-101). Empty selects
    /// the DEC-011 default state directory (the recovery document's sibling).
    std::filesystem::path session_state_directory;
    /// DEC-151: durable workflow heads and latest publications, independent of Run recovery.
    bool persist_workflow_state = true;
    std::filesystem::path workflow_state_directory;
    /// M10-06 (DEC-095): controlled storage root for retained command
    /// output (basic agent tools). Empty keeps exec preview-only — the
    /// retention seam stays dark and `read` refuses output_ref arguments.
    std::filesystem::path basic_output_directory;
    /// M10-08 (DEC-095): enablement and budgets of the basic agent tools.
    /// The embedding decides (settings file / flags); default-off keeps the
    /// product tool surface unchanged.
    mirage::integration::BasicAgentToolsOptions basic_tools;
    /// When false, the session state document is neither persisted nor
    /// hydrated (tests).
    bool persist_session_state = true;
    /// DEC-146: metadata learning is on by default. Empty directory selects
    /// workflow-learning under the state directory. False performs no open.
    bool workflow_learning_enabled = true;
    std::filesystem::path workflow_learning_directory;
    std::uint64_t workflow_learning_max_bytes = 64ULL * 1024ULL * 1024ULL;
    mirage::integration::ModelLayerConfig model;
    /// DEC-161 local, signed deployment. Never projected to IPC or model settings.
    std::optional<std::string> mcp_deployment_json;
    /// Explicit local process permission, independent of the signed tool listing.
    std::string mcp_executable;
    std::string model_catalog_json; ///< DEC-037: bounded settings document with models catalog
    /// Optional scripted-provider seam (DEC-027): when set, the model layer
    /// serves the gateway through this provider instead of the pinned socket
    /// stack (tests / embedded transports). The type is a Mirage-owned
    /// opaque carrier — no pinned type crosses this header.
    std::shared_ptr<mirage::integration::ModelProviderOverride> model_provider_override;
    /// Desktop Overlay carrier (M5-09, DEC-029): when set, the service
    /// hosts the overlay surface on an Executor blocking worker and drives
    /// it from the task execution flow (event subscription + the desktop
    /// atom feed + the confirmation hub hook). Null keeps the surface dark:
    /// the service behaves exactly as before this field existed.
    std::shared_ptr<mirage::desktop::OverlayCarrier> overlay_carrier;
    /// Observation debug face of the overlay (semantic snapshot nodes as
    /// boxes, DEC-029 decision 7). Only effective with `overlay_carrier`.
    bool overlay_debug = false;
    /// Persist terminal task records across service restarts (M1-07). The
    /// file is written on every task settlement and at the end of the
    /// ordered teardown, and terminal records are hydrated back into the
    /// registry on start(). Tests that assert exact task-set contents
    /// should point recovery_directory at a fresh temp directory.
    bool persist_recovery_state = true;
};

/// Outcome of one service run(). `clean` mirrors the ordered-shutdown
/// report of the hosted Mira instance; transport teardown problems surface
/// in `diagnostic`.
struct ServiceRunReport {
    bool clean = false;
    std::string diagnostic; ///< meaningful only when clean is false
    HostShutdownReport host_shutdown;
};

/// Long-running host for the pinned Mira instance plus the Local IPC server
/// (design doc section 12, DEC-007).
///
/// Process shape: the service owns this process's only kairo::Executor
/// instance (EXEC-01). The IPC accept/read/write loop runs on an Executor
/// blocking I/O worker; every MiraHost operation is serialized through one
/// Executor SerialExecutionContext (the single-owner discipline MiraHost
/// requires); M1 task drivers run as cancellable executor tasks that post
/// their host operations onto the same serial context.
///
/// Threading: start()/run() are called on the service's owning thread;
/// run() blocks it until shutdown is requested, then performs the ordered
/// teardown on that thread. request_shutdown() is safe from any thread.
/// Signal paths must not call it directly (not async-signal-safe); they use
/// register_shutdown_fd() with a self-pipe instead. After run() returns the
/// instance is terminal, like a shut-down MiraHost: a restart needs a new
/// instance.
class RuntimeService {
  public:
    explicit RuntimeService(ServiceConfig config = {});
    ~RuntimeService();
    RuntimeService(const RuntimeService &) = delete;
    RuntimeService &operator=(const RuntimeService &) = delete;

    /// Resolved IPC endpoint; valid after construction.
    const std::string &socket_path() const;

    /// Prepares the executor, binds the desktop environment through the
    /// hosted Mira instance, opens the IPC listener and begins serving.
    /// Fails closed on any error and records a terminal Failed state.
    HostOutcome start(std::shared_ptr<mirage::integration::DesktopEnvironmentBinding> binding);

    /// Serves until shutdown is requested (request_shutdown(), a
    /// registered shutdown fd or a service.shutdown IPC request), then
    /// performs the ordered teardown: stop accepting, cancel in-flight task
    /// drivers, drain the executor, shut the hosted Mira instance down and
    /// remove the socket file.
    ServiceRunReport run();

    /// Requests shutdown; safe from any thread, never from a signal handler.
    void request_shutdown();
    /// Supervisor-only desktop emergency stop, safe from a non-signal context.
    /// Resume refuses active/dirty input and invalidates old observations.
    void request_desktop_takeover();
    bool resume_desktop();

    /// Registers a pipe (or similar) file descriptor whose readability
    /// triggers shutdown; the signal self-pipe path for mirage-service. The
    /// descriptor is not owned and must stay open until run() returns. Must
    /// be called before start().
    void register_shutdown_fd(int fd);

    /// Identity reported by hello requests.
    ipc::ServiceIdentity identity() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace mirage::runtime
