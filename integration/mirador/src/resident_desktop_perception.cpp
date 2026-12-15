#include "task_attention.hpp"
#include <mirage/integration/continuous_desktop_session.hpp>

#include <algorithm>
#include <mira/core_contracts.hpp>
#include <mutex>
#include <utility>

namespace mirage::integration {
namespace {
class SharedSession final : public desktop::DesktopCaptureSession {
    std::shared_ptr<desktop::DesktopCaptureSession> source_;

  public:
    explicit SharedSession(std::shared_ptr<desktop::DesktopCaptureSession> source)
        : source_(std::move(source)) {}
    FrameView latest_frame() const override { return source_->latest_frame(); }
    std::uint64_t source_sequence() const override { return source_->source_sequence(); }
    desktop::CaptureOutcome capture(const desktop::CaptureLimits &limits,
                                    const desktop::CancelToken &cancel) override {
        return source_->capture(limits, cancel);
    }
    desktop::CaptureOutcome
    capture_presented(const desktop::CaptureLimits &limits, const desktop::CancelToken &cancel,
                      const desktop::CapturePresentation &presentation) override {
        return source_->capture_presented(limits, cancel, presentation);
    }
    desktop::SharedPointerQueryOutcome
    pointer_position(const desktop::CancelToken &cancel) override {
        return source_->pointer_position(cancel);
    }
    desktop::InputOutcome input(const desktop::SharedInputAction &action,
                                const desktop::InputLimits &limits,
                                const desktop::CancelToken &cancel) override {
        return source_->input(action, limits, cancel);
    }
    bool reusable() const override { return source_->reusable(); }
    bool input_supported() const override { return source_->input_supported(); }
    bool timed_press_supported() const override { return source_->timed_press_supported(); }
};
struct Resource {
    mutable std::mutex mutex; // Resource lifetime only; payloads stay in the existing mailboxes.
    std::shared_ptr<desktop::DesktopCaptureSession> session;
    std::shared_ptr<DesktopPerceptionFeed> feed;
    PerceptionSessionOptions options;
    desktop::CancelToken stopped;
    bool interactive = false;

    bool valid() const {
        try {
            return !stopped.cancelled() && !options.cancelled.cancelled() &&
                   (!options.authorized || options.authorized());
        } catch (...) {
            return false;
        }
    }
    std::shared_ptr<desktop::DesktopCaptureSession> acquire() const {
        std::lock_guard lock(mutex);
        return valid() ? session : nullptr;
    }
    void stop() {
        stopped.request_cancel();
        std::shared_ptr<desktop::DesktopCaptureSession> retired;
        {
            std::lock_guard lock(mutex);
            retired = std::move(session);
        }
        // Join outside the lifetime lock. Active finite calls keep their own reference.
        retired.reset();
    }
};
struct Access {
    std::shared_ptr<Resource> resource;
    PerceptionSessionOptions task;
    bool input_allowed = false;
    bool valid() const {
        try {
            return resource->valid() && !task.cancelled.cancelled() &&
                   (!task.authorized || task.authorized());
        } catch (...) {
            return false;
        }
    }
    desktop::CancelToken cancel(const desktop::CancelToken &parent) const {
        return desktop::CancelToken{
            [self = *this, parent] { return parent.cancelled() || !self.valid(); }};
    }
};
class SessionLease final : public desktop::DesktopCaptureSession {
    Access access_;

  public:
    explicit SessionLease(Access access) : access_(std::move(access)) {}
    FrameView latest_frame() const override {
        auto session = access_.valid() ? access_.resource->acquire() : nullptr;
        return session ? session->latest_frame() : FrameView{};
    }
    std::uint64_t source_sequence() const override {
        auto session = access_.valid() ? access_.resource->acquire() : nullptr;
        return session ? session->source_sequence() : 0;
    }
    desktop::CaptureOutcome capture(const desktop::CaptureLimits &limits,
                                    const desktop::CancelToken &cancel) override {
        return capture_presented(limits, cancel, {});
    }
    desktop::CaptureOutcome
    capture_presented(const desktop::CaptureLimits &limits, const desktop::CancelToken &cancel,
                      const desktop::CapturePresentation &presentation) override {
        auto session = access_.valid() ? access_.resource->acquire() : nullptr;
        return session ? session->capture_presented(limits, access_.cancel(cancel), presentation)
                       : desktop::CaptureOutcome{
                             false, true, {}, {"cancelled", "Perception lease retired"}};
    }
    desktop::SharedPointerQueryOutcome
    pointer_position(const desktop::CancelToken &cancel) override {
        auto session = access_.valid() ? access_.resource->acquire() : nullptr;
        return session ? session->pointer_position(access_.cancel(cancel))
                       : desktop::SharedPointerQueryOutcome{
                             false, true, {}, 0, 0, 0, {"cancelled", "Perception lease retired"}};
    }
    desktop::InputOutcome input(const desktop::SharedInputAction &action,
                                const desktop::InputLimits &limits,
                                const desktop::CancelToken &cancel) override {
        if (!access_.input_allowed)
            return {false,
                    false,
                    {"permission_denied", "Observation lease has no input access"},
                    false,
                    true};
        auto session = access_.valid() ? access_.resource->acquire() : nullptr;
        return session ? session->input(action, limits, access_.cancel(cancel))
                       : desktop::InputOutcome{
                             false, true, {"cancelled", "Perception lease retired"}, false, true};
    }
    bool reusable() const override { return access_.valid(); }
    bool input_supported() const override {
        if (!access_.input_allowed)
            return false;
        auto session = access_.valid() ? access_.resource->acquire() : nullptr;
        return session && session->input_supported();
    }
    bool timed_press_supported() const override {
        if (!access_.input_allowed)
            return false;
        auto session = access_.valid() ? access_.resource->acquire() : nullptr;
        return session && session->timed_press_supported();
    }
};
class FeedLease final : public DesktopPerceptionFeed {
    Access access_;
    mutable mira::perception::Consumer<detail::DesktopProjection> consumer_;

