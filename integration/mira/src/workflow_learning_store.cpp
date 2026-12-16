#include <algorithm>
#include <limits>
#include <mira/json.hpp>
#include <mira/memory_consolidation.hpp>
#include <mira/model_gateway.hpp>
#include <mira/sqlite_social_directory.hpp>
#include <mirage/integration/workflow_learning_store.hpp>
#include <mutex>

namespace mirage::integration {
namespace {
mira::Error closed() {
    mira::Error e;
    e.code = mira::ErrorCode::Unavailable;
    e.domain = "mirage.workflow.learning";
    e.safe_message = "workflow learning store is closed";
    return e;
}
mira::MemoryScope legacy_task_scope() {
    return {mira::MemoryScopeKind::Agent, "mirage.agent.tasks.local-user.v1", std::nullopt};
}
constexpr std::string_view agent_task_kind = "mirage.agent.task.v1";

// Keep the raw shared database behind the owner. Workflows can neither choose
// another subject nor use record-only erasure to bypass the scope check.
const mira::MemoryScope workflow_scope{mira::MemoryScopeKind::Agent,
                                       "mirage.workflow.local-user.v1", std::nullopt};

mira::Error denied() {
    auto error = closed();
    error.code = mira::ErrorCode::PermissionDenied;
    error.safe_message = "operation outside the bound memory scope";
    return error;
}
class LearningView final : public mira::IMemory {
    std::weak_ptr<mira::SqliteMemoryStore> store_;
    mira::MemoryScope scope_;

