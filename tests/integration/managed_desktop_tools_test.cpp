// M15-29: run the production Mirage file tool through Mira's managed entry point.
#include "../support/ipc_io.hpp"
#include "../support/scripted_model_provider.hpp"
#include "../support/test.hpp"

#include <mirage/integration/basic_agent_toolset.hpp>
#include <mirage/integration/desktop_atom_toolset.hpp>
#include <mirage/integration/mira_environment_binding.hpp>
#include <mirage/platform/linux/linux_desktop_environment.hpp>

#include <kairo/executor.hpp>
#include <mira/managed_conversation.hpp>

#include <algorithm>
#include <atomic>
#include <fstream>

namespace {
using namespace mira;
namespace integration = mirage::integration;

struct Trial {
    std::atomic_int requests{0}, reads{0}, replies{0};
    std::atomic_bool saw_content{false};
    bool discovery = false;
};

class Reader final : public IModelProvider {
  public:
    Reader(const ModelProfile &profile, Trial &trial) : trial_(trial) {
        reply_.bind_profile(profile);
    }
    const ModelProfile &profile() const override { return reply_.profile(); }
    Result<ModelResponse> infer(const ModelRequest &request, const OperationContext &context,
                                const ProviderInferOptions &options) override {
        auto response = reply_.infer(request, context, options);
        if (!response)
            return response.error();
        const auto tool = [&](std::string_view name) {
            return std::ranges::find(request.tools, name, &ExposedToolSpec::wire_name);
        };
        const auto read = tool("read");
        const int round = ++trial_.requests;
        const int read_round = trial_.discovery ? 3 : 1;
        if ((read != request.tools.end()) != (round >= read_round) ||
            (tool("decide_follow_up") == request.tools.end()) !=
                (profile().capabilities.limits.max_tools_per_request == 4) ||
            tool("write") != request.tools.end() || tool("edit") != request.tools.end() ||
            tool("exec") != request.tools.end() ||
            request.tools.size() > profile().capabilities.limits.max_tools_per_request)
            throw std::runtime_error("unexpected managed tool exposure");
        if (round <= read_round) {
            const auto chosen =
                round == read_round ? read : tool(round == 1 ? "discover_tools" : "load_tools");
            if (chosen == request.tools.end())
                throw std::runtime_error("missing catalog control");
            ToolCallOutput call;
            call.provider_call_id = ProviderToolCallId{"call-" + std::to_string(round)};
            call.tool_id = chosen->tool_id;
            call.provider_name = chosen->wire_name;
            if (round == read_round)
                call.arguments = JsonValue{JsonValue::Object{{"path", "note.txt"}}};
            else if (round == 1)
                call.arguments = JsonValue{JsonValue::Object{{"query", "read"}}};
            else
                call.arguments = JsonValue{JsonValue::Object{{"names", JsonValue::Array{"read"}}}};
            call.arguments_digest = canonical_json_digest(call.arguments);
            response.value().output.clear();
            response.value().output.emplace_back(std::move(call));
        } else {
            for (const auto &input : request.input)
                for (const auto &part : input.content) {
                    const auto *result = std::get_if<ToolResultPart>(&part);
                    if (result && !result->failed &&
                        to_json_string(result->result).find("marker-420") != std::string::npos)
                        trial_.saw_content = true;
                }
        }
        return response;
    }

