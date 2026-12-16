#pragma once

#include <mira/tool_catalog.hpp>

namespace mirage::integration {

/// Borrowed during synchronous tool construction only. Each desktop module collects
/// registrations for one admission. Isolated provider fixtures can bind a local registry.
class DesktopToolSink final {
  public:
    enum class ResultShape { Object, String };
    DesktopToolSink(mira::BuiltinToolRegistry &registry) : registry_(&registry) {}
    explicit DesktopToolSink(mira::HostToolModule &module) : module_(&module) {}

    [[nodiscard]] mira::Result<void> register_tool(mira::BuiltinToolSpec spec,
                                                   mira::BuiltinToolHandler handler,
                                                   ResultShape shape = ResultShape::Object) const;

  private:
    mira::HostToolModule *module_ = nullptr;
    mira::BuiltinToolRegistry *registry_ = nullptr;
};

} // namespace mirage::integration