  public:
    explicit FeedLease(Access access)
        : access_(std::move(access)), consumer_(access_.resource->feed->view()) {}
    PerceptionView view() const override {
        PerceptionView result;
        if (!access_.valid()) {
            result.state = "stopped";
            result.attention = consumer_.attention.update(result);
            return result;
        }
        result = access_.resource->feed->view();
        if (!access_.valid()) {
            result = {};
            result.state = "stopped";
        }
        result.consumer_start = consumer_.start();
        result.resync = consumer_.needs_sync(result);
        consumer_.project(result);
        return result;
    }
    bool acknowledge(std::uint64_t cursor) override {
        if (!access_.valid())
            return false;
        const auto current = access_.resource->feed->view();
        return access_.valid() &&
               consumer_.acknowledge(current, cursor, current.newest, current.source_epoch,
                                     detail::DesktopProjection::gap(current)) ==
                   mira::perception::Receipt::accepted;
    }
    PerceptionAcknowledgement acknowledge_delivery(const PerceptionDelivery &delivery) override {
        using mira::perception::Receipt;
        if (!access_.valid())
            return PerceptionAcknowledgement::unavailable;
        const auto current = access_.resource->feed->view();
        if (!access_.valid())
            return PerceptionAcknowledgement::unavailable;
        switch (consumer_.acknowledge(current, delivery.cursor, delivery.newest,
                                      delivery.source_epoch, delivery.gap_generation)) {
        case Receipt::accepted:
            return PerceptionAcknowledgement::accepted;
        case Receipt::unavailable:
            return PerceptionAcknowledgement::unavailable;
        case Receipt::source_changed:
            return PerceptionAcknowledgement::source_changed;
        case Receipt::source_gap:
            return PerceptionAcknowledgement::source_gap;
        case Receipt::invalid_cursor:
            return PerceptionAcknowledgement::invalid_cursor;
        }
        return PerceptionAcknowledgement::rejected;
    }
    bool acknowledge_frame(const std::string &id) override {
        return consumer_.acknowledge_frame(view(), id);
    }
    bool request_fresh(std::chrono::steady_clock::time_point deadline) override {
        return access_.valid() && access_.resource->feed->request_fresh(deadline);
    }
    void focus(const desktop::WindowGeometry &region) override {
        // Focus is consumer-local; one task must not suppress another task's
        // events. A non-positive extent clears the attention region (DEC-118).
        if (!access_.valid())
            return;
        (void)consumer_.attention.region(region, access_.resource->feed->view());
    }
    bool focus_object(const desktop::VisualSemanticBinding &binding) override {
        return access_.valid() &&
               consumer_.attention.object(binding, access_.resource->feed->view());
    }
    bool focus_objects(const std::vector<PerceptionFocusTarget> &targets) override {
        return access_.valid() &&
               consumer_.attention.objects(targets, access_.resource->feed->view());
    }
    std::unique_ptr<PerceptionPause> pause() override {
        return access_.valid() ? access_.resource->feed->pause() : nullptr;
    }
    std::string wait(std::uint64_t after, std::chrono::milliseconds timeout,
                     const desktop::CancelToken &cancel) override {
        after = std::max(after, consumer_.start());
        const auto deadline =
            std::chrono::steady_clock::now() +
            std::clamp(timeout, std::chrono::milliseconds{0}, std::chrono::milliseconds{30000});
        const auto initial = view();
        for (;;) {
            if (cancel.cancelled() || !access_.valid())
                return "cancelled";
            const auto current = view();
            if (const auto *reason = consumer_.attention.poll(initial, current, after))
                return reason;
            if (std::chrono::steady_clock::now() >= deadline)
                return "timeout";
            bool attention_invalidated = false;
            const bool watch_attention = current.attention && current.attention->active;
            const desktop::CancelToken attentive{[&] {
                if (cancel.cancelled())
                    return true;
                if (!access_.valid()) {
                    PerceptionView retired;
                    retired.state = "stopped";
                    (void)consumer_.attention.update(retired);
                    return true;
                }
                if (!watch_attention)
                    return false;
                attention_invalidated = !consumer_.attention.update(access_.resource->feed->view())
                                             .invalidation_reason.empty();
                return attention_invalidated;
            }};
            const auto status =
                access_.resource->feed->wait(current.newest,
                                             std::chrono::duration_cast<std::chrono::milliseconds>(
                                                 deadline - std::chrono::steady_clock::now()),
                                             attentive);
            if (cancel.cancelled() || !access_.valid())
                return "cancelled";
            if (attention_invalidated)
                return "attention_invalidated";
            if (status != "event")
                return status;
        }
    }
};
} // namespace

struct ResidentDesktopPerception::Impl {
    explicit Impl(PerceptionSessionFactory value) : factory(std::move(value)) {}
    std::mutex mutex; // Serializes owner replacement, not task/observation transport.
    PerceptionSessionFactory factory;
    std::shared_ptr<Resource> current;
    bool stopped = false;
};
ResidentDesktopPerception::ResidentDesktopPerception(PerceptionSessionFactory factory)
    : impl_(std::make_unique<Impl>(std::move(factory))) {}
ResidentDesktopPerception::~ResidentDesktopPerception() { stop(); }
PerceptionConnection
ResidentDesktopPerception::connect(std::unique_ptr<desktop::DesktopCaptureSession> source,
                                   PerceptionSessionOptions lifetime, PerceptionSessionOptions task,
                                   bool interactive) {
    if (!source)
        return {};
    auto shared = std::shared_ptr<desktop::DesktopCaptureSession>(std::move(source));
    if (!adopt(std::make_unique<SharedSession>(shared), std::move(lifetime), interactive)) {
        auto foreground = std::make_shared<Resource>();
        foreground->session = std::move(shared);
        foreground->options = task;
        foreground->interactive = interactive;
        return {std::make_unique<SessionLease>(Access{foreground, std::move(task), interactive}),
                {}};
    }
    return attach(interactive, std::move(task));
}
bool ResidentDesktopPerception::adopt(std::unique_ptr<desktop::DesktopCaptureSession> session,
                                      PerceptionSessionOptions options, bool interactive) {
    std::shared_ptr<Resource> retired;
    {
        std::lock_guard lock(impl_->mutex);
        if (impl_->stopped || !session || !impl_->factory)
            return false;
        if (impl_->current && (!interactive || impl_->current->interactive)) {
            const auto existing = impl_->current->acquire();
            if (existing && existing->reusable())
                return true;
        }
        auto resource = std::make_shared<Resource>();
        resource->options = options;
        resource->interactive = interactive;
        if (!resource->valid())
            return false;
        // Executor worker registrations and event-frame identities are incarnation-local.
        options.source_id = "resident-" + mira::OperationId::generate().to_string();
        const auto parent = options.cancelled;
        options.cancelled = desktop::CancelToken{
            [parent, stop = resource->stopped] { return parent.cancelled() || stop.cancelled(); }};
        auto connection = impl_->factory(std::move(session), std::move(options));
        if (!connection.session || !connection.feed || !connection.session->reusable())
            return false;
        resource->session = std::move(connection.session);
        resource->feed = std::move(connection.feed);
        retired = std::exchange(impl_->current, std::move(resource));
    }
    if (retired)
        retired->stop();
    return true;
}
PerceptionConnection ResidentDesktopPerception::attach(bool require_input,
                                                       PerceptionSessionOptions options) {
    std::lock_guard lock(impl_->mutex);
    auto resource = impl_->current;
    if (impl_->stopped || !resource || !resource->valid() ||
        (require_input && !resource->interactive))
        return {};
    const auto session = resource->acquire();
    if (!session || !session->reusable())
        return {};
    Access access{resource, std::move(options), require_input};
    if (!access.valid())
        return {};
    return {std::make_unique<SessionLease>(access), std::make_shared<FeedLease>(std::move(access))};
}
void ResidentDesktopPerception::stop() {
    std::shared_ptr<Resource> retired;
    {
        std::lock_guard lock(impl_->mutex);
        impl_->stopped = true;
        retired = std::move(impl_->current);
    }
    if (retired)
        retired->stop();
}
void ResidentDesktopPerception::invalidate() {
    std::shared_ptr<Resource> retired;
    {
        std::lock_guard lock(impl_->mutex);
        retired = std::move(impl_->current);
    }
    if (retired)
        retired->stop();
}
} // namespace mirage::integration