  private:
    Trial &trial_;
    mirage::testing::ScriptedModelProvider reply_{"done"};
};

void exercise(kairo::Executor &executor, std::size_t slots) {
    const bool discovery = slots <= 10;
    mirage::testing::TempDir workspace, state;
    std::ofstream(workspace.root() / "note.txt") << "marker-420\n";
    Trial trial;
    trial.discovery = discovery;
    namespace linux_backend = mirage::platform::linux_backend;
    auto environment = std::make_shared<linux_backend::LinuxDesktopEnvironment>(
        std::vector{workspace.root()}, linux_backend::X11Options{}, linux_backend::AtspiOptions{},
        linux_backend::ApplicationOptions{}, linux_backend::NotificationsOptions{},
        linux_backend::FilesystemWriteOptions{{workspace.root()}});
    integration::DesktopToolContext desktop;
    desktop.environment = environment;
    desktop.basic_tools.enabled = desktop.basic_tools.exec_enabled = true;
    desktop.basic_tools.workspace = workspace.root();
    desktop.gate = [&](const auto &capability, const auto &resource, const auto &cancel) {
        if (cancel() || capability != "filesystem.read" ||
            resource != (workspace.root() / "note.txt").string())
            return false;
        ++trial.reads;
        return true;
    };
    integration::BasicToolSessionState session;
    auto basic = integration::basic_agent_tool_module(desktop, session, {}, {});
    const auto catalog =
        integration::DesktopAtomToolset::harness_catalog(desktop, {}, {}, std::move(basic));
    PrincipalContext principal;
    principal.tenant_id = TenantId::generate();
    principal.user_id = UserId::generate();
    principal.host_id = HostInstanceId::generate();
    principal.authenticated_at = std::chrono::system_clock::now();
    principal.auth_strength = AuthenticationStrength::Strong;
    principal.identity_version = 1;
    CapabilityGrant grant;
    grant.capability = "mira.interaction.input";
    grant.source = GrantSource::Host;
    grant.version = 1;
    principal.grants.push_back(grant);
    ModelProfile profile;
    profile.id = ModelProfileId::generate();
    profile.display_name = profile.model_selector = "fixture";
    profile.version = {1, 0, 0};
    profile.dialect = ProtocolDialect::OpenAIChatCompletionsV1;
    profile.endpoint_origin = "https://fixture.example";
    profile.api_prefix = "/v1";
    profile.credential = SecretRef{"fixture"};
    profile.capabilities.text =
        profile.capabilities.function_tools = {true, CapabilityEvidence::FixtureVerified, ""};
    profile.capabilities.limits.max_tools_per_request = slots;
    ManagedConversationConfig config{
        .executor = executor,
        .data_directory = state.root(),
        .agent_id = Id128::generate(),
        .route = {principal, "desktop", "local"},
        .session = SessionId::generate(),
        .environment = std::make_shared<integration::MiraEnvironmentBinding>(environment),
        .create_model = [&]() -> Result<std::shared_ptr<IModelProvider>> {
            return std::shared_ptr<IModelProvider>(std::make_shared<Reader>(profile, trial));
        },
        .tools = ManagedToolBinding{
            catalog, [&](const auto &route, auto module, const auto &tool, const auto *) {
                return route.principal.user_id == principal.user_id && module == "mirage.basic" &&
                       (discovery || tool.name == "read");
            }}};
    ConversationChannel channel{[](const auto &) { return true; },
                                [&](const auto &, const auto &reply, const auto &) {
                                    if (reply.text == "done")
                                        ++trial.replies;
                                    return ReplyDelivery::Delivered;
                                }};
    auto opened = ManagedConversation::open(std::move(config), std::move(channel));
    if (!opened) {
        std::fprintf(stderr, "open failed: %s\n", opened.error().safe_message.c_str());
        MIRAGE_CHECK(opened);
        return;
    }
    ConversationMessage message{principal, "input-1", "desktop", "local", "Read note.txt"};
    const auto receive = [&] { return opened.value()->receive(message, make_control_context()); };
    auto first = receive();
    if (!first)
        std::fprintf(stderr, "receive failed: %s\n", first.error().safe_message.c_str());
    MIRAGE_CHECK(first && !first.value().duplicate);
    auto replay = receive();
    MIRAGE_CHECK(replay && replay.value().duplicate);
    MIRAGE_CHECK(opened.value()->close());
    MIRAGE_CHECK(trial.requests == (discovery ? 4 : 2) && trial.saw_content);
    MIRAGE_CHECK(trial.reads == 1 && trial.replies == 1);
    MIRAGE_CHECK(session.observation_of(workspace.root() / "note.txt").has_value());
}
} // namespace

int main() {
    kairo::Executor executor;
    if (!executor.initialize(kairo::ExecutorConfig{}))
        return 1;
    exercise(executor, 64); // Only read granted.
    exercise(executor, 10); // Seven builtins + two controls + read.
    exercise(executor, 4);  // Builtins are also discoverable.
    (void)executor.shutdown(true);
    return mirage::testing::finish("managed_desktop_tools_test");
}
