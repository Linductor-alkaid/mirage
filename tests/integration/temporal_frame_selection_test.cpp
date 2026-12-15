#include "../../integration/mira/src/perception_storyboard.hpp"
#include "../../integration/mira/src/perception_temporal_selection.hpp"
#include "../../integration/mirador/src/layered_visual_sampler.hpp"
#include "../../integration/mirador/src/perception_journal.hpp"
#include "../../integration/mirador/src/temporal_frame_sampler.hpp"
#include "../support/test.hpp"
#include <atomic>
#include <iostream>
#include <kairo/executor.hpp>
#include <limits>
#include <mirage/integration/continuous_desktop_session.hpp>
#include <thread>

namespace {
using namespace mirage::integration;
using namespace std::chrono_literals;
namespace d = mirage::desktop;
namespace m = mirador;
using Clock = std::chrono::steady_clock;
bool is(const char *reason, const char *expected) {
    return reason && std::string_view(reason) == expected;
}
m::ChangeReport report(double area) {
    m::ChangeReport out;
    out.reason = m::ChangeReason::kBlockDiff;
    out.changed_area_ratio = area;
    out.classification =
        area == 0 ? m::ChangeClassification::kNone : m::ChangeClassification::kPartial;
    return out;
}
d::ImageFrame pixels(int value = 50) {
    d::ImageFrame image;
    image.width = image.height = 128;
    image.stride = 128 * 4;
    image.pixels.assign(image.stride * 128, static_cast<std::uint8_t>(value));
    return image;
}
std::shared_ptr<PerceptionPreview> preview(std::uint64_t sequence, Clock::time_point at) {
    auto p = std::make_shared<PerceptionPreview>();
    p->id = "temporal-" + std::to_string(sequence);
    p->observed_at = at;
    p->image = pixels();
    p->image.source_sequence = sequence;
    return p;
}
PerceptionEvent event(std::uint64_t sequence, const char *reason = "motion_integral") {
    PerceptionEvent e;
    e.source_epoch = 1;
    e.frame_sequence = sequence;
    e.kind = "visual_sample";
    e.text = reason;
    e.temporal_keyframe = true;
    e.width = e.height = 128;
    return e;
}
void monotonic_retention_and_retry() {
    detail::TemporalFrameSampler sampler;
    const auto at = Clock::now();
    MIRAGE_CHECK(!sampler.sample(0, 1, at, report(1)));
    MIRAGE_CHECK(is(sampler.sample(1, 1, at, report(0)), "bootstrap"));
    sampler.retained();
    for (int i = 1; i < 16; ++i)
        MIRAGE_CHECK(!sampler.sample(1, std::uint64_t(i + 1), at + i * 200ms, report(1.0 / 16)));
    MIRAGE_CHECK(is(sampler.sample(1, 17, at + 3200ms, report(1.0 / 16)), "motion_integral"));
    // Failed preview/filtered delivery must not consume the selection budget.
    MIRAGE_CHECK(is(sampler.sample(1, 18, at + 3400ms, report(0)), "motion_integral"));
    sampler.retained();
    MIRAGE_CHECK(!sampler.sample(1, 18, at + 3500ms, report(1)));
    MIRAGE_CHECK(!sampler.sample(1, 19, at + 3300ms, report(1)));
    MIRAGE_CHECK(
        !sampler.sample(1, 19, at + 3500ms, report(std::numeric_limits<double>::quiet_NaN())));
    MIRAGE_CHECK(!sampler.sample(1, 19, at + 3600ms, report(1))); // Minimum gap.
    MIRAGE_CHECK(is(sampler.sample(1, 20, at + 5400ms, report(.5)), "large_change"));
    sampler.retained();
    MIRAGE_CHECK(is(sampler.sample(1, 21, at + 15400ms, report(0)), "maximum_gap"));
    sampler.retained();
    MIRAGE_CHECK(is(sampler.sample(2, 1, at + 15600ms, report(0)), "bootstrap"));
    sampler.reset();
    MIRAGE_CHECK(is(sampler.sample(1, 1, at, report(0)), "bootstrap"));
    sampler.retained();
    MIRAGE_CHECK(!sampler.sample(1, 2, at + 200ms, report(.4)));
    MIRAGE_CHECK(!sampler.sample(1, 3, at + 400ms, report(.4)));
    MIRAGE_CHECK(!sampler.sample(1, 4, at + 4s, report(.4))); // Sampling gap resets integral.
    MIRAGE_CHECK(!sampler.sample(1, 5, at + 4200ms, report(.4)));
}
void journal_storyboard_and_consumption() {
    detail::PerceptionJournal journal;
    const auto at = Clock::now();
    PerceptionSample recognized;
    recognized.ok = recognized.objects_complete = true;
    recognized.source_epoch = recognized.frame_sequence = 1;
    recognized.media = {true, .1, .1, .8, .8};
    recognized.dropped = 3;
    journal.append(recognized, {}, at);
    const auto before = journal.view();
    auto first = preview(2, at + 1s), second = preview(3, at + 3s);
    MIRAGE_CHECK(journal.append_temporal(event(2), first, at + 1s));
    MIRAGE_CHECK(journal.append_temporal(event(3, "maximum_gap"), second, at + 3s));
    auto view = journal.view();
    MIRAGE_CHECK(view.scene_observed_at == before.scene_observed_at);
    MIRAGE_CHECK(view.scene && before.scene &&
                 view.scene->frame_sequence == before.scene->frame_sequence);
    MIRAGE_CHECK(view.media.active && view.media.x == .1 && view.dropped == 3);
    MIRAGE_CHECK(!view.events[0].confirmed && !view.events[0].entity);
    auto stale = event(4);
    stale.source_epoch = 9;
    MIRAGE_CHECK(!journal.append_temporal(stale, preview(4, at + 4s), at + 4s));
    // Recognition finishing later for the same source frame retains only one preview slot.
    recognized.frame_sequence = 2;
    recognized.events = {event(2)};
    recognized.events.front().temporal_keyframe = false;
    journal.append(recognized, first, at + 1s);
    MIRAGE_CHECK(journal.view().previews.size() == 2 && journal.view().dropped == 3);
    view = journal.view();
    view.state = "sampling";
    detail::PerceptionContentEvidence evidence;
    evidence.sync(view);
    const auto selection =
        detail::select_temporal_frames(view, evidence, "test", 30s, 4, at + 4s, {});
    MIRAGE_CHECK(selection.ids.size() == 2);
    const auto board = detail::make_perception_storyboard(view, selection.ids, at + 4s, {});
    MIRAGE_CHECK(board);
    if (board) {
        const mira::JsonValue meta{board.value().metadata};
        const auto &tiles = *meta.find("tiles")->as_array();
        MIRAGE_CHECK(*tiles[0].find("selection_reason")->as_string() == "motion_integral");
        MIRAGE_CHECK(*tiles[1].find("selection_reason")->as_string() == "maximum_gap");
        MIRAGE_CHECK(!*meta.find("input_actionable")->as_boolean());
    }
    const auto offered = evidence.offer(view, selection.ids, at + 4s);
    MIRAGE_CHECK(offered && evidence.size() == 0); // Packaging/offer is not model consumption.
    if (offered) {
        MIRAGE_CHECK(evidence.consumed(*offered, at + 4s));
        MIRAGE_CHECK(evidence.size() == 2);
        MIRAGE_CHECK(detail::select_temporal_frames(view, evidence, "test", 30s, 4, at + 4s, {})
                         .ids.empty());
    }
    journal.focus({500, 500, 10, 10});
    MIRAGE_CHECK(!journal.append_temporal(event(4), preview(4, at + 4s), at + 4s));
    journal.focus({0, 0, 128, 128});
    for (std::uint64_t n = 4; n < 310; ++n)
        MIRAGE_CHECK(journal.append_temporal(event(n), preview(n, at + 5s), at + 5s));
    view = journal.view();
    MIRAGE_CHECK(view.events.size() == 256 && view.previews.size() == 8);
    MIRAGE_CHECK(view.preview_bytes <= (8u << 20) && view.journal_bytes <= (256u << 10));
    MIRAGE_CHECK(view.dropped > 3);
    journal.clear();
    MIRAGE_CHECK(journal.view().previews.empty());
    MIRAGE_CHECK(!journal.append_temporal(event(400), preview(400, at + 6s), at + 6s));
}
// Paired replay of identical pixels/timestamps using the real Mirador report.
// The baseline is the existing media-keyframe condition, not a claimed legacy product run.
void paired_pixel_replay() {
    for (const auto period : {100ms, 200ms}) {
        for (const bool moving : {false, true}) {
            detail::TemporalFrameSampler sampler;
            std::optional<m::ChangeSignature> previous;
            m::ChangeDetectionParams params;
            params.fingerprint_early_exit = false;
            const auto at = Clock::now();
            unsigned baseline = 0, motion = 0;
            const auto count = int(30000 / period.count());
            for (int n = 0; n < count; ++n) {
                auto image = pixels();
                const auto phase = int(n * period.count() / 200);
                const int step = moving ? phase % 16 : 0;
                const int x0 = 32 + (step < 8 ? step : 15 - step) * 4;
                for (int y = 48; y < 80; ++y)
                    for (int x = x0; x < x0 + 16; ++x)
                        for (int c = 0; c < 3; ++c)
                            image.pixels[y * image.stride + x * 4 + c] = 220;
                auto frame =
                    detail::sampled_frame(image, "replay", std::uint64_t(n + 1), at + n * period);
                auto signature = m::make_change_signature(frame.image, params);
                MIRAGE_CHECK(signature);
                if (!signature)
                    return;
                auto change = report(0);
                if (previous) {
                    auto delta = m::detect_change(*previous, signature.value(), params);
                    MIRAGE_CHECK(delta);
                    if (!delta)
                        return;
                    change = delta.take_value();
                    if (change.classification != m::ChangeClassification::kNone &&
                        change.frame_similarity < .92)
                        ++baseline;
                }
                if (sampler.sample(1, std::uint64_t(n + 1), frame.timestamp, change)) {
                    sampler.retained();
                    ++motion;
                }
                previous = signature.take_value();
            }
            std::cout << "replay: moving=" << moving << " frames=" << count
                      << " period_ms=" << period.count()
                      << " media_keyframe_candidates=" << baseline
                      << " temporal_retained=" << motion << '\n';
            MIRAGE_CHECK(baseline == 0);
            MIRAGE_CHECK(moving ? (motion >= 3 && motion <= 15) : motion == 3);
        }
    }
}

struct Source {
    std::atomic<unsigned> captures{0}, calls{0}, closed{0};
    std::atomic<bool> hold{false}, authorized{true};
};
class Raw final : public d::DesktopCaptureSession {
    std::shared_ptr<Source> source_;

