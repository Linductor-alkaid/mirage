#include <mirage/integration/agent_task_experience.hpp>

#include <mira/workflow_compiler.hpp>

#include <algorithm>

namespace mirage::integration {
AgentWorkflowDraft compile_agent_application_draft(const AgentApplicationExperience &experience) {
    const auto &application = experience.application_id;
    if (application.empty() || application.size() > 256 ||
        !std::all_of(application.begin(), application.end(), [](unsigned char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                   c == '.' || c == '_' || c == '-' || c == '!';
        }))
        return {};

    // The key names an independent method for this installed app. Runs,
    // transient references and repeated successes never multiply the draft.
    const auto key = std::string{"mirage.agent.application.v1:"} + application +
                     (experience.uri_handoff ? ":uri" : ":launch");
    const auto identity = mira::digest_string(key).to_string();
    const auto target = mira::WorkflowId::parse(identity.substr(0, 32));
    const auto step_id = mira::StepId::parse(identity.substr(32));
    if (!target || !step_id)
        return {};

    using Json = mira::JsonValue;
    mira::WorkflowTrajectory trajectory;
    trajectory.effective_parameters = Json::Object{};
    trajectory.allowed_policies = {mira::WorkflowPolicy::Strict, mira::WorkflowPolicy::DryRun};
    mira::WorkflowTrajectoryStep step;
    step.source_step_id = *step_id;
    step.name = experience.uri_handoff ? "向指定应用交接链接" : "启动指定应用";
    step.arguments = Json::Object{{"tool", "desktop.application.verified_handoff"},
                                  {"application_id", application}};
    step.verification =
        mira::WorkflowPredicate{"step_result:" + step_id->to_string(),
                                mira::WorkflowPredicateOp::Eq, Json{"application_running"}};
    std::vector<mira::WorkflowParameterCandidate> parameters;
    if (experience.uri_handoff) {
        // A compile-time placeholder defines the scalar's type. Remove the
        // generated default before returning, so the draft holds no URI.
        step.arguments.set("uri", "review-required");
        parameters.push_back({.name = "uri",
                              .step_index = 0,
                              .pointer = "/uri",
                              .provenance = mira::WorkflowCandidateProvenance::Explicit,
                              .observed_values = {Json{"review-required"}}});
    }
    step.raw_arguments = step.arguments;
    trajectory.steps.push_back(std::move(step));
    mira::WorkflowCompileOptions options{
        .workflow_id = *target,
        .name = (experience.uri_handoff ? "链接交接 · " : "应用启动 · ") + application,
        .summary = experience.uri_handoff
                       ? "来自已验证的 Agent 子步骤。审阅时填写链接。现有证据仅覆盖应用运行。"
                       : "来自已验证的 Agent 子步骤。每次运行重新检查应用身份和运行状态。",
        .default_policy = mira::WorkflowPolicy::Strict};
    auto compiled = parameters.empty() ? mira::compile_workflow(trajectory, options)
                                       : mira::compile_workflow(trajectory, options, parameters);
    if (!compiled)
        return {};
    for (auto &parameter : compiled.value().parameters) {
        parameter.required = true;
        parameter.default_value = Json{};
    }
    if (!mira::validate_workflow_definition(compiled.value()))
        return {};
    return {target->to_string(),
            mira::canonical_json_string(mira::workflow_definition_to_json(compiled.value()))};
}
} // namespace mirage::integration
