#pragma once

#include <mira/event_store.hpp>
#include <mira/json.hpp>
#include <mira/model_gateway.hpp>
#include <mirage/conversation.hpp>

#include <algorithm>
#include <chrono>
#include <initializer_list>
#include <string_view>

namespace mirage::integration::detail {

// Pinned envelopes and ordering, with a metadata-only projection at admission.
// Owned by one serialized model turn; the service commits the snapshot with the turn.
class DialogEventTrace final : public mira::IEventStore {
    using Json = mira::JsonValue;
    static constexpr std::size_t capacity = 2048;
    mira::RuntimeId runtime_;
    mira::SessionId session_;
    mira::MemoryEventStore store_{capacity};
    // One private source per durable task. Never included in read() or snapshot().
    mira::MemoryEventStore evidence_{1};
    std::size_t rejected_ = 0;
    std::string settlement_event_id_;

    mira::TaskId task_;
    std::int64_t epoch_;
    mira::Sha256Digest expected_text_;
    std::string input_id_;
    bool seen_input_ = false;
    bool ambiguous_ = false;

    mira::AppendRequest project(const mira::AppendRequest &request) {
        mira::AppendRequest safe = request;
        safe.required = mira::Durability::Buffered;
        if (request.payload.type == "MiragePerceptionOffered" ||
            request.payload.type == "MiragePerceptionRequest" ||
            request.payload.type == "MiragePerceptionConsumed")
            return safe; // Constructed locally from cursors, counters and typed IDs.

        const bool input = request.payload.type == "UserMessageInjected";
        if (input) {
            ambiguous_ |= seen_input_ || !settlement_event_id_.empty();
            seen_input_ = true;
        }
        Json::Object metadata;
        if (const auto parsed = mira::parse_json(request.payload.data)) {
            const auto copy_ids = [&](const Json &from, auto keys) {
                for (const auto key : keys) {
                    const auto *value = from.find(key);
                    const auto *id = value ? value->as_string() : nullptr;
                    if (id && id->size() == 32 &&
                        id->find_first_not_of("0123456789abcdef") == std::string::npos)
                        metadata.emplace_back(key, *value);
                }
            };
            copy_ids(parsed.value(), std::initializer_list<std::string_view>{
                                         "request_id", "operation_id", "profile_id"});
            if (const auto *detail = parsed.value().find("detail")) {
                if (input && !ambiguous_ && request.runtime_id == runtime_ &&
                    request.session_id == session_ && request.task_id == task_ &&
                    request.payload.classification == mira::EventClass::State &&
                    !request.event_id.is_nil()) {
                    const auto *task = parsed.value().find("task_id");
                    const auto *epoch = parsed.value().find("task_epoch");
                    const auto *text = detail->find("text");
                    if (task && task->as_string() && *task->as_string() == task_.to_string() &&
                        epoch && epoch->as_integer() == epoch_ && text && text->as_string() &&
                        mira::digest_string(*text->as_string()) == expected_text_)
                        input_id_ = request.event_id.to_string();
                }
                copy_ids(*detail, std::initializer_list<std::string_view>{"model_request"});
                if (request.payload.type == "ConversationInputRead") {
                    copy_ids(*detail, std::initializer_list<std::string_view>{"request_id"});
                    for (const auto key : {"offset", "bytes"})
                        if (const auto *value = detail->find(key); value && value->as_integer())
                            metadata.emplace_back(key, *value);
                }
                for (const auto key : {"turn", "total_turns", "tool_executions", "recoveries",
                                       "output_continuations", "failed", "offered_items",
                                       "accepted_items", "dropped_items"}) {
                    if (const auto *value = detail->find(key);
                        value && (value->as_integer() || value->as_boolean()))
                        metadata.emplace_back(key, *value);
                }
            }
        }
        safe.payload.data = mira::to_json_string(Json{std::move(metadata)});
        return safe;
    }

  public:
    DialogEventTrace(mira::RuntimeId runtime, mira::SessionId session,
                     const mira::OperationContext &context, std::string_view text)
        : runtime_(runtime), session_(session), task_(context.task),
          epoch_(static_cast<std::int64_t>(context.task_epoch)),
          expected_text_(mira::digest_string(text)) {}

    std::string verified_input_id() const {
        return ambiguous_ || settlement_event_id_.empty() ? std::string{} : input_id_;
    }

