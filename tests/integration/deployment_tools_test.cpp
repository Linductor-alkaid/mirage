#include "../support/fake_desktop_environment.hpp"
#include "../support/scripted_model_provider.hpp"
#include "../support/test.hpp"
#include "host_tool_fixture.hpp"
#include "signed_listing.hpp"
#include <algorithm>
#include <kairo/executor.hpp>
#include <mira/adapters/net/mcp_http_session.hpp>
#include <mira/adapters/net/openssl_module_verifier.hpp>
#include <mira/adapters/net/socket_transport.hpp>
#include <mirage/integration/desktop_atom_toolset.hpp>
#include <mirage/integration/model_layer.hpp>
#include <stdexcept>

namespace {
using namespace mira;
using namespace mira::adapters::net;
namespace integration = mirage::integration;
using integration::DesktopAccess;

struct Reader final : IModelProvider {
    mirage::testing::ScriptedModelProvider reply{"done"};
    bool visible = true, desktop = true, received = false;
    const ModelProfile &profile() const override { return reply.profile(); }
    Result<ModelResponse> infer(const ModelRequest &request, const OperationContext &context,
                                const ProviderInferOptions &options) override {
        auto result = reply.infer(request, context, options);
        const auto find = [&](std::string_view name) {
            return std::ranges::find(request.tools, name, &ExposedToolSpec::wire_name);
        };
        auto remote = find("remote_read");
        MIRAGE_CHECK((remote != request.tools.end()) == visible);
        MIRAGE_CHECK((find("desktop_window_front") != request.tools.end()) == desktop);
        MIRAGE_CHECK(find("hidden") == request.tools.end());
        if (!result || remote == request.tools.end())
            return result;
        if (reply.calls() == 1) {
            ToolCallOutput call;
            call.provider_call_id.value = "read-1";
            call.tool_id = remote->tool_id;
            call.provider_name = remote->wire_name;
            call.arguments = JsonValue{JsonValue::Object{}};
            call.arguments_digest = digest_string(to_json_string(call.arguments));
            result.value().output.clear();
            result.value().output.emplace_back(std::move(call));
        } else {
            for (const auto &item : request.input)
                for (const auto &part : item.content)
                    if (const auto *tool = std::get_if<ToolResultPart>(&part);
                        tool && !tool->failed && tool->result.find("remote"))
                        received = true;
        }
        return result;
    }
};

void check_boundaries() {
    using namespace mira::testing;
    auto make = [](std::string name, ActionRisk risk, std::string spoof = {}) {
        auto module = native_module(
            [](const auto &, const auto &) -> Result<JsonValue> {
                return JsonValue{JsonValue::Object{}};
            },
            std::move(name));
        module.manifest.tools.front().side_effect = risk;
        auto trust = native_trust();
        if (!spoof.empty()) {
            module.manifest.module_id = spoof;
            trust.host_provided_allowlist = {spoof};
        }
        return ToolCatalog::create(trust, {std::move(module)});
    };
    using Atoms = integration::DesktopAtomToolset;
    auto allow = [](auto, const auto &, const auto *) { return true; };
    integration::DesktopToolContext empty;
    integration::DeploymentTools binding;
    binding.authorize_workflow = allow;
    for (const std::string name : {"desktop.window.front", "desktop_window_front", "read", "exec",
                                   "spoof", "workflow_spoof", "workflow.fake"}) {
        auto source = make(name, ActionRisk::R0ReadOnly,
                           name == "spoof"            ? "mirage.basic"
                           : name == "workflow_spoof" ? "mirage.workflow"
                                                      : "");
        MIRAGE_CHECK(source);
        if (!source)
            continue;
        binding.catalog = source.value();
        MIRAGE_CHECK(Atoms::build(empty, &binding)->exposed_atoms().empty());
        MIRAGE_CHECK(Atoms::harness_view({}, true, source.value(), allow)->exposed_tools().empty());
    }
    // A catalog is shared by dialog and Workflow. Even hidden members must be safe
    // before the model adapter folds punctuation or discovery selects a page.
    for (const auto *name : {"decide_follow_up", "decide.follow-up", "wait", "spawn-agent",
                             "memory.result", "request.user_input", "run_workflow"}) {
        const auto shadow = make(name, ActionRisk::R0ReadOnly);
        MIRAGE_CHECK(!shadow && shadow.error().code == ErrorCode::AlreadyExists);
    }
    auto write = make("store_status", ActionRisk::R3Sensitive);
    MIRAGE_CHECK(write);
    if (write) {
        binding.catalog = write.value();
        MIRAGE_CHECK(Atoms::build(empty, &binding)->exposed_atoms().empty());
        MIRAGE_CHECK(Atoms::harness_view({}, false, write.value(), allow)->exposed_tools().empty());
        MIRAGE_CHECK(Atoms::harness_view({}, true, write.value(), allow)->exposed_tools().size() ==
                     1);
    }
}

void check_discovery_aliases() {
    using namespace mira::testing;
    using Atoms = integration::DesktopAtomToolset;
    int calls = 0;
    auto module = native_module(
        [&](const auto &, const auto &) -> Result<JsonValue> {
            ++calls;
            return JsonValue{JsonValue::Object{}};
        },
        "remote.inspect");
    module.manifest.tools.front().side_effect = ActionRisk::R0ReadOnly;
    // Sorted names place the two aliases on opposite sides of the discovery page limit.
    for (int i = 0; i < 33; ++i) {
        auto extra = module.manifest.tools.front();
        extra.name = i == 32 ? "remote_inspect" : "remote.status" + std::to_string(i);
        module.handlers.emplace(extra.name, module.handlers.begin()->second);
        module.manifest.tools.push_back(std::move(extra));
    }
    const auto catalog = ToolCatalog::create(native_trust(), {std::move(module)}).value();
    bool refused = false;
    try {
        (void)Atoms::harness_view({}, true, catalog,
                                  [](auto, const auto &, const auto *) { return true; });
    } catch (const std::runtime_error &) {
        refused = true;
    }
    MIRAGE_CHECK(refused && calls == 0);
    integration::DeploymentTools binding;
    binding.catalog = catalog;
    binding.authorize_workflow = [](auto, const auto &, const auto *) { return true; };
    MIRAGE_CHECK(
        Atoms::build(integration::DesktopToolContext{}, &binding)->exposed_atoms().size() == 34);
    for (const std::string allowed : {"remote.inspect", "remote_inspect"}) {
        auto view =
            Atoms::harness_view({}, true, catalog, [allowed](auto, const auto &tool, const auto *) {
                return tool.name == allowed || tool.name.starts_with("remote.status");
            });
        const auto tools = view->exposed_tools();
        MIRAGE_CHECK(tools.size() == 33 &&
                     std::ranges::find(tools, allowed, &ExposedToolSpec::wire_name) != tools.end());
    }
    bool first = true, second = false;
    auto grant = [&](auto, const auto &tool, const auto *) {
        return tool.name == "remote.inspect" ? first : tool.name != "remote_inspect" || second;
    };
    auto live = Atoms::harness_view({}, true, catalog, grant);
    MIRAGE_CHECK(live->exposed_tools().size() == 33);
    second = true;
    MIRAGE_CHECK(live->exposed_tools().size() == 33);
    first = false;
    MIRAGE_CHECK(live->exposed_tools().size() == 32);
    auto next = Atoms::harness_view({}, true, catalog, grant);
    const auto tools = next->exposed_tools();
    const auto found = std::ranges::find(tools, "remote_inspect", &ExposedToolSpec::wire_name);
    MIRAGE_CHECK(tools.size() == 33 && found != tools.end());
    if (found == tools.end())
        return;
    ToolProposal proposal;
    proposal.provider_call_id = ProviderToolCallId{"late-grant"};
    proposal.tool_id = found->tool_id;
    proposal.wire_name = found->wire_name;
    proposal.tool_version = found->version;
    proposal.arguments = JsonValue{JsonValue::Object{}};
    proposal.arguments_digest = canonical_json_digest(proposal.arguments);
    proposal.operation_id = OperationId::generate();
    auto denied = live->execute(proposal, make_control_context());
    MIRAGE_CHECK((!denied || denied.value().failed) && calls == 0);
    proposal.operation_id = OperationId::generate();
    auto accepted = next->execute(proposal, make_control_context());
    MIRAGE_CHECK(accepted && !accepted.value().failed && calls == 1);
}

void check_workflow_grants() {
    using namespace mira::testing;
    using Atoms = integration::DesktopAtomToolset;
    int calls = 0;
    auto module = native_module([&](const auto &, const auto &) -> Result<JsonValue> {
        ++calls;
        return JsonValue{JsonValue::Object{}};
    });
    module.manifest.tools.front().side_effect = ActionRisk::R0ReadOnly;
    integration::DesktopToolContext desktop;
    integration::DeploymentTools binding;
    binding.catalog = ToolCatalog::create(native_trust(), {std::move(module)}).value();
    binding.authorize = [](auto, auto, const auto &, const auto *) { return true; };
    MIRAGE_CHECK(Atoms::build(desktop, &binding)->exposed_atoms().empty());
    bool visible = true, execute = false;
    int checks = 0;
    binding.authorize_workflow = [&](auto, const auto &, const auto *args) {
        if (args)
            ++checks;
        return visible && (!args || execute);
    };
    auto view = Atoms::build(desktop, &binding)->registry();
    const auto tools = view->exposed_tools();
    MIRAGE_CHECK(tools.size() == 1);
    if (tools.empty())
        return;
    ToolProposal proposal;
    proposal.provider_call_id = ProviderToolCallId{"workflow"};
    proposal.tool_id = tools.front().tool_id;
    proposal.wire_name = tools.front().wire_name;
    proposal.tool_version = tools.front().version;
    proposal.arguments = JsonValue{JsonValue::Object{}};
    proposal.arguments_digest = canonical_json_digest(proposal.arguments);
    proposal.operation_id = OperationId::generate();
    proposal.has_side_effects = tools.front().has_side_effects;
    auto denied = view->execute(proposal, make_control_context());
    MIRAGE_CHECK((!denied || denied.value().failed) && calls == 0 && checks > 0);
    execute = true;
    checks = 0;
    proposal.operation_id = OperationId::generate();
    auto allowed = view->execute(proposal, make_control_context());
    MIRAGE_CHECK(allowed && !allowed.value().failed && calls == 1 && checks >= 2);
    visible = false;
    MIRAGE_CHECK(view->exposed_tools().empty());
    proposal.operation_id = OperationId::generate();
    auto revoked = view->execute(proposal, make_control_context());
    MIRAGE_CHECK((!revoked || revoked.value().failed) && calls == 1);

    desktop.environment = std::make_shared<mirage::testing::FakeDesktopEnvironment>();
    const auto local = Atoms::build(desktop)->registry()->exposed_tools();
    MIRAGE_CHECK(!local.empty());
    if (local.empty())
        return;
    auto duplicate = native_module(
        [](const auto &, const auto &) -> Result<JsonValue> {
            return JsonValue{JsonValue::Object{}};
        },
        local.front().wire_name);
    binding.catalog = ToolCatalog::create(native_trust(), {std::move(duplicate)}).value();
    bool refused = false;
    try {
        (void)Atoms::build(desktop, &binding);
    } catch (const std::runtime_error &) {
        refused = true;
    }
    MIRAGE_CHECK(refused);
}

void exercise(kairo::Executor &executor, McpHttpSession &session) {
    using namespace mira::testing;
    OpenSslModuleVerifier verifier(
        OpenSslModuleVerifier::PublicKeys{{"fixture", listing_public_key}});
    ModuleTrustConfig trust;
    trust.trusted_out_of_process_signers = {"fixture"};
    trust.verifier = &verifier;
    McpAdmissionOptions options;
    options.module_id = "fixture.mcp";
    options.signer = "fixture";
    options.signature_algorithm = "ed25519";
    options.signature = listing_signature;
    options.resources = {1, 4096};
    auto catalog = ToolCatalog::create(trust, {}, {session.source(executor, options)});
    MIRAGE_CHECK(catalog);
    if (!catalog)
        return;
    bool enabled = false;
    const auto project = [&] {
        return integration::DesktopAtomToolset::harness_view(
            {}, false, catalog.value(), [&](auto, const auto &member, const auto *) {
                return enabled && member.name == "remote_read";
            });
    };
    const auto empty = project();
    enabled = true;
    MIRAGE_CHECK(empty->exposed_tools().empty());
    const auto active = project();
    MIRAGE_CHECK(active->exposed_tools().size() == 1);
    enabled = false;
    MIRAGE_CHECK(active->exposed_tools().empty());
    enabled = true;
    MIRAGE_CHECK(active->exposed_tools().size() == 1);
    MIRAGE_CHECK(empty->exposed_tools().empty());
    bool granted = true;
    int argument_checks = 0;
    auto tools = std::make_shared<integration::DeploymentTools>();
    tools->catalog = catalog.value();
    integration::ModelLayerConfig config;
    config.enabled = true;
    config.model_selector = "fixture";
    config.endpoint_origin = "https://fixture.example";
    config.deployment_tools = tools;
    std::string reason;
    MIRAGE_CHECK(!config.valid(reason));
    tools->authorize = [&](auto owner, auto module, const auto &member, const auto *args) {
        if (args)
            ++argument_checks;
        return granted && owner == "session-a" && module == "fixture.mcp" &&
               member.name == "remote_read";
    };
    MIRAGE_CHECK(config.valid(reason));
    auto reader = std::make_shared<Reader>();
    integration::ModelProviderOverride provider([&](const auto &profile) {
        reader->reply.bind_profile(profile);
        return reader;
    });
    integration::DesktopToolContext desktop;
    desktop.environment = std::make_shared<mirage::testing::FakeDesktopEnvironment>();
    integration::ModelLayer layer(executor, config, &provider, desktop);
    const auto run = [&](DesktopAccess access, const std::string &owner) {
        auto result = layer.complete_turn(access, "Read the status", make_control_context(), {}, {},
                                          {}, {}, {}, {}, owner);
        if (!result.ok)
            std::fprintf(stderr, "turn failed: %s\n", result.error.c_str());
        MIRAGE_CHECK(result.ok);
    };
    run(DesktopAccess::ReadOnly, "session-a");
    MIRAGE_CHECK(reader->received && argument_checks >= 2);
    reader->visible = false;
    run(DesktopAccess::Full, "session-b");
    run(DesktopAccess::Full, "");
    granted = false;
    run(DesktopAccess::Full, "session-a");
    granted = true;
    reader->desktop = false;
    run(DesktopAccess::Denied, "session-a");
    reader->desktop = true;
    session.revoke();
    run(DesktopAccess::Full, "session-a");
    MIRAGE_CHECK(reader->reply.calls() == 7);
    layer.shutdown();
}
} // namespace

int main(int argc, char **argv) {
    kairo::Executor executor;
    if (argc != 2 || !executor.initialize(kairo::ExecutorConfig{}))
        return 1;
    check_boundaries();
    check_discovery_aliases();
    check_workflow_grants();
    SocketHttpTransport http(executor, nullptr);
    if (!http.start()) {
        executor.shutdown(true);
        return 1;
    }
    McpHttpConfig endpoint;
    endpoint.endpoint = argv[1];
    endpoint.limits.allow_private_endpoints = true;
    auto session = McpHttpSession::connect(http, endpoint, make_control_context());
    MIRAGE_CHECK(session);
    if (session) {
        exercise(executor, *session.value());
        MIRAGE_CHECK(session.value()->close(make_control_context()));
    }
    http.shutdown();
    executor.shutdown(true);
    return mirage::testing::finish("deployment_tools_test");
}
