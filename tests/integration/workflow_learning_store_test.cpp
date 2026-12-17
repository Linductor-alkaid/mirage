#include "../support/workflow_recovery_fixture.hpp"
#include <mira/workflow_learning.hpp>
#include <mirage/integration/model_layer.hpp>
#include <mirage/integration/workflow_learning_store.hpp>
#include <mirage/runtime/persistence/settings.hpp>

#include <filesystem>

namespace {
class Directory {
  public:
    std::filesystem::path path =
        std::filesystem::temp_directory_path() /
        ("mirage-persistent-learning-" + mira::Id128::generate().to_string());
    Directory() { std::filesystem::create_directory(path); }
    ~Directory() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};
struct CloseModel {
    Fixture &f;
    i::ModelLayer &model;
    ~CloseModel() {
        f.host.shutdown_workflow_surface();
        f.host.shutdown();
        model.shutdown();
    }
};
void persistent_owner_and_closed_facade() {
    ExecutorOwner executor;
    Directory directory;
    std::string error;
    MIRAGE_CHECK(!i::WorkflowLearningStore::open(executor.value, {}, 1ULL << 20, error));
    MIRAGE_CHECK(!error.empty());
    auto owner = i::WorkflowLearningStore::open(executor.value, directory.path, 1ULL << 20, error);
    MIRAGE_CHECK(owner && error.empty());
    if (!owner)
        throw std::runtime_error("persistent owner fixture failed");
    const auto binding = owner->binding();
    MIRAGE_CHECK(binding->agent_subject_id == "mirage.workflow.local-user.v1");
    const mira::MemoryScope scope{mira::MemoryScopeKind::Agent, binding->agent_subject_id,
                                  std::nullopt};
    const auto run_id = mira::WorkflowRunId::generate().to_string();
    mira::WorkflowEpisodeRecord episode;
    episode.run_id = run_id;
    episode.workflow_id = mira::WorkflowId::generate().to_string();
    episode.ir_digest = std::string(64, '1');
    episode.policy = "strict";
    episode.outcome = "completed";
    episode.recorded_at_ms = 1;
    mira::MemoryMutation mutation;
    mutation.id = mira::workflow_episode_mutation_id(run_id);
    mutation.type = mira::MemoryMutationType::Add;
    mutation.scope = scope;
    mutation.evidence = {mira::EventId::generate()};
    mutation.proposed = mira::episode_to_memory_record(episode, scope, mutation.evidence,
                                                       std::chrono::system_clock::now());
    MIRAGE_CHECK(binding->memory->apply(mutation));
    const auto snapshot = take(owner->capacity_snapshot());
    MIRAGE_CHECK(snapshot.file_bytes > 0 && snapshot.file_bytes <= snapshot.limit_bytes);
    MIRAGE_CHECK(owner->close(error));
    MIRAGE_CHECK(!binding->memory->get(mutation.proposed.id, scope));
    MIRAGE_CHECK(!owner->capacity_snapshot());
    MIRAGE_CHECK(owner->close(error));
    owner = i::WorkflowLearningStore::open(executor.value, directory.path, 1ULL << 20, error);
    MIRAGE_CHECK(owner);
    const auto reopened = owner->binding();
    MIRAGE_CHECK(take(reopened->memory->get(mutation.proposed.id, scope)));
    const mira::MemoryScope other{mira::MemoryScopeKind::Agent, "other-principal", std::nullopt};
    MIRAGE_CHECK(!take(reopened->memory->get(mutation.proposed.id, other)));
    MIRAGE_CHECK(owner->close(error));
}
void agent_experience_keeps_its_turn_identity() {
    ExecutorOwner executor;
    Directory directory;
    std::string error;
    auto store = i::WorkflowLearningStore::open(executor.value, directory.path, 1ULL << 20, error);
    if (!store)
        throw std::runtime_error("Agent experience fixture failed");
    i::AgentTaskExperience experience;
    experience.turn_id = mira::Id128::generate().to_string();
    experience.session_id = mira::SessionId::generate().to_string();
    experience.task_id = mira::TaskId::generate().to_string();
    experience.event_id = mira::EventId::generate().to_string();
    experience.goal_digest = mira::digest_string("private task").to_string();
    experience.outcome = "completed";
    experience.tool_calls = 2;

    MIRAGE_CHECK(!store->record_agent_task(experience, error) && !error.empty());
    MIRAGE_CHECK(store->close(error));
    r::MiraHost host;
    ok(host.start(std::make_shared<Binding>()));
    const auto subject = host.agent_identity();
    store =
        i::WorkflowLearningStore::open(executor.value, directory.path, 1ULL << 20, error, subject);
    if (!store)
        throw std::runtime_error("Agent subject fixture failed");
    MIRAGE_CHECK(store->record_agent_task(experience, error));
    const auto initial = store->find_agent_task(experience.turn_id, error);
    MIRAGE_CHECK(initial && error.empty());
    MIRAGE_CHECK(store->record_agent_task(experience, error));
    MIRAGE_CHECK(store->close(error));
    store =
        i::WorkflowLearningStore::open(executor.value, directory.path, 1ULL << 20, error, subject);
    if (!store)
        throw std::runtime_error("Agent experience reopen failed");
    MIRAGE_CHECK(store->record_agent_task(experience, error));
    experience.outcome = "failed";
    MIRAGE_CHECK(!store->record_agent_task(experience, error));
    MIRAGE_CHECK(!error.empty());
    MIRAGE_CHECK(store->find_agent_task(experience.turn_id, error) == initial && error.empty());
    const auto recall = [&](const auto &source, const std::string &text = "private task") {
        return store->tool_experience(source.session_id, source.turn_id, source.event_id, text,
                                      error);
    };
    MIRAGE_CHECK(!recall(experience)); // Prior independent task and turn IDs.
    experience.task_id = experience.turn_id = mira::TaskId::generate().to_string();
    experience.event_id = mira::EventId::generate().to_string();
    MIRAGE_CHECK(store->record_agent_task(experience, error));
    const auto result = recall(experience);
    MIRAGE_CHECK(result && result->outcome == mira::ConversationOutcome::Failed &&
                 result->tool_calls == 2);
    MIRAGE_CHECK(!recall(experience, "other task"));
    auto other = experience;
    other.session_id = mira::SessionId::generate().to_string();
    MIRAGE_CHECK(!recall(other));
    other = experience;
    other.event_id = mira::EventId::generate().to_string();
    MIRAGE_CHECK(!recall(other));
    experience.task_id = experience.turn_id = mira::TaskId::generate().to_string();
    experience.event_id = mira::EventId::generate().to_string();
    experience.outcome = "cancelled";
    MIRAGE_CHECK(store->record_agent_task(experience, error));
    const auto interrupted = recall(experience);
    MIRAGE_CHECK(interrupted && interrupted->outcome == mira::ConversationOutcome::Cancelled);
    MIRAGE_CHECK(error.empty());
    MIRAGE_CHECK(store->close(error));
    const auto reopen = [&](auto partition) {
        store = i::WorkflowLearningStore::open(executor.value, directory.path, 1ULL << 20, error,
                                               partition);
        if (!store)
            throw std::runtime_error("Agent subject reopen failed");
    };

    r::MiraHost other_host;
    ok(other_host.start(std::make_shared<Binding>()));
    reopen(other_host.agent_identity());
    MIRAGE_CHECK(!recall(experience) && error.empty());
    MIRAGE_CHECK(!store->find_agent_task(experience.turn_id, error) && error.empty());
    MIRAGE_CHECK(store->close(error));
    reopen(subject);
    MIRAGE_CHECK(recall(experience));
    const auto workflow = store->binding();
    const auto user = mira::memory_user_scope(subject->principal);
    const mira::MemoryScope task_scope{mira::MemoryScopeKind::Agent,
                                       "mirage.agent.tasks.v2/" + user.subject_id, std::nullopt};
    const auto task = *mira::MemoryId::parse(experience.turn_id);
    const auto foreign = workflow->memory->get(task, task_scope);
    MIRAGE_CHECK(foreign && !foreign.value());
    mira::MemoryQuery mixed;
    mixed.scopes = {{mira::MemoryScopeKind::Agent, workflow->agent_subject_id, std::nullopt},
                    task_scope};
    MIRAGE_CHECK(!workflow->memory->query(mixed));
    mixed.scopes = {user};
    MIRAGE_CHECK(!workflow->memory->query(mixed));
    MIRAGE_CHECK(!workflow->memory->compact(user));
    mira::ErasureRequest erase;
    erase.reason = "fixture";
    erase.scope = user;
    MIRAGE_CHECK(!workflow->memory->erase(erase));
    erase.scope.reset();
    erase.record = task;
    MIRAGE_CHECK(!workflow->memory->erase(erase));
    MIRAGE_CHECK(recall(experience));
    // Seed the prior on-disk encoding directly. New writers cannot target it.
    auto json = store->find_agent_task(experience.turn_id, error).value();
    experience.task_id = experience.turn_id = mira::TaskId::generate().to_string();
    json.set("turn_id", experience.turn_id);
    json.set("task_id", experience.task_id);
    mira::MemoryMutation legacy;
    legacy.id = mira::MutationId::generate();
    legacy.scope = {mira::MemoryScopeKind::Agent, "mirage.agent.tasks.local-user.v1", std::nullopt};
    legacy.evidence = {*mira::EventId::parse(experience.event_id)};
    auto &record = legacy.proposed;
    record.id = *mira::MemoryId::parse(experience.turn_id);
    record.scope = legacy.scope;
    record.kind = mira::MemoryKind::Episode;
    record.statement = mira::canonical_json_string(json);
    record.provenance = legacy.evidence;
    record.verification = mira::MemoryVerification::Observed;
    record.confidence = 1.0F;
    MIRAGE_CHECK(!workflow->memory->apply(legacy));
    MIRAGE_CHECK(store->close(error));
    mira::SqliteMemoryStoreOptions options;
    options.path = directory.path / "memory.sqlite";
    options.max_storage_bytes = 1ULL << 20;
    options.capacity_reserve_bytes = options.max_storage_bytes / 4;
    auto offline = take(mira::SqliteMemoryStore::open(executor.value, options));
    MIRAGE_CHECK(take(offline->apply(legacy)).applied == mira::MemoryMutationType::Add);
    MIRAGE_CHECK(offline->close());
    offline.reset();
    reopen(subject);
    MIRAGE_CHECK(!store->find_agent_task(experience.turn_id, error) && error.empty());
    MIRAGE_CHECK(recall(experience) && !recall(experience, "other task"));
    MIRAGE_CHECK(store->close(error));
}

void production_stack_exclusive_mode() {
    Fixture f({}, false, {}, false);
    i::ModelLayerConfig config;
    config.enabled = config.workflow_recovery_only = true;
    config.model_selector = "controlled-production-stack";
    config.max_output_tokens = 2048;
    const auto provider = std::make_shared<Provider>();
    i::ModelProviderOverride override([&](const auto &profile) {
        provider->configured = profile;
        return provider;
    });
    i::ModelLayer layer(f.executor.value, config, &override);
    CloseModel close{f, layer};
    auto model = layer.workflow_recovery_model();
    MIRAGE_CHECK(model);
    if (!model)
        throw std::runtime_error("dedicated recovery stack missing");
    const auto blocked = layer.complete_turn(mirage::integration::DesktopAccess::Denied,
                                             "must not infer", mira::make_control_context());
    MIRAGE_CHECK(blocked.failed && provider->calls == 0);
    model->project_parameters = [](const Json &) {
        return Json::Object{{"safe_contract", "fixture"}};
    };
    ok(f.host.attach_workflow_recovery(model));
    const auto run = f.waiting();
    provider->decision = patch(run.step);
    f.start_recovery(run.id);
    MIRAGE_CHECK(f.settled(run.id).outcome == "patched-and-resumed");
    f.state(run.id, "completed");
    MIRAGE_CHECK(provider->last_text.find("safe_contract") != std::string::npos);
    MIRAGE_CHECK(provider->last_text.find("private-parameter-marker") == std::string::npos);
    MIRAGE_CHECK(provider->calls == 1 && f.files.successes == 1);
}
void settings_switch() {
    namespace p = mirage::runtime::persistence;
    auto absent = p::decode_settings(R"({"schema":1,"runtime":{}})");
    MIRAGE_CHECK(absent.ok && absent.settings.runtime &&
                 absent.settings.runtime->workflow_learning_enabled);
    auto disabled =
        p::decode_settings(R"({"schema":1,"runtime":{"workflow_learning_enabled":false}})");
    MIRAGE_CHECK(disabled.ok && disabled.settings.runtime &&
                 !disabled.settings.runtime->workflow_learning_enabled);
    const auto roundtrip = p::decode_settings(p::encode_settings(disabled.settings));
    MIRAGE_CHECK(roundtrip.ok && roundtrip.settings.runtime &&
                 !roundtrip.settings.runtime->workflow_learning_enabled);
    MIRAGE_CHECK(
        !p::decode_settings(R"({"schema":1,"runtime":{"workflow_learning_enabled":"false"}})").ok);
}
// The service is stopped while this test-only fixture owns its private database.
void preferences(const std::filesystem::path &state, const std::string &profile, bool seed) {
    ExecutorOwner executor;
    r::MiraHost host;
    ok(host.start(std::make_shared<Binding>(), profile));
    const auto scope = mira::memory_user_scope(host.agent_identity()->principal);
    mira::SqliteMemoryStoreOptions options;
    options.path = state / "workflow-learning" / "memory.sqlite";
    if (!std::filesystem::is_regular_file(options.path))
        throw std::runtime_error("missing private learning store");
    auto store = take(mira::SqliteMemoryStore::open(executor.value, options));
    for (bool confirmed : {false, true}) {
        const auto id = *mira::MemoryId::parse(std::string(32, confirmed ? 'c' : 'd'));
        if (seed) {
            MIRAGE_CHECK(!take(store->get(id, scope)));
            mira::MemoryMutation write;
            write.id = mira::MutationId::generate();
            write.scope = scope;
            write.evidence = {mira::EventId::generate()};
            auto &record = write.proposed;
            record.scope = scope;
            record.id = id;
            record.kind = mira::MemoryKind::Preference;
            record.statement = confirmed ? "approved-juniper-801" : "unconfirmed-willow-802";
            record.provenance = write.evidence;
            record.verification = confirmed ? mira::MemoryVerification::HumanConfirmed
                                            : mira::MemoryVerification::Unverified;
            record.confidence = 1.F;
            MIRAGE_CHECK(take(store->apply(write)).applied == mira::MemoryMutationType::Add);
        } else {
            const auto usage = take(store->memory_usage(scope, id, 1));
            MIRAGE_CHECK(usage && usage->use_count == (confirmed ? 5 : 0));
            if (usage)
                std::cerr << "Preference usage " << usage->use_count << '\n';
        }
    }
    MIRAGE_CHECK(store->close());
}
} // namespace
int main(int argc, char **argv) {
    try {
        if (argc == 4 &&
            (std::string_view(argv[1]) == "--seed" || std::string_view(argv[1]) == "--verify")) {
            preferences(argv[2], argv[3], std::string_view(argv[1]) == "--seed");
            return mirage::testing::finish("tool_preferences");
        }
        persistent_owner_and_closed_facade();
        agent_experience_keeps_its_turn_identity();
        production_stack_exclusive_mode();
        settings_switch();
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    return mirage::testing::finish("workflow_learning_store_test");
}
