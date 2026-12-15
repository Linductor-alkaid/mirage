#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mirador/change_detection.hpp>

namespace mirage::integration::detail {
// DEC-152: product retention policy over Mirador reports, not a change detector.
// Solely owned by the existing capture worker; retains no pixels or descriptors.
class TemporalFrameSampler {
    using Clock = std::chrono::steady_clock;
    std::uint64_t epoch_ = 0, sequence_ = 0;
    Clock::time_point sampled_at_{}, selected_at_{};
    bool selected_ = false;
    double accumulated_ = 0;

  public:
    static constexpr std::chrono::seconds minimum_interval{2}, maximum_interval{10};
    void reset() { *this = TemporalFrameSampler{}; }
    const char *sample(std::uint64_t epoch, std::uint64_t sequence, Clock::time_point at,
                       const mirador::ChangeReport &change) {
        if (!epoch || !sequence || !std::isfinite(change.changed_area_ratio) ||
            change.changed_area_ratio < 0 || change.changed_area_ratio > 1)
            return nullptr;
        if (epoch == epoch_ && (sequence <= sequence_ || at <= sampled_at_))
            return nullptr;
        if (epoch != epoch_)
            reset();
        if (sequence_ && at - sampled_at_ > minimum_interval)
            accumulated_ = 0; // Never integrate motion across an unobserved gap.
        else if (sequence_ && change.reason != mirador::ChangeReason::kFirstFrame)
            accumulated_ = std::min(1.0, accumulated_ + change.changed_area_ratio);
        epoch_ = epoch;
        sequence_ = sequence;
        sampled_at_ = at;
        if (!selected_)
            return "bootstrap";
        if (at - selected_at_ < minimum_interval)
            return nullptr;
        if (change.reason != mirador::ChangeReason::kFirstFrame && change.changed_area_ratio >= 0.5)
            return "large_change";
        if (accumulated_ >= 1.0)
            return "motion_integral";
        return at - selected_at_ >= maximum_interval ? "maximum_gap" : nullptr;
    }
    // Call only after this exact candidate's event and preview were retained.
    void retained() {
        selected_ = true;
        selected_at_ = sampled_at_;
        accumulated_ = 0;
    }
};
} // namespace mirage::integration::detail
