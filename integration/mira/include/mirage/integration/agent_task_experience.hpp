#pragma once

#include <cstdint>
#include <string>

namespace mirage::integration {

/// Verified desktop process-presence observation. Retains no execution scope
/// or URI from the source task. A URI draft asks for a fresh value at review.
struct AgentApplicationExperience {
    std::string application_id;
    bool uri_handoff = false;
};

struct AgentTaskExperience {
    std::string session_id, turn_id, task_id, event_id;
    std::string outcome;
    std::string goal_digest;
    std::uint64_t model_steps = 0, tool_calls = 0;
    std::string candidate_id;
};

struct AgentWorkflowDraft {
    std::string id, definition_json;
};

/// Compile one verified application step, not the surrounding agent goal.
AgentWorkflowDraft compile_agent_application_draft(const AgentApplicationExperience &);

} // namespace mirage::integration
