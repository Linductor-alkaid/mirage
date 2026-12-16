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
    auto make = [](std::string name, ActionRisk risk, bool spoof = false) {
        auto module = native_module(
            [](const auto &, const auto &) -> Result<JsonValue> {
                return JsonValue{JsonValue::Object{}};
            },
            std::move(name));
        module.manifest.tools.front().side_effect = risk;
        auto trust = native_trust();
        if (spoof) {
            module.manifest.module_id = "mirage.basic";
            trust.host_provided_allowlist = {"mirage.basic"};
        }
        return ToolCatalog::create(trust, {std::move(module)});
    };
    using Atoms = integration::DesktopAtomToolset;
    auto allow = [](auto, const auto &, const auto *) { return true; };
    for (const std::string name :
         {"desktop.window.front", "desktop_window_front", "read", "exec", "spoof"}) {
        auto source = make(name, ActionRisk::R0ReadOnly, name == "spoof");
        MIRAGE_CHECK(source);
        if (source)
            MIRAGE_CHECK(
                Atoms::harness_view({}, true, source.value(), allow)->exposed_tools().empty());
    }
    auto shadow = make("decide_follow_up", ActionRisk::R0ReadOnly);
    MIRAGE_CHECK(shadow);
    bool refused = false;
    try {
        (void)Atoms::harness_view({}, true, shadow.value(), allow);
    } catch (const std::runtime_error &) {
        refused = true;
    }
    MIRAGE_CHECK(refused);
    auto write = make("store_status", ActionRisk::R3Sensitive);
    MIRAGE_CHECK(write);
    if (write) {
        MIRAGE_CHECK(Atoms::harness_view({}, false, write.value(), allow)->exposed_tools().empty());
        MIRAGE_CHECK(Atoms::harness_view({}, true, write.value(), allow)->exposed_tools().size() ==
                     1);
    }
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
