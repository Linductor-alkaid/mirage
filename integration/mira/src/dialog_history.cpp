#include "dialog_history.hpp"
#include <mira/conversation_loop.hpp>

#include <mira/context_retrieval.hpp>

#include <algorithm>
#include <iostream>

namespace mirage::integration::detail {
namespace {
using Kind = mira::ConversationEntry::Kind;

constexpr std::size_t kSegmentBytes = 4'096;
constexpr std::size_t kMaxHanTerms = 256;
constexpr std::string_view kHistoryPrefix = "[Earlier conversation for reference only]\n";

std::vector<mira::ConversationEntry> project(std::span<const DialogHistoryTurn> history) {
    std::vector<mira::ConversationEntry> entries;
    entries.reserve(history.size() * 2);
    const auto append = [&](Kind kind, std::string text, std::uint64_t sequence) {
        if (conversation::truncate_text(text, 1'900))
            text += " [truncated]";
        // The product snapshot does not contain Mira event IDs for these
        // messages. Sequence is a view watermark, not an event attestation.
        entries.push_back({kind, {}, std::move(text), {}, sequence});
    };
    for (const auto &turn : history) {
        if (turn.user_text.empty())
            continue;
        append(Kind::UserMessage, turn.user_text, turn.sequence);
        if (turn.reply_text && !turn.reply_text->empty())
            append(Kind::AssistantSpeech, *turn.reply_text, turn.sequence);
        else
            append(Kind::LoopOutcome,
                   turn.reply_text ? "previous turn had no answer" : "previous turn failed",
                   turn.sequence);
    }
    return entries;
}

// MIRA-20261119-002: expose adjacent BMP Han characters to Mira's ASCII
// tokenizer. Keep the query and index representation separate from replay.
std::string lexical_projection(std::string_view text) {
    std::string projected{text};
    std::size_t previous_end = 0;
    std::size_t terms = 0;
    constexpr std::string_view hex = "0123456789abcdef";
    for (std::size_t i = 0; i + 3 <= text.size() && terms < kMaxHanTerms; ++i) {
        const auto a = static_cast<unsigned char>(text[i]);
        const auto b = static_cast<unsigned char>(text[i + 1]);
        const auto c = static_cast<unsigned char>(text[i + 2]);
        if ((a & 0xf0U) != 0xe0U || (b & 0xc0U) != 0x80U || (c & 0xc0U) != 0x80U)
            continue;
        const auto code = ((a & 0x0fU) << 12) | ((b & 0x3fU) << 6) | (c & 0x3fU);
        if (!((code >= 0x3400U && code <= 0x4dbfU) || (code >= 0x4e00U && code <= 0x9fffU) ||
              (code >= 0xf900U && code <= 0xfaffU)))
            continue;
        if (i != 0 && i == previous_end) {
            projected += " han";
            for (const char character : text.substr(i - 3, 6)) {
                const auto byte = static_cast<unsigned char>(character);
                projected += hex[byte >> 4];
                projected += hex[byte & 0xfU];
            }
            ++terms;
        }
        previous_end = i + 3;
        i += 2;
    }
    return projected;
}

bool select_history(std::vector<const mira::ConversationSegment *> &selected,
                    const mira::ConversationSegment &source, std::size_t &remaining) {
    const auto bytes = source.text.size() + kHistoryPrefix.size();
    if (bytes > remaining)
        return false;
    selected.push_back(&source);
    remaining -= bytes;
    return true;
}

void append_history(std::vector<mira::ContextItem> &items,
                    const mira::ConversationSegment &source) {
    mira::ContextCandidate candidate;
    candidate.asset_id = source.asset_id;
    candidate.session = source.session;
    candidate.through_event_sequence = source.through_sequence;
    candidate.text = source.text;
    candidate.turns = source.entries;
    auto context = mira::context_items_from_candidate(candidate);
    // A segment starts at a user message. Mark these words as history
    // while preserving the assistant's separate native reply.
    if (!context.empty() && !context.front().content.empty())
        if (auto *text = std::get_if<mira::TextPart>(&context.front().content.front()))
            text->text.insert(0, kHistoryPrefix);
    for (auto &item : context) {
        item.sequence = items.size();
        items.push_back(std::move(item));
    }
}
} // namespace

std::vector<mira::ContextItem> select_dialog_history(mira::SessionId session,
                                                     std::span<const DialogHistoryTurn> turns,
                                                     const std::string &text,
                                                     std::size_t history_bytes) {
    std::vector<mira::ContextItem> selected;
    if (turns.empty() || session.is_nil() || history_bytes == 0)
        return selected;

    const auto history = project(turns.last(std::min(turns.size(), dialog_memory_turns)));
    const auto segmented = mira::segment_conversation(
        session, history, {.window_entries = 2, .max_segment_bytes = kSegmentBytes});
    if (!segmented) {
        std::clog << "mirage: conversation memory segmentation failed\n";
        return selected;
    }
    mira::ContextIndexPolicy policy;
    policy.max_assets = dialog_memory_turns;
    mira::InMemoryContextIndex index(policy);
    for (const auto &segment : segmented.value()) {
        mira::ContextIndexAsset asset;
        asset.id = segment.asset_id;
        asset.session = segment.session;
        asset.text = lexical_projection(segment.text);
        asset.through_event_sequence = segment.through_sequence;
        // Mira validates the exact scope, bounds and forbidden-content
        // markers. An inadmissible optional segment stays out of recall.
        (void)index.upsert_asset(asset);
    }

    mira::ContextQuery query;
    query.session = session;
    query.text = text;
    conversation::truncate_text(query.text, kSegmentBytes);
    query.text = lexical_projection(query.text);
    // Rank the bounded pool before packing the real wire byte budget. A
    // relevant oversized match must leave room for the next usable match.
    const auto result = index.retrieve(
        query, {.top_k = policy.max_assets,
                .token_budget = policy.max_assets * (policy.max_asset_text_bytes / 4 + 8),
                .deadline = std::chrono::milliseconds{50}});
    if (!result) {
        std::clog << "mirage: conversation memory retrieval failed\n";
        return selected;
    }
    std::vector<const mira::ConversationSegment *> selected_segments;
    bool matched = false;
    for (const auto &candidate : result.value().candidates) {
        if (candidate.lexical_score <= 0.0)
            continue;
        matched = true;
        const auto source = std::find_if(
            segmented.value().begin(), segmented.value().end(),
            [&](const auto &segment) { return segment.asset_id == candidate.asset_id; });
        if (source != segmented.value().end())
            (void)select_history(selected_segments, *source, history_bytes);
    }

    // Short follow-ups can have no shared words. Use only the immediate
    // predecessor as an optional continuity cue, with the same content gate.
    if (!matched && !segmented.value().empty()) {
        const auto &last = segmented.value().back();
        if (index.contains(last.asset_id))
            (void)select_history(selected_segments, last, history_bytes);
    }
    // Select by relevance, replay in conversation order. Mira admits the
    // resulting native-role sequence as a group before the current User.
    std::ranges::sort(selected_segments, {}, &mira::ConversationSegment::first_entry);
    for (const auto *segment : selected_segments)
        append_history(selected, *segment);
    return selected;
}

DialogRecallScope::DialogRecallScope(mira::ModelGateway &gateway, mira::TaskId task,
                                     std::vector<mira::ContextItem> recalled) {
    if (recalled.empty())
        return;
    gateway.set_context_supplier(
        [task, recalled = std::move(recalled)](
            const mira::ModelRequest &request,
            const mira::OperationContext &context) -> mira::Result<mira::ModelContextSnapshot> {
            mira::ModelContextSnapshot snapshot;
            if (request.task_id == task && mira::is_builtin_conversation_request(request)) {
                snapshot.candidates = recalled;
                snapshot.prepend_history = true;
                snapshot.current = [context] {
                    return !context.cancelled_or_expired(mira::Timestamp::now());
                };
            }
            return snapshot;
        });
    gateway_ = &gateway;
}

DialogRecallScope::~DialogRecallScope() {
    if (gateway_)
        gateway_->set_context_supplier({});
}

} // namespace mirage::integration::detail
