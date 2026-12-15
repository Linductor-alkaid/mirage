#pragma once

#include <mira/tool_catalog.hpp>

namespace mirage::integration {

/// Borrowed during synchronous tool construction only. The conversation collects
/// registrations for one admission. Isolated provider fixtures can bind a local registry.
class DesktopToolSink final {
  public:
    DesktopToolSink(mira::BuiltinToolRegistry &registry) : registry_(&registry) {}
    explicit DesktopToolSink(mira::HostToolModule &module) : module_(&module) {}

    [[nodiscard]] mira::Result<void> register_tool(mira::BuiltinToolSpec spec,
                                                   mira::BuiltinToolHandler handler) const;

  private:
    mira::HostToolModule *module_ = nullptr;
    mira::BuiltinToolRegistry *registry_ = nullptr;
};

} // namespace mirage::integration
