#include <mirage/integration/mcp_deployment.hpp>

#ifdef MIRA_HAS_ED25519_VERIFIER
#include <chrono>
#include <limits>
#include <mira/adapters/net/mcp_http_session.hpp>
#include <mira/adapters/net/mcp_stdio_session.hpp>
#include <mira/adapters/net/openssl_module_verifier.hpp>
#include <mira/adapters/net/openssl_tls.hpp>
#include <mira/adapters/net/socket_transport.hpp>
#include <mirage/integration/desktop_atom_toolset.hpp>
#include <set>
#endif

namespace mirage::integration {
#ifdef MIRA_HAS_ED25519_VERIFIER
namespace {
using namespace mira::adapters::net;
using Names = std::set<std::string, std::less<>>;

struct Config {
    McpHttpConfig endpoint;
    mira::McpAdmissionOptions admission;
    std::string public_key;
    Names sessions, tools, workflow_tools;
};

bool decode(std::string_view document, std::string_view executable, Config &config) {
    auto parsed = mira::parse_json(document);
    if (!parsed || !parsed.value().is_object())
        return false;
    const auto &root = parsed.value();
    const bool workflow = root.find("workflow_read_tools") != nullptr;
    if (root.as_object()->size() != (workflow ? 11u : 10u))
        return false;
    auto text = [&](const char *key, std::string &out) {
        const auto *field = root.find(key);
        if (!field || !field->is_string())
            return false;
        out = *field->as_string();
        return !out.empty() && out.find('\0') == std::string::npos;
    };
    auto names = [&](const char *key, Names &out) {
        const auto *field = root.find(key);
        if (!field || !field->is_array())
            return false;
        for (const auto &item : *field->as_array()) {
            if (!item.is_string() || item.as_string()->empty() ||
                !out.insert(*item.as_string()).second)
                return false;
        }
        return !out.empty();
    };
    auto number = [&](const char *key) -> std::int64_t {
        const auto *field = root.find(key);
        return field && field->is_integer() ? *field->as_integer() : 0;
    };
    auto &admission = config.admission;
    const auto concurrent = number("max_concurrent");
    const auto bytes = number("max_result_bytes");
    if (number("schema") != 1 || concurrent <= 0 ||
        concurrent > std::numeric_limits<std::uint32_t>::max() || bytes <= 0 ||
        !text("endpoint", config.endpoint.endpoint) || !text("module", admission.module_id) ||
        !text("signer", admission.signer) || !text("public_key", config.public_key) ||
        !text("signature", admission.signature) || !names("sessions", config.sessions) ||
        !names("read_tools", config.tools) ||
        (workflow && !names("workflow_read_tools", config.workflow_tools)) ||
        (config.sessions.contains("*") && config.sessions.size() != 1))
        return false;
    // Deployment files contain no URL credentials or query tokens.
    if (config.endpoint.endpoint.find_first_of("@?#") != std::string::npos)
        return false;
    admission.signature_algorithm = "ed25519";
    admission.resources = {static_cast<std::uint32_t>(concurrent),
                           static_cast<std::uint64_t>(bytes)};
    if (config.endpoint.endpoint == "stdio")
        return concurrent == 1 && executable.starts_with('/') &&
               executable.find('\0') == std::string_view::npos;
    if (!executable.empty())
        return false;
    // Mira additionally checks the exact loopback authority and forbids redirects.
    config.endpoint.limits.allow_private_endpoints =
        config.endpoint.endpoint.starts_with("http://127.0.0.1:") ||
        config.endpoint.endpoint.starts_with("http://127.0.0.1/");
    return config.endpoint.limits.allow_private_endpoints ||
           config.endpoint.endpoint.starts_with("https://");
}

mira::OperationContext control(std::chrono::seconds budget) {
    auto context = mira::make_control_context();
    context.deadline = context.started_at.monotonic + budget;
    return context;
}
} // namespace
#endif

struct McpDeployment::State {
#ifdef MIRA_HAS_ED25519_VERIFIER
    std::unique_ptr<SocketHttpTransport> http;
    std::unique_ptr<McpClientSession> session;
#endif
};

McpDeployment::McpDeployment() = default;
McpDeployment::~McpDeployment() = default;

std::shared_ptr<const DeploymentTools> McpDeployment::open(kairo::Executor &executor,
                                                           std::string_view document,
                                                           std::string_view executable,
                                                           std::string &error) try {
#ifdef MIRA_HAS_ED25519_VERIFIER
    Config config;
    error = "invalid MCP deployment file";
    if (state_ || !decode(document, executable, config))
        return {};
    state_ = std::make_unique<State>();
    if (!executable.empty()) {
#ifdef MIRA_HAS_MCP_STDIO
        error = "MCP process discovery failed";
        auto connected =
            McpStdioSession::connect(executor, McpStdioConfig{std::string(executable), {}},
                                     control(std::chrono::seconds{15}));
        if (!connected)
            return {};
        state_->session = std::move(connected).value();
#else
        error = "MCP stdio unavailable in this build";
        return {};
#endif
    } else {
        std::shared_ptr<OpenSslTlsChannelFactory> tls;
        if (config.endpoint.endpoint.starts_with("https://")) {
            error = "MCP TLS initialization failed";
            tls = std::make_shared<OpenSslTlsChannelFactory>();
            if (!tls->initialize())
                return {};
        }
        state_->http = std::make_unique<SocketHttpTransport>(
            executor, nullptr, tls, SocketTransportConfig{"mirage-mcp-io", 2});
        error = "MCP transport startup failed";
        if (!state_->http->start())
            return {};
        error = "MCP discovery failed";
        auto connected = McpHttpSession::connect(*state_->http, std::move(config.endpoint),
                                                 control(std::chrono::seconds{15}));
        if (!connected)
            return {};
        state_->session = std::move(connected).value();
    }
    error = "MCP manifest admission failed";
    OpenSslModuleVerifier verifier(
        OpenSslModuleVerifier::PublicKeys{{config.admission.signer, config.public_key}});
    mira::ModuleTrustConfig trust;
    trust.trusted_out_of_process_signers = {config.admission.signer};
    trust.verifier = &verifier;
    auto source = state_->session->source(executor, config.admission);
    // Hidden registrations also reserve wire names in a view. Keep the entire
    // dynamic publication namespace available to the workflow host.
    if (!config.workflow_tools.empty()) {
        for (const auto &tool : source.listing.tools)
            if (tool.name.starts_with("workflow."))
                return {};
    }
    auto catalog = mira::ToolCatalog::create(trust, {}, {std::move(source)});
    if (!catalog)
        return {};
    error = "invalid MCP read grant";
    auto tools = std::make_shared<DeploymentTools>();
    tools->catalog = std::move(catalog).value();
    const auto read_grant = [&](Names names) -> mira::ToolGrant {
        return [allowed = std::move(names), id = config.admission.module_id](
                   std::string_view module, const mira::ModuleToolSpec &tool, const auto *) {
            return module == id && tool.side_effect == mira::ActionRisk::R0ReadOnly &&
                   allowed.contains(tool.name);
        };
    };
    const auto count = config.tools.size();
    auto read = read_grant(std::move(config.tools));
    if (DesktopAtomToolset::harness_view({}, false, tools->catalog, read)->exposed_tools().size() !=
        count)
        return {};
    if (!config.workflow_tools.empty()) {
        // Workflow resolves canonical atom names directly, without a provider alias.
        const auto workflow_count = config.workflow_tools.size();
        tools->authorize_workflow = read_grant(std::move(config.workflow_tools));
        if (DesktopAtomToolset::build(DesktopToolContext{}, tools.get())->exposed_atoms().size() !=
            workflow_count)
            return {};
    }
    tools->authorize = [sessions = std::move(config.sessions),
                        read = std::move(read)](std::string_view owner, std::string_view module,
                                                const auto &member, const auto *args) {
        return !owner.empty() && (sessions.contains("*") || sessions.contains(owner)) &&
               read(module, member, args);
    };
    error.clear();
    return tools;
#else
    (void)executor;
    (void)document;
    (void)executable;
    error = "MCP deployment requires OpenSSL Ed25519 support";
    return {};
#endif
} catch (...) {
    if (error.empty())
        error = "MCP deployment failed";
    return {};
}

void McpDeployment::revoke() noexcept {
#ifdef MIRA_HAS_ED25519_VERIFIER
    if (state_ && state_->session)
        state_->session->revoke();
#endif
}

bool McpDeployment::close() {
    bool clean = true;
#ifdef MIRA_HAS_ED25519_VERIFIER
    if (state_) {
        revoke();
        if (state_->session)
            clean = bool(state_->session->close(control(std::chrono::seconds{3})));
        if (state_->http)
            state_->http->shutdown();
        state_.reset();
    }
#endif
    return clean;
}
} // namespace mirage::integration
