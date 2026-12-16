#include <mirage/runtime/persistence/session_state.hpp>

#include <mira/json.hpp>

#include <string>
#include <unordered_set>

#include "json_document.hpp"

namespace mirage::runtime::persistence {
namespace {

using json_doc::has_unknown_member;
using json_doc::make_object;
using json_doc::member;
using json_doc::put;
using mira::JsonValue;

std::optional<std::string> bounded_string(const JsonValue &value, std::string &error) {
    const auto *text = value.as_string();
    if (text == nullptr) {
        error = "expected a string";
        return std::nullopt;
    }
    if (text->size() > kMaxSessionStateTextBytes) {
        error = "string exceeds " + std::to_string(kMaxSessionStateTextBytes) + " bytes";
        return std::nullopt;
    }
    return *text;
}

} // namespace

static std::string encode_session_state_with_trace_budget(const SessionState &state,
                                                          std::size_t trace_budget) {
    JsonValue object = make_object();
    put(object, "schema", JsonValue{static_cast<std::int64_t>(state.schema)});
    JsonValue::Array sessions;
    sessions.reserve(state.sessions.size());
    for (const PersistedSession &session : state.sessions) {
        JsonValue session_object = make_object();
        put(session_object, "id", JsonValue{session.id});
        put(session_object, "created_at_ms",
            JsonValue{static_cast<std::int64_t>(session.created_at_ms)});
        if (session.default_history)
            put(session_object, "default_history", JsonValue{true});
        if (session.context_usage_sequence)
            put(session_object, "context_usage_sequence",
                JsonValue{static_cast<std::int64_t>(session.context_usage_sequence)});
        if (session.context_usage) {
            auto usage = make_object();
            put(usage, "input_tokens",
                JsonValue{static_cast<std::int64_t>(session.context_usage->input_tokens)});
            put(usage, "window_tokens",
                JsonValue{static_cast<std::int64_t>(session.context_usage->window_tokens)});
            put(usage, "model", JsonValue{session.context_usage->model});
            if (session.context_usage->estimated)
                put(usage, "estimated", JsonValue{true});
            put(session_object, "context_usage", std::move(usage));
        }
        JsonValue::Array journal;
        journal.reserve(session.journal.size());
        for (const PersistedJournalEntry &entry : session.journal) {
            JsonValue entry_object = make_object();
            put(entry_object, "kind", JsonValue{entry.kind});
            put(entry_object, "task_id", JsonValue{entry.task_id});
            if (entry.kind == "user") {
                put(entry_object, "text", JsonValue{entry.text});
            } else {
                put(entry_object, "outcome", JsonValue{entry.outcome});
                put(entry_object, "steps", JsonValue{static_cast<std::int64_t>(entry.steps)});
            }
            journal.emplace_back(std::move(entry_object));
        }
        put(session_object, "journal", JsonValue{std::move(journal)});
        JsonValue::Array turns;
        turns.reserve(session.chat_turns.size());
        auto first_trace = session.chat_turns.size();
        auto trace_remaining = trace_budget;
        while (first_trace > 0) {
            const auto &trace = session.chat_turns[first_trace - 1].event_trace;
            const auto bytes = trace.empty() ? 0 : trace.size() + 16;
            if (bytes > trace_remaining)
                break;
            trace_remaining -= bytes;
            --first_trace;
        }
        for (std::size_t index = 0; index < session.chat_turns.size(); ++index) {
            const auto &turn = session.chat_turns[index];
            JsonValue turn_object = make_object();
            put(turn_object, "turn_id", JsonValue{turn.turn_id});
            if (!turn.submission.message_id.empty()) {
                auto metadata = make_object();
                put(metadata, "message_id", JsonValue{turn.submission.message_id});
                put(metadata, "access", JsonValue{turn.submission.access});
                put(metadata, "reasoning", JsonValue{turn.submission.reasoning});
                put(metadata, "replace_turn_id", JsonValue{turn.submission.replaces_turn_id});
                put(turn_object, "submission", std::move(metadata));
            }
            if (!turn.settlement_event_id.empty())
                put(turn_object, "settlement_event_id", JsonValue{turn.settlement_event_id});
            if (turn.speaker_source) {
                auto source = make_object();
                put(source, "input_event_id", JsonValue{turn.speaker_source->input_event_id});
                put(source, "binding", JsonValue{turn.speaker_source->binding});
                put(turn_object, "speaker_source", std::move(source));
            }
            put(turn_object, "status", JsonValue{turn.status});
            put(turn_object, "user_text", JsonValue{turn.user_text});
            if (turn.status == "ok") {
                put(turn_object, "reply_text", JsonValue{turn.reply_text});
            } else {
                put(turn_object, "error", JsonValue{turn.error});
            }
            put(turn_object, "sequence", JsonValue{static_cast<std::int64_t>(turn.sequence)});
            put(turn_object, "recorded_at_ms",
                JsonValue{static_cast<std::int64_t>(turn.recorded_at_ms)});
            if (!turn.timings.empty())
                put(turn_object, "timings",
                    mira::parse_json(conversation::encode_timings(turn.timings)).value());
            if (!turn.parts.empty())
                put(turn_object, "parts",
                    mira::parse_json(conversation::encode_parts(turn.parts)).value());
            if (turn.process_sequence)
                put(turn_object, "process_sequence",
                    JsonValue{static_cast<std::int64_t>(turn.process_sequence)});
            if (index >= first_trace && !turn.event_trace.empty() &&
                turn.event_trace.size() <= conversation::max_event_trace_bytes) {
                if (auto trace = mira::parse_json(turn.event_trace);
                    trace && trace.value().is_object())
                    put(turn_object, "event_trace", std::move(trace).value());
            }
            turns.emplace_back(std::move(turn_object));
        }
        put(session_object, "chat_turns", JsonValue{std::move(turns)});
        sessions.emplace_back(std::move(session_object));
    }
    put(object, "sessions", JsonValue{std::move(sessions)});
    return mira::to_json_string(object);
}

std::string encode_session_state(const SessionState &state) {
    constexpr std::size_t trace_budget = 256 * 1024;
    auto body = encode_session_state_with_trace_budget(state, trace_budget);
    if (body.size() > kMaxSessionStateFileBytes)
        body = encode_session_state_with_trace_budget(state, 0);
    return body;
}

SessionStateDecode decode_session_state(std::string_view body) {
    SessionStateDecode result;
    mira::JsonLimits limits;
    limits.max_document_bytes = kMaxSessionStateFileBytes;
    auto parsed = mira::parse_json(body, limits);
    if (!parsed) {
        result.error = "invalid JSON: " + parsed.error().safe_message;
        return result;
    }
    const JsonValue &document = parsed.value();
    if (!document.is_object()) {
        result.error = "session state document must be a JSON object";
        return result;
    }
    if (has_unknown_member(document, {"schema", "sessions"})) {
        result.error = "session state document contains an unknown member";
        return result;
    }
    const JsonValue *schema = member(document, "schema");
    if (schema == nullptr) {
        result.error = "session state document lacks the 'schema' member";
        return result;
    }
    const auto version = schema->as_integer();
    if (!version || *version != kSessionStateSchema) {
        result.error = "unsupported session state schema version";
        return result;
    }
    const JsonValue *sessions_value = member(document, "sessions");
    if (sessions_value == nullptr || !sessions_value->is_array()) {
        result.error = "member 'sessions' must be an array";
        return result;
    }
    const auto *sessions = sessions_value->as_array();
    for (const JsonValue &session_value : *sessions) {
        if (!session_value.is_object() ||
            has_unknown_member(session_value,
                               {"id", "created_at_ms", "journal", "chat_turns", "context_usage",
                                "context_usage_sequence", "default_history"})) {
            result.error =
                "session entries must carry only 'id', 'created_at_ms', 'journal' "
                "'chat_turns', 'context_usage', 'context_usage_sequence' and 'default_history'";
            return result;
        }
        PersistedSession session;
        if (const auto *field = member(session_value, "default_history")) {
            const auto flag = field->as_boolean();
            if (!flag) {
                result.error = "invalid default_history flag";
                return result;
            }
            session.default_history = *flag;
        }
        if (const auto *field = member(session_value, "context_usage_sequence")) {
            const auto sequence = field->as_integer();
            if (!sequence || *sequence < 0) {
                result.error = "invalid context_usage_sequence";
                return result;
            }
            session.context_usage_sequence = static_cast<std::uint64_t>(*sequence);
        }
        if (const auto *usage = member(session_value, "context_usage")) {
            const auto *input = member(*usage, "input_tokens");
            const auto *window = member(*usage, "window_tokens");
            const auto *model = member(*usage, "model");
            const auto tokens = input ? input->as_integer() : std::nullopt;
            const auto budget = window ? window->as_integer() : std::nullopt;
            const auto *name = model ? model->as_string() : nullptr;
            if (!usage->is_object() ||
                has_unknown_member(*usage,
                                   {"input_tokens", "window_tokens", "model", "estimated"}) ||
                !session.context_usage_sequence || !tokens || *tokens < 0 || *tokens > 2000000000 ||
                !budget || (*budget != 0 && (*budget < 2048 || *budget > 2000000)) || !name ||
                name->empty() || name->size() > 1024) {
                result.error = "invalid context_usage";
                return result;
            }
            session.context_usage = PersistedContextUsage{
                static_cast<std::uint64_t>(*tokens), static_cast<std::uint64_t>(*budget), *name};
            if (const auto *estimated = member(*usage, "estimated")) {
                const auto flag = estimated->as_boolean();
                if (!flag) {
                    result.error = "invalid context_usage estimated flag";
                    return result;
                }
                session.context_usage->estimated = *flag;
            }
        }
        if (const auto *id = member(session_value, "id"); id != nullptr) {
            if (const auto text = bounded_string(*id, result.error)) {
                session.id = *text;
            } else {
                result.error = "member 'id' invalid: " + result.error;
                return result;
            }
        }
        // The header pins the id form to a product history id (32 lowercase
        // hex characters); anything else fails closed.
        constexpr std::string_view kHexDigits = "0123456789abcdef";
        if (session.id.size() != 32 ||
            session.id.find_first_not_of(kHexDigits) != std::string::npos) {
            result.error = "session entry 'id' must be 32 lowercase hex characters";
            return result;
        }
        if (const auto *created = member(session_value, "created_at_ms"); created != nullptr) {
            const auto value = created->as_integer();
            if (!value || *value < 0) {
                result.error = "member 'created_at_ms' must be a non-negative integer";
                return result;
            }
            session.created_at_ms = *value;
        }
        if (const auto *journal_value = member(session_value, "journal");
            journal_value != nullptr) {
            const auto *entries = journal_value->as_array();
            if (entries == nullptr || entries->size() > kMaxSessionStateEntriesPerSession) {
                result.error = "member 'journal' must be an array of at most " +
                               std::to_string(kMaxSessionStateEntriesPerSession) + " entries";
                return result;
            }
            for (const JsonValue &entry : *entries) {
                if (!entry.is_object() ||
                    has_unknown_member(entry, {"kind", "task_id", "text", "outcome", "steps"})) {
                    result.error = "journal entries must carry only 'kind', 'task_id', 'text', "
                                   "'outcome' and 'steps'";
                    return result;
                }
                PersistedJournalEntry record;
                {
                    const auto *kind_value = member(entry, "kind");
                    if (kind_value == nullptr) {
                        result.error = "journal entry requires a 'kind' member";
                        return result;
                    }
                    if (const auto kind = bounded_string(*kind_value, result.error)) {
                        record.kind = *kind;
                    } else {
                        result.error = "member 'kind' invalid: " + result.error;
                        return result;
                    }
                }
                if (record.kind != "user" && record.kind != "outcome") {
                    result.error = "journal entry 'kind' must be \"user\" or \"outcome\"";
                    return result;
                }
                if (const auto *task = member(entry, "task_id"); task != nullptr) {
                    if (const auto text = bounded_string(*task, result.error)) {
                        record.task_id = *text;
                    } else {
                        result.error = "member 'task_id' invalid: " + result.error;
                        return result;
                    }
                }
                if (record.kind == "user") {
                    if (const auto *text_value = member(entry, "text"); text_value != nullptr) {
                        if (const auto text = bounded_string(*text_value, result.error)) {
                            record.text = *text;
                        } else {
                            result.error = "member 'text' invalid: " + result.error;
                            return result;
                        }
                    } else {
                        result.error = "journal 'user' entries require a 'text' member";
                        return result;
                    }
                } else {
                    if (const auto *outcome_value = member(entry, "outcome");
                        outcome_value != nullptr) {
                        if (const auto text = bounded_string(*outcome_value, result.error)) {
                            record.outcome = *text;
                        } else {
                            result.error = "member 'outcome' invalid: " + result.error;
                            return result;
                        }
                    } else {
                        result.error = "journal 'outcome' entries require an 'outcome' member";
                        return result;
                    }
                    if (const auto *steps_value = member(entry, "steps"); steps_value != nullptr) {
                        const auto steps = steps_value->as_integer();
                        if (!steps || *steps < 0) {
                            result.error = "member 'steps' must be a non-negative integer";
                            return result;
                        }
                        record.steps = static_cast<std::uint32_t>(*steps);
                    }
                }
                session.journal.push_back(std::move(record));
            }
        }
        if (const auto *turns_value = member(session_value, "chat_turns"); turns_value != nullptr) {
            const auto *turns = turns_value->as_array();
            if (turns == nullptr || turns->size() > kMaxSessionStateTurnsPerSession) {
                result.error = "member 'chat_turns' must be an array of at most " +
                               std::to_string(kMaxSessionStateTurnsPerSession) + " entries";
                return result;
            }
            std::unordered_set<std::string> message_ids, event_ids;
            for (const JsonValue &entry : *turns) {
                if (!entry.is_object() ||
                    has_unknown_member(entry,
                                       {"turn_id", "status", "user_text", "reply_text", "error",
                                        "sequence", "recorded_at_ms", "parts", "process_sequence",
                                        "timings", "event_trace", "submission",
                                        "settlement_event_id", "speaker_source"})) {
                    result.error = "chat turns must carry only 'turn_id', 'status', 'user_text', "
                                   "'reply_text', 'error', 'sequence', 'recorded_at_ms', 'parts' "
                                   "'process_sequence', 'timings', 'event_trace', 'submission' and "
                                   "'settlement_event_id' or 'speaker_source'";
                    return result;
                }
                PersistedChatTurn turn;
                if (const auto *metadata = member(entry, "submission")) {
                    const auto text = [metadata](std::string_view key) {
                        const auto *value = member(*metadata, key);
                        return value ? value->as_string() : nullptr;
                    };
                    const auto *id = text("message_id");
                    const auto *access = text("access");
                    const auto *reasoning = text("reasoning");
                    const auto *replacement = text("replace_turn_id");
                    if (has_unknown_member(
                            *metadata, {"message_id", "access", "reasoning", "replace_turn_id"}) ||
                        !id || !conversation::valid_message_id(*id) ||
                        !message_ids.insert(*id).second || !access ||
                        !conversation::valid_access(*access) || !reasoning ||
                        !conversation::valid_reasoning(*reasoning) || !replacement ||
                        replacement->size() > 128) {
                        result.error = "invalid or duplicate chat submission";
                        return result;
                    }
                    turn.submission = {*id, *access, *reasoning, *replacement};
                }
                if (const auto *field = member(entry, "settlement_event_id")) {
                    const auto *id = field->as_string();
                    if (!id || !conversation::valid_message_id(*id) ||
                        id->find_first_not_of('0') == std::string::npos ||
                        !event_ids.insert(*id).second) {
                        result.error = "invalid or duplicate chat settlement";
                        return result;
                    }
                    turn.settlement_event_id = *id;
                }
                if (const auto *field = member(entry, "speaker_source")) {
                    const auto *input = member(*field, "input_event_id");
                    const auto *digest = member(*field, "binding");
                    const auto *id = input ? input->as_string() : nullptr;
                    const auto *binding = digest ? digest->as_string() : nullptr;
                    if (turn.settlement_event_id.empty() || !field->is_object() ||
                        has_unknown_member(*field, {"input_event_id", "binding"}) || !id ||
                        !conversation::valid_message_id(*id) ||
                        id->find_first_not_of('0') == std::string::npos ||
                        !event_ids.insert(*id).second || !binding || binding->size() != 64 ||
                        binding->find_first_not_of("0123456789abcdef") != std::string::npos) {
                        result.error = "invalid or duplicate chat speaker source";
                        return result;
                    }
                    turn.speaker_source = conversation::SpeakerSource{*id, *binding};
                }
                if (const auto *field = member(entry, "event_trace")) {
                    // Legacy diagnostic-only IDs are not authoritative journal references.
                    if (const auto *source = member(*field, "settlement_event_id");
                        source && !turn.settlement_event_id.empty() &&
                        (!source->as_string() ||
                         *source->as_string() != turn.settlement_event_id)) {
                        result.error = "conflicting chat settlement";
                        return result;
                    }
                    const auto *trace_version = member(*field, "version");
                    const auto *events = member(*field, "events");
                    const auto *trace_session = member(*field, "session_id");
                    turn.event_trace = mira::to_json_string(*field);
                    if (!field->is_object() || !trace_version || trace_version->as_integer() != 1 ||
                        !events || !events->as_array() || !trace_session ||
                        !trace_session->as_string() || *trace_session->as_string() != session.id ||
                        turn.event_trace.size() > conversation::max_event_trace_bytes) {
                        result.error = "invalid chat turn event_trace";
                        return result;
                    }
                }
                if (const auto *field = member(entry, "timings"))
                    if (!conversation::decode_timings(mira::to_json_string(*field), turn.timings,
                                                      result.error))
                        return result;
                if (const auto *field = member(entry, "parts"))
                    if (!conversation::decode_parts(mira::to_json_string(*field), turn.parts,
                                                    result.error))
                        return result;
                if (const auto *field = member(entry, "process_sequence")) {
                    const auto value = field->as_integer();
                    if (!value || *value < 0) {
                        result.error = "invalid process_sequence";
                        return result;
                    }
                    turn.process_sequence = static_cast<std::uint64_t>(*value);
                }
                if (const auto *field = member(entry, "turn_id"); field != nullptr) {
                    if (const auto text = bounded_string(*field, result.error)) {
                        turn.turn_id = *text;
                    } else {
                        result.error = "member 'turn_id' invalid: " + result.error;
                        return result;
                    }
                }
                if (const auto *field = member(entry, "status"); field != nullptr) {
                    if (const auto text = bounded_string(*field, result.error)) {
                        turn.status = *text;
                    } else {
                        result.error = "member 'status' invalid: " + result.error;
                        return result;
                    }
                }
                if (turn.turn_id.empty() || (turn.status != "ok" && turn.status != "failed")) {
                    result.error = "chat turns require a 'turn_id' and a settled 'status' "
                                   "(\"ok\" / \"failed\")";
                    return result;
                }
                if (const auto *field = member(entry, "user_text"); field != nullptr) {
                    if (const auto text = field->as_string()) {
                        turn.user_text = *text;
                    } else {
                        result.error = "member 'user_text' must be a string";
                        return result;
                    }
                } else {
                    result.error = "chat turns require a 'user_text' member";
                    return result;
                }
                if (turn.status == "ok") {
                    if (const auto *field = member(entry, "reply_text"); field != nullptr) {
                        if (const auto text = field->as_string()) {
                            turn.reply_text = *text;
                        } else {
                            result.error = "member 'reply_text' must be a string";
                            return result;
                        }
                    } else {
                        result.error = "settled \"ok\" chat turns require a 'reply_text' member";
                        return result;
                    }
                } else {
                    if (const auto *field = member(entry, "error"); field != nullptr) {
                        if (const auto text = bounded_string(*field, result.error)) {
                            turn.error = *text;
                        } else {
                            result.error = "member 'error' invalid: " + result.error;
                            return result;
                        }
                    } else {
                        result.error = "settled \"failed\" chat turns require an 'error' member";
                        return result;
                    }
                }
                if (const auto *field = member(entry, "sequence"); field != nullptr) {
                    const auto value = field->as_integer();
                    if (!value || *value < 1) {
                        result.error = "member 'sequence' must be a positive integer";
                        return result;
                    }
                    turn.sequence = static_cast<std::uint64_t>(*value);
                }
                if (const auto *field = member(entry, "recorded_at_ms"); field != nullptr) {
                    const auto value = field->as_integer();
                    if (!value || *value < 0) {
                        result.error = "member 'recorded_at_ms' must be a non-negative integer";
                        return result;
                    }
                    turn.recorded_at_ms = *value;
                }
                session.chat_turns.push_back(std::move(turn));
            }
        }
        result.state.sessions.push_back(std::move(session));
    }
    result.ok = true;
    return result;
}

} // namespace mirage::runtime::persistence