  public:
    explicit Raw(std::shared_ptr<Source> source) : source_(std::move(source)) {}
    ~Raw() override { ++source_->closed; }
    bool reusable() const override { return true; }
    d::CaptureOutcome capture(const d::CaptureLimits &, const d::CancelToken &cancel) override {
        if (cancel.cancelled())
            return {false, true, {}, {"cancelled", "stopped"}};
        const auto sequence = ++source_->captures;
        auto image = pixels(source_->hold ? (sequence % 2 ? 50 : 200) : 50);
        image.source_sequence = sequence;
        return {true, false, std::move(image), {}};
    }
};
template <class F> bool until(F predicate) {
    const auto end = Clock::now() + 6s;
    while (!predicate()) {
        if (Clock::now() >= end)
            return false;
        std::this_thread::sleep_for(1ms);
    }
    return true;
}
void actual_worker_and_slow_recognition() {
    kairo::Executor owner;
    kairo::ExecutorConfig config;
    config.min_threads = 2;
    config.max_threads = 6;
    config.queue_capacity = config.max_in_flight_tasks = 64;
    MIRAGE_CHECK(owner.initialize(config).ok);
    auto state = std::make_shared<Source>();
    PerceptionSessionOptions options;
    options.source_id = "temporal-worker";
    options.sample_period = 100ms;
    options.temporal_motion = true;
    options.authorized = [state] { return state->authorized.load(); };
    auto source = connect_layered_desktop(
        owner, std::make_unique<Raw>(state), options,
        [state](const auto &image, const auto &, const auto &, const auto &cancel, auto, auto,
                auto generation, const auto &) {
            ++state->calls;
            while (state->hold && !cancel.cancelled())
                std::this_thread::sleep_for(1ms);
            PerceptionSample sample;
            sample.cancelled = cancel.cancelled();
            sample.ok = sample.objects_complete = !sample.cancelled;
            sample.source_epoch = generation;
            sample.frame_sequence = image.source_sequence;
            return sample;
        },
        5s);
    MIRAGE_CHECK(source.feed && source.session);
    if (source.feed) {
        MIRAGE_CHECK(until([&] { return !source.feed->view().previews.empty(); }));
        const auto before = source.feed->view();
        state->hold = true;
        MIRAGE_CHECK(until([&] {
            const auto view = source.feed->view();
            return state->calls >= 2 && view.previews.size() >= 2;
        }));
        const auto during = source.feed->view();
        MIRAGE_CHECK(during.dispatch && during.dispatch->pending && !during.scene);
        MIRAGE_CHECK(during.scene_observed_at == before.scene_observed_at);
        MIRAGE_CHECK(state->calls == 2 && during.previews.size() <= 8);
        MIRAGE_CHECK(during.dispatch->temporal_retained >= 2 &&
                     during.dispatch->temporal_candidates == during.dispatch->temporal_retained &&
                     during.dispatch->temporal_rejected == 0);
        MIRAGE_CHECK(std::any_of(during.events.begin(), during.events.end(), [](const auto &e) {
            return e.temporal_keyframe && e.text == "large_change" && !e.confirmed;
        }));
        state->authorized = false;
        MIRAGE_CHECK(until([&] { return source.feed->view().state == "stopped"; }));
        MIRAGE_CHECK(source.feed->view().previews.empty());
    }
    source.session.reset();
    source.feed.reset();
    MIRAGE_CHECK(state->closed == 1);
    owner.shutdown(true);
}
void default_event_mode_and_executor_first_shutdown() {
    kairo::Executor owner;
    kairo::ExecutorConfig config;
    config.min_threads = 2;
    config.max_threads = 6;
    MIRAGE_CHECK(owner.initialize(config).ok);
    auto state = std::make_shared<Source>();
    PerceptionSessionOptions options;
    options.source_id = "temporal-disabled";
    options.sample_period = 100ms;
    MIRAGE_CHECK(!options.temporal_motion);
    auto source = connect_layered_desktop(
        owner, std::make_unique<Raw>(state), options,
        [state](const auto &image, const auto &, const auto &, const auto &, auto, auto,
                auto generation, const auto &) {
            ++state->calls;
            PerceptionSample sample;
            sample.ok = sample.objects_complete = true;
            sample.source_epoch = generation;
            sample.frame_sequence = image.source_sequence;
            return sample;
        },
        5s);
    MIRAGE_CHECK(source.feed);
    if (source.feed) {
        MIRAGE_CHECK(until([&] { return source.feed->view().frames >= 5; }));
        const auto view = source.feed->view();
        MIRAGE_CHECK(view.previews.empty() && view.events.empty() && state->calls == 1);
        MIRAGE_CHECK(view.dispatch && view.dispatch->temporal_candidates == 0);
    }
    owner.shutdown(true);
    source.session.reset();
    source.feed.reset();
    MIRAGE_CHECK(state->closed == 1);
}
} // namespace
int main() {
    monotonic_retention_and_retry();
    journal_storyboard_and_consumption();
    paired_pixel_replay();
    actual_worker_and_slow_recognition();
    default_event_mode_and_executor_first_shutdown();
    return mirage::testing::finish("temporal_frame_selection_test");
}
