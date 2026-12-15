#pragma once
#include <mira/perception_consumer.hpp>
#include <mirage/integration/desktop_perception.hpp>

namespace mirage::integration::detail {
struct DesktopProjection {
    using View = PerceptionView;
    using Target = PerceptionFocusTarget;
    using State = PerceptionAttention;
    static std::uint64_t gap(const View &v) { return v.dropped; }
    static bool unavailable(const View &v) {
        return v.state == "failed" || v.state == "stopped" || v.state == "degraded";
    }
};
using TaskAttention = mira::perception::TaskAttention<DesktopProjection>;
} // namespace mirage::integration::detail
