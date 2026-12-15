#pragma once
#include <algorithm>
#include <mira/perception_history.hpp>
#include <mirage/integration/desktop_perception.hpp>

namespace mirage::integration::detail {
// The capture worker owns the desktop projection and serializes access to Mira history.
class PerceptionJournal {
    using Clock = std::chrono::steady_clock;
    using History = mira::perception::History<PerceptionEvent, PerceptionPreview>;
    History history_;
    desktop::VisualScene scene_;
    bool scene_valid_ = false;
    bool temporal_source_ready_ = false;
    std::string scene_error_;
    Clock::time_point scene_at_{};
    std::uint64_t next_content_ = 0;
    PerceptionMediaActivity media_;
    bool recognition_deferred_ = false;
    std::string recognition_reason_;
    std::optional<PerceptionTracking> tracking_;
    bool append_events(std::vector<PerceptionEvent> events,
                       std::shared_ptr<const PerceptionPreview> preview, Clock::time_point now) {
        const auto bytes = preview ? preview->image.pixels.capacity() : 0;
        return history_.append(std::move(events), std::move(preview), bytes, now);
    }
    void clear_scene() {
        temporal_source_ready_ = false;
        media_ = {};
        recognition_deferred_ = false;
        recognition_reason_.clear();
        tracking_.reset();
        scene_ = desktop::VisualScene(scene_.snapshot().source_session);
        scene_valid_ = false;
    }

  public:
    explicit PerceptionJournal(std::string source_session = "perception")
        : scene_(std::move(source_session)) {}
    // A later sampled frame has no recognized coverage. Hide the current scene
    // instead of advancing its frame sequence with stale objects. Historical
    // events/previews and their original ages remain available.
    void suspend_scene(std::string reason, std::optional<PerceptionTracking> tracking = {}) {
        scene_valid_ = false;
        scene_error_ = "unrecognized_current_frame";
        recognition_deferred_ = true;
        recognition_reason_ = reason.substr(0, 64);
        if (tracking && tracking->tracks.size() <= 8 && tracking->candidates.size() <= 8)
            tracking_ = std::move(tracking);
        else
            tracking_.reset();
    }
    void focus(const desktop::WindowGeometry &roi) {
        history_.focus(roi.x, roi.y, roi.width, roi.height);
    }
    void mark_gap() { history_.mark_gap(); }
    void clear() {
        history_.clear();
        clear_scene();
    }
    void acknowledge(std::uint64_t cursor, Clock::time_point now) {
        history_.acknowledge(cursor, now);
    }
    void acknowledge_frame(const std::string &id) { history_.acknowledge_frame(id); }
    void collect(Clock::time_point now) { history_.collect(now); }
    std::uint64_t source_epoch() const {
        return temporal_source_ready_ ? history_.source_epoch() : 0;
    }
    // DEC-152: visual history only; never change objects, recognition age/media,
    // upstream drop accounting or confirmed evidence from a CV sample.
    bool append_temporal(PerceptionEvent event, std::shared_ptr<const PerceptionPreview> preview,
                         Clock::time_point now) {
        if (!source_epoch() || event.source_epoch != source_epoch() || !event.frame_sequence ||
            event.kind != "visual_sample" || !event.temporal_keyframe || event.confirmed ||
            event.entity || !preview || preview->id.empty() ||
            preview->image.source_sequence != event.frame_sequence ||
            preview->image.pixels.empty() ||
            preview->image.pixels.capacity() > History::max_frame_bytes)
            return false;
        return append_events({std::move(event)}, std::move(preview), now);
    }
    // Preview is already <=1 MiB; there is no retained full-size image here.
    bool append(PerceptionSample sample, std::shared_ptr<const PerceptionPreview> preview,
                Clock::time_point now) {
        const auto status =
            history_.begin_sample(sample.source_epoch, sample.dropped, sample.resync);
        if (!status.accepted)
            return false;
        if (status.changed_source)
            clear_scene();
        temporal_source_ready_ = sample.ok && !sample.cancelled && !sample.skipped;
        media_ = sample.media;
        recognition_deferred_ = sample.recognition_deferred;
        recognition_reason_ = sample.recognition_reason.substr(0, 64);
        const bool tracking_fits =
            !sample.tracking ||
            (sample.tracking->tracks.size() <= 8 && sample.tracking->candidates.size() <= 8 &&
             sample.tracking->error.size() <= 64 &&
             std::all_of(
                 sample.tracking->tracks.begin(), sample.tracking->tracks.end(),
                 [](const auto &t) { return t.state.size() <= 32 && t.evidence.size() <= 64; }));
        tracking_ = tracking_fits ? std::move(sample.tracking)
                                  : std::optional<PerceptionTracking>{PerceptionTracking{}};
        if (!tracking_fits) {
            tracking_->error = "tracking_projection_budget_exceeded";
            tracking_->requires_recognition = true;
        }
        if (sample.objects_complete && sample.objects.size() <= 256) {
            std::vector<desktop::VisualSceneObject> objects;
            const bool gap = status.gap;
            for (auto &entry : sample.objects) {
                auto object = std::move(entry.object);
                const auto *old = scene_.find(object.id);
                const bool same =
                    scene_valid_ && old && old->object.incarnation == object.incarnation;
                if (!entry.content_observed) {
                    if (!same)
                        continue;
                    auto previous = old->object;
                    previous.identity_confirmed = false;
                    previous.pending = true;
                    object = std::move(previous);
                }
                const bool changed =
                    !same || gap || entry.invalidate_content || old->object.text != object.text ||
                    old->object.label != object.label || old->object.source != object.source;
                object.content_revision = changed ? ++next_content_ : old->object.content_revision;
                objects.push_back(std::move(object));
            }
            const auto baseline = scene_.snapshot();
            auto applied = scene_.apply({baseline.source_session,
                                         sample.source_epoch,
                                         sample.frame_sequence,
                                         scene_.revision(),
                                         true,
                                         objects,
                                         {}});
            scene_valid_ = applied.ok;
            scene_error_ = applied.ok ? std::string{} : applied.error.code;
            if (!sample.recognition_deferred)
                scene_at_ = now;
        } else {
            scene_valid_ = false;
            scene_error_ = sample.objects.size() > 256 ? "object_projection_budget_exceeded"
                                                       : "incomplete_object_projection";
        }
        (void)append_events(std::move(sample.events), std::move(preview), now);
        return true;
    }
    PerceptionView view() const {
        PerceptionView out;
        auto snapshot = history_.snapshot();
        out.newest = snapshot.newest;
        out.oldest = snapshot.oldest;
        out.source_epoch = snapshot.source_epoch;
        out.media = media_;
        out.recognition_deferred = recognition_deferred_;
        out.recognition_reason = recognition_reason_;
        out.tracking = tracking_;
        out.resync = snapshot.resync;
        out.gap_generation = snapshot.gap_generation;
        out.dropped = snapshot.dropped;
        out.filtered = snapshot.filtered;
        out.journal_bytes = snapshot.journal_bytes;
        out.preview_bytes = snapshot.preview_bytes;
        out.scene_error = scene_error_;
        out.scene_observed_at = scene_at_;
        out.scene_gap = snapshot.gap_generation;
        if (scene_valid_)
            out.scene = scene_.snapshot();
        out.events = std::move(snapshot.events);
        out.previews = std::move(snapshot.previews);
        return out;
    }
};
} // namespace mirage::integration::detail
