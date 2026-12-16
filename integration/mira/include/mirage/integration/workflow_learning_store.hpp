#pragma once

#include <filesystem>
#include <mira/json.hpp>
#include <mira/managed_conversation.hpp>
#include <mira/sqlite_memory_store.hpp>
#include <mirage/integration/agent_task_experience.hpp>
#include <mirage/integration/workflow_learning_memory.hpp>
#include <optional>

namespace kairo {
class Executor;
}
namespace mirage::integration {
/// DEC-146: external process owner. Drain Host/Workflow before close(), and
/// close before Executor shutdown. The facade survives as a closed handle;
/// the SQLite connection and worker do not survive close().
class WorkflowLearningStore final {
  public:
    /// Without a Runtime subject only the independent Workflow binding is available.
    static std::unique_ptr<WorkflowLearningStore>
    open(kairo::Executor &, const std::filesystem::path &directory, std::uint64_t max_bytes,
         std::string &safe_error, std::string agent_subject = {});
    ~WorkflowLearningStore();
    std::shared_ptr<WorkflowLearningMemory> binding() const;
    mira::Result<mira::SqliteMemoryCapacitySnapshot> capacity_snapshot() const;
    bool record_agent_task(const AgentTaskExperience &, std::string &safe_error);
    std::optional<mira::JsonValue> find_agent_task(const std::string &turn_id,
                                                   std::string &safe_error) const;
    std::optional<mira::ConversationToolExperience> tool_experience(const std::string &session_id,
                                                                    const std::string &turn_id,
                                                                    const std::string &event_id,
                                                                    const std::string &user_text,
                                                                    std::string &safe_error) const;
    bool close(std::string &safe_error);

  private:
    std::optional<mira::JsonValue> read_task(const std::string &turn_id, std::string &error,
                                             bool allow_legacy) const;
    class Impl;
    explicit WorkflowLearningStore(std::shared_ptr<Impl>);
    std::shared_ptr<Impl> impl_;
};
} // namespace mirage::integration
