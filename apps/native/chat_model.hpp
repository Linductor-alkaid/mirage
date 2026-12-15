#pragma once
#include <mirage/conversation.hpp>

#include "attachment.hpp"
#include "context_usage.hpp"
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace mirage::native_ui {

struct LocalMessage {
    std::uint64_t id;
    std::string text;
    std::string role = "你";
    std::string status = "未发送";
    std::string turn_id;
    std::optional<std::chrono::steady_clock::time_point> started = {};
    std::optional<std::chrono::milliseconds> duration = {};
    std::uint64_t preview_sequence = 0;
    std::string preview_request = {};
    bool preview_truncated = false;
    std::vector<conversation::Part> parts = {};
    std::uint64_t process_sequence = 0;
    conversation::Timings timings = {};
    std::vector<std::string> expanded_parts = {};
    std::string error = {}; // host failure detail, never model-authored text
};

struct ContextReference {
    std::uint64_t message_id;
    std::string role;
    std::string text;
    std::uint64_t id;
};

struct LocalSession {
    std::uint64_t id;
    std::string title = "新对话";
    std::string draft;
    std::vector<LocalMessage> messages;
    float scroll_offset = 0;
    std::string remote_id;
    bool running = false;
    bool submitting = false;
    std::string submitted_text;
    std::vector<ContextReference> references;
    std::vector<std::uint64_t> submitted_references;
    std::optional<ContextUsage> context_usage;
    std::uint64_t usage_sequence = 0;
    std::vector<TextAttachment> attachments = {};
    std::vector<std::uint64_t> submitted_attachments = {};
    std::string access = "default";
    std::string reasoning = "";
    bool attachment_loading = false;
    std::uint64_t attachment_generation = 0;
    std::string pending_prompt = {};
    std::string pending_access = {};
    std::string pending_reasoning = {};
    bool deleting = false;
    std::string edit_turn_id = {};
    std::string edit_saved_draft = {};
    std::uint64_t latest_sequence = 0;
    std::vector<std::string> retired_turns = {};
    float scroll_extent = 0;
    bool follow_output = true;
    std::int64_t updated_at_ms = 0;
    std::uint64_t activity_order = 0;
};

// UI-thread-only preview state with bounded per-session messages. IDs are never
// reused, and switching sessions preserves drafts. This is not a parallel
// Runtime task state model.
class ChatModel {
  public:
    static constexpr std::size_t max_messages = 80;
    static constexpr std::size_t max_preview_bytes = 16 * 1024;

    ChatModel();
    bool create_session();
    bool new_draft();
    bool delete_session(std::uint64_t id);
    void reconcile_remote_sessions(const std::vector<std::string> &remote_ids);
    std::size_t history_count() const;
    bool select_session(std::uint64_t id);
    void clear_current();
    bool clear_session(std::uint64_t id);
    bool set_draft(const std::string &text);
    bool submit();
    bool bind_remote(std::uint64_t id, const std::string &remote);
    bool reference_message(std::uint64_t message_id);
    bool reference_excerpt(std::uint64_t message_id, const std::string &text);
    void remove_reference_instance(std::uint64_t id);
    bool edit_last_input(std::uint64_t message_id);
    void cancel_edit();
    void reconcile_turns(std::uint64_t id, const std::vector<std::string> &turns,
                         std::uint64_t newest_sequence, bool preserve_usage = false);
    void remove_reference(std::uint64_t message_id);
    void apply_context_usage(std::uint64_t id, std::optional<ContextUsage> usage,
                             std::uint64_t sequence, std::uint64_t newest_sequence);
    bool attach(std::uint64_t session_id, TextAttachment attachment,
                std::optional<std::uint64_t> generation = {});
    void remove_attachment(std::uint64_t id);
    std::string submission_text() const;
    void acknowledge_submission(std::uint64_t id);
    LocalSession *find(std::uint64_t id);
    void apply_turn(std::uint64_t id, const std::string &turn, const std::string &status,
                    const std::string &user, const std::string &reply, const std::string &error,
                    std::optional<ContextUsage> usage = {}, std::uint64_t sequence = 0,
                    const std::string &replaces = {},
                    std::optional<std::int64_t> recorded_at_ms = {});
    void apply_process(std::uint64_t session, const std::string &turn,
                       const std::vector<conversation::Part> &parts, std::uint64_t sequence,
                       bool pending = false, bool live_update = true,
                       const conversation::Timings &timings = {});
    void toggle_part(std::uint64_t session, std::uint64_t message, const std::string &part);
    void apply_preview(std::uint64_t id, const std::string &turn, const std::string &request,
                       std::uint64_t sequence, const std::string &text, bool truncated);
    LocalSession &current();
    const LocalSession &current() const;
    const std::vector<LocalSession> &sessions() const { return sessions_; }
    std::vector<const LocalSession *> history_sessions() const;
    const std::string &notice() const { return notice_; }

  private:
    std::vector<LocalSession> sessions_;
    std::size_t selected_ = 0;
    std::uint64_t next_session_ = 1;
    std::uint64_t next_message_ = 1;
    std::uint64_t next_reference_ = 1;
    std::uint64_t next_attachment_ = 1;
    std::string notice_;
    std::uint64_t next_activity_ = 1;
    std::int64_t latest_activity_ms_ = 0;
    void touch(LocalSession &session, std::optional<std::int64_t> recorded_at_ms = {});
};

} // namespace mirage::native_ui
