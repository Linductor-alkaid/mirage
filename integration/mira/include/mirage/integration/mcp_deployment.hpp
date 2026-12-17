#pragma once

#include <memory>
#include <string>
#include <string_view>

namespace kairo {
class Executor;
}

namespace mirage::integration {
struct DeploymentTools;

/// Single-generation service deployment. The Runtime owner revokes before
/// draining dialog drivers, then closes while its executor is still running.
class McpDeployment final {
  public:
    McpDeployment();
    ~McpDeployment();
    [[nodiscard]] std::shared_ptr<const DeploymentTools> open(kairo::Executor &executor,
                                                              std::string_view document,
                                                              std::string_view executable,
                                                              std::string &error);
    void revoke() noexcept;
    [[nodiscard]] bool close();

  private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace mirage::integration
