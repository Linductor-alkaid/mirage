#pragma once

#include <mira/tool_catalog.hpp>

#include <mirage/desktop/cancellation.hpp>
#include <mirage/desktop/filesystem_provider.hpp>
#include <mirage/integration/desktop_tool_context.hpp>

#include <filesystem>
#include <memory>
#include <optional>

namespace mirage::integration {

/// Session-scoped observation record of the basic agent tools (DEC-095
/// decision 3): the host holds what the model actually saw — version facts
/// plus the observed byte ranges — so a write/edit presents provider-
/// verifiable authorization instead of model-claimed "already read" state.
/// Bounded to kMaxEntries files per session (least recently used evicted;
/// eviction simply forces a re-read).
class BasicToolSessionState {
  public:
    static constexpr std::size_t kMaxEntries = 128;

    BasicToolSessionState();
    ~BasicToolSessionState();
    BasicToolSessionState(const BasicToolSessionState &) = delete;
    BasicToolSessionState &operator=(const BasicToolSessionState &) = delete;

    /// Replaces the record for `path` with a full observation of freshly
    /// committed content (DEC-095: a successful write/edit updates the
    /// observation without a mechanical re-read).
    void remember_full(const std::filesystem::path &path,
                       const mirage::desktop::FileVersion &version);

    /// Folds one windowed read into the record: a version change resets the
    /// ranges (the file was replaced under us), a matching version extends
    /// them. `full` marks an eof window over a digestable file.
    void record_window(const std::filesystem::path &path,
                       const mirage::desktop::FileVersion &version, bool full,
                       const mirage::desktop::ObservedByteRange &range);

    /// The record for `path`, or nullopt; touches the LRU clock.
    [[nodiscard]] std::optional<mirage::desktop::FileObservation>
    observation_of(const std::filesystem::path &path) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// DEC-161: the catalog borrows the session, decorated handlers and desktop
/// providers. Keep them alive until all views close. Returns null for no tools. `read` needs a
/// windowed-read provider, `write`/`edit` need write/edit capabilities (an
/// empty write scope reports no capability at all), `exec` needs a process
/// provider with working-directory support plus an enabled workspace.
/// Permission judgement rides the same gate seam as the desktop atoms
/// (filesystem.read / filesystem.write / process.execute); the short ASCII
/// names pass the pinned hosted-name check and the alias provider
/// unchanged, so history and replay stay canonical. `cancel` is the
/// owning turn's cancellation (M10-08): exec tears its process group down
/// and file commits observe it at their pre-commit points.
[[nodiscard]] std::shared_ptr<const mira::ToolCatalog>
basic_agent_tool_catalog(const DesktopToolContext &desktop, BasicToolSessionState &session,
                         const BasicAgentToolsOptions &options,
                         const mirage::desktop::CancelToken &cancel, const Decorator &decorate);

/// `full_access` binds the toolset to the session access mode (DEC-080):
/// `read` is exposed in every agent-capable mode, while the state-changing
/// `write` / `edit` / `exec` are only exposed when the turn runs with full
/// access — a read-only session never sees them at all.
/// Registration failure throws; callers settle it as a failed turn.
[[nodiscard]] std::shared_ptr<mira::BuiltinToolRegistry>
basic_agent_tool_view(const DesktopToolContext &desktop, BasicToolSessionState &session,
                      const BasicAgentToolsOptions &options,
                      const mirage::desktop::CancelToken &cancel, const Decorator &decorate,
                      bool full_access);

} // namespace mirage::integration