    mira::Result<mira::AppendReceipt> append(const mira::AppendRequest &request) override {
        auto result = store_.append(project(request));
        if (!result) {
            ++rejected_;
            if (request.payload.type == "UserMessageInjected" ||
                request.payload.type == "ConversationSettled")
                ambiguous_ = true;
        } else if (request.payload.type == "UserMessageInjected" && !ambiguous_ &&
                   !input_id_.empty()) {
            auto source = request;
            source.required = mira::Durability::Buffered;
            if (!evidence_.append(source))
                ambiguous_ = true;
        } else if (request.payload.type == "ConversationSettled") {
            ambiguous_ |= !settlement_event_id_.empty() || request.runtime_id != runtime_ ||
                          request.session_id != session_ || request.task_id != task_ ||
                          request.payload.classification != mira::EventClass::State ||
                          request.event_id.is_nil();
            settlement_event_id_ = request.event_id.to_string();
        }
        return result;
    }

    mira::Result<std::vector<mira::AppendReceipt>>
    append_batch(std::span<const mira::AppendRequest> requests) override {
        std::vector<mira::AppendRequest> safe;
        safe.reserve(requests.size());
        for (const auto &request : requests) {
            // ConversationLoop commits both state events individually.
            if (request.payload.type == "UserMessageInjected" ||
                request.payload.type == "ConversationSettled")
                ambiguous_ = true;
            safe.push_back(project(request));
        }
        auto result = store_.append_batch(safe);
        if (!result)
            rejected_ += requests.size();
        return result;
    }

    mira::Result<mira::EventPage> read(const mira::EventQuery &query) const override {
        return store_.read(query);
    }
    mira::Result<mira::EventSlicePage>
    read_slice(const mira::EventSliceQuery &query) const override {
        if (verified_input_id().empty() || query.session_id != session_)
            return mira::EventSlicePage{};
        return evidence_.read_slice(query);
    }
    mira::Result<mira::StoreRecoveryReport> recover(const mira::RecoveryOptions &options) override {
        return store_.recover(options);
    }
    mira::Result<void> flush(mira::Durability durability) override {
        return store_.flush(durability);
    }

    void record(mira::TaskId task, const char *type, Json detail) {
        (void)append(
            {.event_id = mira::EventId::generate(),
             .runtime_id = runtime_,
             .session_id = session_,
             .task_id = task,
             .payload = {type, mira::to_json_string(detail), mira::EventClass::Diagnostic}});
    }

    const std::string &settlement_event_id() const { return settlement_event_id_; }

    std::string snapshot(mira::SessionId product_session) const {
        auto page = read({session_, std::nullopt, capacity});
        Json::Array rows;
        std::size_t bytes = 256;
        if (page) {
            const auto &events = page.value().events;
            for (auto it = events.rbegin(); it != events.rend(); ++it) {
                const auto &event = *it;
                Json row{Json::Object{
                    {"sequence", event.session_sequence},
                    {"recorded_at_ms", std::chrono::duration_cast<std::chrono::milliseconds>(
                                           event.timestamp.wall.time_since_epoch())
                                           .count()},
                    {"task_id", event.task_id ? event.task_id->to_string() : std::string{}},
                    {"type", event.payload.type},
                    {"detail", mira::parse_json(event.payload.data).value()}}};
                bytes += mira::to_json_string(row).size() + 1;
                if (bytes > conversation::max_event_trace_bytes)
                    break;
                rows.emplace_back(std::move(row));
            }
        }
        const auto omitted = page ? page.value().events.size() - rows.size() : 0;
        std::reverse(rows.begin(), rows.end());
        return mira::to_json_string(Json{Json::Object{{"version", 1},
                                                      {"session_id", product_session.to_string()},
                                                      {"runtime_id", runtime_.to_string()},
                                                      {"settlement_event_id", settlement_event_id_},
                                                      {"omitted_prefix", omitted},
                                                      {"rejected", rejected_},
                                                      {"read_failed", !page},
                                                      {"events", Json{std::move(rows)}}}});
    }
};

// Gateway setters are synchronized by the ModelLayer's existing drain lock.
struct DialogEventTraceScope {
    mira::ModelGateway &gateway;
    std::shared_ptr<DialogEventTrace> trace;
    mira::RuntimeId runtime;
    mira::SessionId session;

    DialogEventTraceScope(mira::ModelGateway &gateway_, mira::RuntimeId runtime_,
                          mira::SessionId session_, const mira::OperationContext &context,
                          std::string_view text)
        : gateway(gateway_),
          trace(std::make_shared<DialogEventTrace>(runtime_, session_, context, text)),
          runtime(runtime_), session(session_) {
        gateway.set_event_store(trace, runtime, session);
    }
    DialogEventTraceScope(const DialogEventTraceScope &) = delete;
    DialogEventTraceScope &operator=(const DialogEventTraceScope &) = delete;
    ~DialogEventTraceScope() { gateway.set_event_store(nullptr, {}, {}); }
};

} // namespace mirage::integration::detail
