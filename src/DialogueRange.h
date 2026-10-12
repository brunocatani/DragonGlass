#pragma once
#include <array>
#include <algorithm>
#include <cmath>

namespace dg {
inline constexpr float defaultLeaveDistanceMeters = 3.f;
inline constexpr float maximumActivationDistanceMeters = 3.f;
inline float activationDistanceMeters(float leaveDistance) noexcept {
    return std::min(maximumActivationDistanceMeters,leaveDistance);
}
enum class RangeResult { Inside, Leave, Invalid };

// Actor positions use game-world units (70 per metre), independent of the
// user's headset world scale. Both positions must use that same coordinate space.
inline RangeResult dialogueRange(const std::array<float,3>& player,
    const std::array<float,3>& npc, double unitsPerMeter,double leaveDistance) noexcept
{
    if (!std::isfinite(unitsPerMeter) || unitsPerMeter<=0 || !std::isfinite(leaveDistance) || leaveDistance<=0)
        return RangeResult::Invalid;
    double distanceSquared=0;
    for (unsigned axis=0;axis<3;++axis) {
        if (!std::isfinite(player[axis]) || !std::isfinite(npc[axis])) return RangeResult::Invalid;
        const double delta=(static_cast<double>(player[axis])-npc[axis])/unitsPerMeter;
        distanceSquared+=delta*delta;
    }
    return distanceSquared>leaveDistance*leaveDistance ? RangeResult::Leave : RangeResult::Inside;
}
}
