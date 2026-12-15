#pragma once
#include <mira/perception_consumer.hpp>
#include <mirage/integration/desktop_perception.hpp>

namespace mirage::integration::detail {
struct DesktopProjection {
    using View = PerceptionView;
    using Target = PerceptionFocusTarget;
    using State = PerceptionAttention;
    static std::uint64_t gap(const View &v) { return v.gap_generation; }
    static bool unavailable(const View &v) { return perception_source_unavailable(v); }
};
using TaskAttention = mira::perception::TaskAttention<DesktopProjection>;
} // namespace mirage::integration::detail