  public:
    LearningView(const std::shared_ptr<mira::SqliteMemoryStore> &store, mira::MemoryScope scope)
        : store_(store), scope_(std::move(scope)) {}
    mira::Result<mira::MemoryQueryResult> query(const mira::MemoryQuery &q) const override {
        if (q.scopes.size() != 1 || q.scopes.front() != scope_)
            return denied();
        const auto store = store_.lock();
        return store ? store->query(q) : mira::Result<mira::MemoryQueryResult>{closed()};
    }
    mira::Result<std::optional<mira::MemoryRecord>> get(mira::MemoryId id,
                                                        const mira::MemoryScope &s) const override {
        if (s != scope_)
            return std::optional<mira::MemoryRecord>{};
        const auto store = store_.lock();
        return store ? store->get(id, s)
                     : mira::Result<std::optional<mira::MemoryRecord>>{closed()};
    }
    mira::Result<mira::MemoryMutationResult> apply(const mira::MemoryMutation &m) override {
        if (scope_ != workflow_scope || m.scope != scope_ || m.proposed.scope != scope_)
            return denied();
        const auto store = store_.lock();
        return store ? store->apply(m) : mira::Result<mira::MemoryMutationResult>{closed()};
    }
    mira::Result<mira::MemoryCompactionResult> compact(const mira::MemoryScope &s) override {
        if (scope_ != workflow_scope || s != scope_)
            return denied();
        const auto store = store_.lock();
        return store ? store->compact(s) : mira::Result<mira::MemoryCompactionResult>{closed()};
    }
    mira::Result<mira::ErasureResult> erase(const mira::ErasureRequest &r) override {
        if (scope_ != workflow_scope || r.record || r.scope != scope_)
            return denied();
        const auto store = store_.lock();
        return store ? store->erase(r) : mira::Result<mira::ErasureResult>{closed()};
    }
};
} // namespace
class WorkflowLearningStore::Impl final {
  public:
    std::shared_ptr<const LocalAgentIdentity> identity;
    std::optional<mira::MemoryScope> tasks;
    std::shared_ptr<mira::SqliteMemoryStore> store;
    std::unique_ptr<mira::SqliteSocialDirectory> directory;
    bool disabled = false;
    mira::ManagedSocialBinding social() const { return {*directory, *store, "mirage", {}}; }
    std::mutex preference_mutex;
    std::weak_ptr<LearningView> readers;
};
WorkflowLearningStore::WorkflowLearningStore(std::shared_ptr<Impl> impl) : impl_(std::move(impl)) {}
WorkflowLearningStore::~WorkflowLearningStore() {
    std::string ignored;
    close(ignored);
}
std::unique_ptr<WorkflowLearningStore>
WorkflowLearningStore::open(kairo::Executor &executor, const std::filesystem::path &directory,
                            std::uint64_t max_bytes, std::string &error,
                            std::shared_ptr<const LocalAgentIdentity> identity) {
    if (identity &&
        (identity->principal.tenant_id.is_nil() || identity->principal.user_id.is_nil() ||
         identity->principal.host_id.is_nil() || !identity->principal.grants.empty())) {
        error = "invalid Agent experience subject";
        return {};
    }
    error.clear();
    if (directory.empty() || !directory.is_absolute() || max_bytes < 1024 * 1024) {
        error = "invalid workflow learning directory or capacity";
        return {};
    }
    std::error_code ec;
    const auto status = std::filesystem::symlink_status(directory, ec);
    if ((!ec && std::filesystem::exists(status) && !std::filesystem::is_directory(status)) ||
        (ec && ec != std::errc::no_such_file_or_directory)) {
        error = "workflow learning directory is not private storage";
        return {};
    }
    ec.clear();
    std::filesystem::create_directories(directory, ec);
    if (!ec)
        std::filesystem::permissions(directory, std::filesystem::perms::owner_all,
                                     std::filesystem::perm_options::replace, ec);
    if (ec) {
        error = "workflow learning directory could not be prepared";
        return {};
    }
    mira::SqliteMemoryStoreOptions options;
    options.path = directory / "memory.sqlite";
    options.max_storage_bytes = max_bytes;
    options.capacity_reserve_bytes = std::min<std::uint64_t>(4 * 1024 * 1024, max_bytes / 4);
    options.max_pending_requests = 64;
    options.operation_timeout = std::chrono::seconds{2};
    options.busy_timeout = std::chrono::milliseconds{250};
    auto opened = mira::SqliteMemoryStore::open(executor, options);
    if (!opened) {
        error = "workflow learning storage open failed";
        return {};
    }
    auto impl = std::make_shared<Impl>();
    impl->identity = std::move(identity);
    if (impl->identity)
        impl->tasks =
            mira::MemoryScope{mira::MemoryScopeKind::Agent,
                              "mirage.agent.tasks.v2/" +
                                  mira::memory_user_scope(impl->identity->principal).subject_id,
                              std::nullopt};
    impl->store = std::move(opened.value());
    if (impl->identity) {
        auto social = mira::SqliteSocialDirectory::open(
            executor, {.path = directory / "social.sqlite"}, impl->store);
        if (!social) {
            error = "social directory open failed";
            return {};
        }
        impl->directory = std::move(social.value());
        auto disabled = impl->social().recover_local_erasure(impl->identity->principal);
        if (!disabled) {
            error = "social directory recovery failed";
            return {};
        }
        impl->disabled = disabled.value();
    }
    return std::unique_ptr<WorkflowLearningStore>(new WorkflowLearningStore(std::move(impl)));
}
std::shared_ptr<WorkflowLearningMemory> WorkflowLearningStore::binding() const {
    auto result = std::make_shared<WorkflowLearningMemory>();
    result->memory = std::make_shared<LearningView>(impl_->store, workflow_scope);
    result->agent_subject_id = workflow_scope.subject_id;
    return result;
}
mira::Result<mira::SqliteMemoryCapacitySnapshot> WorkflowLearningStore::capacity_snapshot() const {
    return impl_->store ? impl_->store->capacity_snapshot()
                        : mira::Result<mira::SqliteMemoryCapacitySnapshot>{closed()};
}
bool WorkflowLearningStore::record_agent_task(const AgentTaskExperience &task, std::string &error) {
    error.clear();
    if (!impl_->store) {
        error = closed().safe_message;
        return {};
    }
    const auto id = mira::MemoryId::parse(task.turn_id);
    const auto event_id = mira::EventId::parse(task.event_id);
    const auto session_id = mira::SessionId::parse(task.session_id);
    const auto task_id = mira::TaskId::parse(task.task_id);
    const auto candidate_id = mira::WorkflowId::parse(task.candidate_id);
    const auto max_counter = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    if (!id || id->is_nil() || !event_id || event_id->is_nil() || !session_id ||
        session_id->is_nil() || !task_id || task_id->is_nil() ||
        !mira::digest_from_hex(task.goal_digest) || task.model_steps > max_counter ||
        task.tool_calls > max_counter ||
        (task.outcome != "completed" && task.outcome != "failed" && task.outcome != "cancelled") ||
        (!task.candidate_id.empty() &&
         (task.outcome != "completed" || !candidate_id || candidate_id->is_nil()))) {
        error = "invalid Agent experience provenance";
        return false;
    }
    using Json = mira::JsonValue;
    Json metadata{Json::Object{{"type", std::string(agent_task_kind)},
                               {"turn_id", task.turn_id},
                               {"task_id", task.task_id},
                               {"session_id", task.session_id},
                               {"settlement_event_id", task.event_id},
                               {"outcome", task.outcome},
                               {"goal_digest", task.goal_digest},
                               {"model_steps", static_cast<std::int64_t>(task.model_steps)},
                               {"tool_calls", static_cast<std::int64_t>(task.tool_calls)}}};
    if (!task.candidate_id.empty())
        metadata.set("candidate_id", task.candidate_id);
    mira::MemoryRecord record;
    record.id = *id;
    if (!impl_->tasks) {
        error = "Agent experience subject is missing";
        return false;
    }
    record.scope = *impl_->tasks;
    record.kind = mira::MemoryKind::Episode;
    record.statement = mira::canonical_json_string(metadata);
    record.provenance = {*event_id};
    record.verification = mira::MemoryVerification::Observed;
    record.confidence = 1.0F; // The outcome was observed by the host.
    const auto matches = [&record](const mira::MemoryRecord &stored) {
        return stored.kind == record.kind && stored.statement == record.statement;
    };
    const auto prior = impl_->store->get(record.id, record.scope);
    if (!prior) {
        error = "Agent experience storage read failed";
        return false;
    }
    if (prior.value()) {
        if (matches(*prior.value()))
            return true;
        error = "Agent experience identity conflicts with an existing record";
        return false;
    }
    mira::MemoryCandidate candidate;
    candidate.evidence = record.provenance;
    candidate.proposed = record;
    const auto result = mira::MemoryConsolidator{}.consolidate_candidates(
        *impl_->store, {std::move(candidate)}, record.scope, mira::Timestamp::now());
    if (result && result.value().entries.size() == 1 &&
        result.value().entries.front().disposition == mira::CandidateDisposition::Applied &&
        !result.value().entries.front().incumbent) {
        return true;
    }
    // A competing replay may have committed after the initial identity check.
    const auto settled = impl_->store->get(record.id, record.scope);
    if (settled && settled.value() && matches(*settled.value()))
        return true;
    error = "Agent experience consolidation rejected";
    return false;
}

std::optional<mira::JsonValue> WorkflowLearningStore::find_agent_task(const std::string &turn_id,
                                                                      std::string &error) const {
    return read_task(turn_id, error, false);
}

std::optional<mira::JsonValue> WorkflowLearningStore::read_task(const std::string &turn_id,
                                                                std::string &error,
                                                                bool allow_legacy) const {
    error.clear();
    if (!impl_->store) {
        error = closed().safe_message;
        return {};
    }
    const auto id = mira::MemoryId::parse(turn_id);
    if (!id || id->is_nil()) {
        error = "invalid Agent experience identity";
        return std::nullopt;
    }
    if (!impl_->tasks) {
        error = "Agent experience subject is missing";
        return std::nullopt;
    }
    auto found = impl_->store->get(*id, *impl_->tasks);
    // Legacy records may only feed the verified journal join below, never bare IPC lookup.
    if (allow_legacy && found && !found.value())
        found = impl_->store->get(*id, legacy_task_scope());
    if (!found) {
        error = "Agent experience storage read failed";
        return std::nullopt;
    }
    if (!found.value())
        return std::nullopt;
    const auto &record = *found.value();
    if (record.status != mira::MemoryStatus::Active ||
        (record.expires_at && *record.expires_at <= std::chrono::system_clock::now()))
        return std::nullopt;
    if (record.kind != mira::MemoryKind::Episode || record.statement.size() > 4096) {
        error = "invalid Agent experience record";
        return std::nullopt;
    }
    auto metadata = mira::parse_json(record.statement);
    const auto *kind = metadata ? metadata.value().find("type") : nullptr;
    const auto *turn = metadata ? metadata.value().find("turn_id") : nullptr;
    const auto *source = metadata ? metadata.value().find("settlement_event_id") : nullptr;
    if (record.verification != mira::MemoryVerification::Observed ||
        record.provenance.size() != 1 || !source || !source->as_string() ||
        *source->as_string() != record.provenance.front().to_string() || !kind ||
        !kind->as_string() || *kind->as_string() != agent_task_kind || !turn ||
        !turn->as_string() || *turn->as_string() != turn_id) {
        error = "invalid Agent experience record";
        return std::nullopt;
    }
    return std::move(metadata).value();
}

std::optional<std::string> WorkflowLearningStore::speaker_binding(
    const std::string &session_id, const std::string &turn_id, const std::string &input_id,
    const std::string &settlement_id, const std::string &user_text) const {
    if (!impl_->identity || !impl_->store || session_id.empty() || turn_id.empty() ||
        input_id.empty() || settlement_id.empty() || input_id == settlement_id)
        return std::nullopt;
    const auto scope = mira::memory_user_scope(impl_->identity->principal);
    return mira::digest_string(
               mira::to_json_string(mira::JsonValue::Array{
                   "mirage.speaker.v1", scope.subject_id, session_id, turn_id, input_id,
                   settlement_id, mira::digest_string(user_text).to_string()}))
        .to_string();
}

std::optional<mira::ConversationToolExperience>
WorkflowLearningStore::tool_experience(const std::string &session_id, const std::string &turn_id,
                                       const std::string &event_id, const std::string &user_text,
                                       std::string &error) const {
    const auto json = read_task(turn_id, error, true);
    if (!json)
        return std::nullopt;
    const auto matches = [&](const char *key, const std::string &value) {
        const auto *field = json->find(key);
        return field && field->as_string() && *field->as_string() == value;
    };
    // Only new, single-root turns can be joined to the authorized journal.
    if (!matches("session_id", session_id) || !matches("task_id", turn_id) ||
        !matches("settlement_event_id", event_id) ||
        !matches("goal_digest", mira::digest_string(user_text).to_string()))
        return std::nullopt;
    const auto *field = json->find("tool_calls");
    const auto count = field ? field->as_integer().value_or(0) : 0;
    if (count <= 0)
        return std::nullopt;
    mira::ConversationOutcome outcome;
    if (matches("outcome", "completed"))
        outcome = mira::ConversationOutcome::Answered;
    else if (matches("outcome", "cancelled"))
        outcome = mira::ConversationOutcome::Cancelled;
    else if (matches("outcome", "failed"))
        outcome = mira::ConversationOutcome::Failed;
    else
        return std::nullopt;
    return mira::ConversationToolExperience{outcome, static_cast<std::uint64_t>(count)};
}

void WorkflowLearningStore::bind_social(mira::ManagedTurnExecution &turn) const {
    const std::lock_guard lock(impl_->preference_mutex);
    if (impl_->directory && !impl_->disabled && !impl_->readers.expired()) {
        turn.social.emplace(impl_->social());
        turn.social_principal = impl_->identity->principal;
    }
}

mira::Result<void> WorkflowLearningStore::disable_social_memory() {
    const std::lock_guard lock(impl_->preference_mutex);
    if (!impl_->directory)
        return closed();
    if (!impl_->readers.expired()) {
        auto error = closed();
        error.code = mira::ErrorCode::InvalidState;
        error.safe_message = "a conversation still holds social memory";
        return error;
    }
    impl_->disabled = true;
    return impl_->social().erase_local_profile(impl_->identity->principal);
}

mira::Result<mira::MemoryScopeErasureReceipt>
WorkflowLearningStore::forget_user_memory(mira::OperationId operation) {
    if (!impl_->store || !impl_->identity)
        return closed();
    const std::lock_guard lock(impl_->preference_mutex);
    if (!impl_->readers.expired()) {
        auto error = closed();
        error.code = mira::ErrorCode::InvalidState;
        error.safe_message = "a conversation still holds user memory";
        return error;
    }
    return impl_->store->erase_scope(
        {operation, mira::memory_user_scope(impl_->identity->principal)});
}

mira::Result<std::unique_ptr<mira::MemoryAgentService>>
WorkflowLearningStore::recall_preferences(kairo::Executor &executor,
                                          const mira::ManagedTurnExecution &turn,
                                          const mira::OperationContext &context) const {
    if (!impl_->store)
        return closed();
    if (!impl_->identity)
        return std::unique_ptr<mira::MemoryAgentService>{};
    mira::MemoryAgentConfig config;
    config.recall_groups = {
        {{mira::MemoryKind::Preference}, config.max_records, config.max_result_bytes, true}};
    const auto scope = mira::memory_user_scope(impl_->identity->principal);
    // All overlapping read services share one lease until their last snapshot is released.
    std::shared_ptr<LearningView> reader;
    {
        const std::lock_guard lock(impl_->preference_mutex);
        reader = impl_->readers.lock();
        if (!reader) {
            reader = std::make_shared<LearningView>(impl_->store, scope);
            impl_->readers = reader;
        }
    }
    auto service = std::make_unique<mira::MemoryAgentService>(executor, std::move(reader),
                                                              turn.events, turn.runtime,
                                                              mira::MemoryAgentProcessor{}, config);
    if (auto ready = service->initialize(); !ready)
        return ready.error();
    mira::MemoryWorkBinding binding;
    binding.principal = impl_->identity->principal;
    binding.scopes = {scope};
    binding.work = turn.spec;
    binding.work.goal = "Recall confirmed local preferences";
    binding.request_current = [context] {
        return !context.cancelled_or_expired(mira::Timestamp::now());
    };
    if (auto bound = service->bind(std::move(binding)); !bound)
        return bound.error();
    mira::MemoryAgentRequest request;
    request.task = context.task;
    auto job = service->submit(std::move(request), context);
    if (!job)
        return job.error();
    const auto &result = job.value().result.get();
    if (!result)
        return result.error();
    if (auto reaped = service->reap(); !reaped)
        return reaped.error();
    return service;
}

mira::Result<void>
WorkflowLearningStore::record_preference_use(const mira::MemoryUseReceipt &use,
                                             const mira::OperationContext &context) const {
    if (!impl_->store || !impl_->identity)
        return closed();
    const auto digest =
        mira::memory_erasure_scope_digest(mira::memory_user_scope(impl_->identity->principal));
    if (use.task != context.task || use.session != context.session ||
        use.task_epoch != context.task_epoch ||
        std::ranges::any_of(use.records,
                            [&](const auto &ref) { return ref.scope_digest != digest; })) {
        auto error = closed();
        error.code = mira::ErrorCode::PermissionDenied;
        error.safe_message = "preference usage outside the bound turn";
        return error;
    }
    const auto saved = impl_->store->record_memory_use(
        use, context, [&] { return !context.cancelled_or_expired(mira::Timestamp::now()); });
    if (!saved)
        return saved.error();
    return {};
}

bool WorkflowLearningStore::close(std::string &error) {
    error.clear();
    if (!impl_->store)
        return true;
    if (impl_->directory && !impl_->directory->close()) {
        error = "social directory drain failed";
        return false;
    }
    impl_->directory.reset();
    const auto result = impl_->store->close();
    if (!result) {
        error = "workflow learning storage drain failed";
        return false;
    }
    impl_->store.reset();
    return true;
}
} // namespace mirage::integration
