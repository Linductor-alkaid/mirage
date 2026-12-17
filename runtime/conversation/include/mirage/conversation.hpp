#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mirage::conversation {
// DEC-161: the turn already owns the original text. Empty identity denotes legacy history.
struct Submission {
    std::string message_id, access, reasoning, replaces_turn_id;
    friend bool operator==(const Submission &, const Submission &) = default;
};
// Private journal evidence. Only the owning turn retains the message body.
struct SpeakerSource {
    std::string input_event_id, binding;
    friend bool operator==(const SpeakerSource &, const SpeakerSource &) = default;
};
std::string generate_id();
bool valid_message_id(std::string_view value);
bool valid_access(std::string_view value);
bool valid_reasoning(std::string_view value);

// DEC-049: display projection only; never replayed as instructions/tool authority.
// DEC-093: categorized budget allocation for tool/text/thinking.
inline constexpr std::size_t max_parts = 96;
inline constexpr std::size_t max_event_trace_bytes = 24 * 1024;
inline constexpr std::size_t max_part_text = 16 * 1024;
inline constexpr std::size_t max_content_bytes = 64 * 1024;
// DEC-093: per-category budgets (sum = 64 KiB).
inline constexpr std::size_t max_tool_budget = 40 * 1024;    // input + output
inline constexpr std::size_t max_text_budget = 16 * 1024;    // final response
inline constexpr std::size_t max_thinking_budget = 8 * 1024; // reasoning details
inline constexpr std::string_view terminal_reply_id = "terminal.reply";
struct Part {
    std::string id;
    std::string kind;                // thinking / text / tool
    std::string status = "complete"; // pending / running / complete / failed / cancelled
    std::string text = {};
    std::string name = {};
    std::string input = {};
    std::string output = {};
    bool truncated = false;
    bool omitted_for_display_budget = false;
    friend bool operator==(const Part &, const Part &) = default;
};
// DEC-098: counts include failed/cancelled calls; missing counters mean unmeasured.
struct PhaseTiming {
    std::uint64_t calls = 0, duration_ms = 0;
    friend bool operator==(const PhaseTiming &, const PhaseTiming &) = default;
};
struct Timings {
    PhaseTiming inference, capture, ocr, settlement;
    bool empty() const {
        return !inference.calls && !capture.calls && !ocr.calls && !settlement.calls;
    }
    friend bool operator==(const Timings &, const Timings &) = default;
};
std::string encode_timings(const Timings &);
bool decode_timings(std::string_view, Timings &, std::string &error);
struct DesktopEvidence {
    std::string status, window_id, evidence_id;
    std::string application_id;
    std::string display_id = {};
    bool shared_desktop = false;
    std::string scope = {};
};
// Read-only display projection of DEC-056 metadata; does not confer tool authority.
std::optional<DesktopEvidence> desktop_evidence(const Part &);
// Includes strict JSON/UTF-8 validity, as well as structural and display budgets.
bool valid_parts(const std::vector<Part> &parts);
// DEC-137: enforce display category budgets after metadata projection. Preserves
// row identity/status; older tool details become explicitly non-authoritative
// summaries. Does not repair invalid structure or UTF-8. Never erases rows.
void bound_parts(std::vector<Part> &parts);
// DEC-104: retain a generated answer even when task verification failed. Call
// after settling parts; bounded final text takes priority over earlier text.
void retain_terminal_reply(std::vector<Part> &parts, std::string_view reply);
// JSON is hidden behind product types; both IPC and persistence use this codec.
std::string encode_parts(const std::vector<Part> &parts);
bool decode_parts(std::string_view json, std::vector<Part> &parts, std::string &error);
// Bounded UTF-8 prefix; true when projection was shortened.
bool truncate_text(std::string &text, std::size_t limit);
} // namespace mirage::conversation
