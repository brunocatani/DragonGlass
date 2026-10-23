#pragma once
#include <array>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <optional>

namespace dg {
// One conversation at a time, chosen by where the player looks. Engine-free so
// the coordinator and the desktop preview share the same selection rules.
inline constexpr float defaultGazeAngleDegrees=20.f;
// A visible panel keeps showing until the view moves this much further away,
// so head jitter at the cone edge cannot make it flicker.
inline constexpr float gazeReleaseMarginDegrees=10.f;
// The same NPC must stay the gaze target this long before a conversation
// starts or replaces another; a passing glance never does either.
inline constexpr double gazeDwellSeconds=.4;
inline constexpr double panelFadeSeconds=.3;

// Game-world units. Forward is a unit vector.
struct HeadPose {
    std::array<float,3> position{},forward{};
};

inline float angleToPoint(const HeadPose& head,const std::array<float,3>& point) noexcept {
    const double x=point[0]-head.position[0],y=point[1]-head.position[1],z=point[2]-head.position[2];
    const double length=std::sqrt(x*x+y*y+z*z);
    if (!std::isfinite(length)) return 180.f;
    if (length<1e-3) return 0.f;
    const double cosine=std::clamp((x*head.forward[0]+y*head.forward[1]+z*head.forward[2])/length,-1.,1.);
    return static_cast<float>(std::acos(cosine)*180./std::numbers::pi);
}

// Angle to the nearest point of the NPC's upright body, so looking at the face,
// chest or legs all count. Feet are the actor's world position; bottom and top
// are heights above the feet in game units.
inline float angleToBody(const HeadPose& head,const std::array<float,3>& feet,float bottom,float top) noexcept {
    // Closest point between the gaze ray and the vertical body segment.
    const double wx=head.position[0]-feet[0],wy=head.position[1]-feet[1],wz=head.position[2]-feet[2];
    const double b=head.forward[2],d=head.forward[0]*wx+head.forward[1]*wy+head.forward[2]*wz;
    const double denominator=1.-b*b;
    const double height=denominator>1e-6 ? (wz-b*d)/denominator : wz;
    const float clamped=static_cast<float>(std::clamp(height,static_cast<double>(bottom),static_cast<double>(top)));
    return angleToPoint(head,{feet[0],feet[1],feet[2]+clamped});
}

// The gazed body spans shin to head height of an upright NPC.
inline float angleToNpc(const HeadPose& head,const std::array<float,3>& feet,float unitsPerMeter) noexcept {
    return angleToBody(head,feet,.3f*unitsPerMeter,1.9f*unitsPerMeter);
}

// Angle to the nearest edge of a panel centred at `center`; zero when the view
// passes within the panel's half-width.
inline float angleToPanel(const HeadPose& head,const std::array<float,3>& center,float halfWidth) noexcept {
    const double x=center[0]-head.position[0],y=center[1]-head.position[1],z=center[2]-head.position[2];
    const double distance=std::sqrt(x*x+y*y+z*z);
    if (!std::isfinite(distance)) return 180.f;
    const float radius=distance>1e-3 ? static_cast<float>(std::atan(halfWidth/distance)*180./std::numbers::pi) : 90.f;
    return std::max(0.f,angleToPoint(head,center)-radius);
}

// Accumulates the closest gazed-at NPC across a bounded round-robin scan of the
// loaded actors. A result is published only when a full pass completes.
class GazeSweep {
public:
    std::size_t cursor{};
    void consider(std::uint32_t actor,float distance,float angle,float cone) noexcept {
        if (!actor || !std::isfinite(distance) || !(angle<=cone)) return;
        if (!best_ || distance<bestDistance_) {best_=actor;bestDistance_=distance;}
    }
    void finishPass() noexcept {winner_=best_;best_=0;bestDistance_={};cursor=0;}
    void reset() noexcept {*this={};}
    [[nodiscard]] std::uint32_t winner() const noexcept {return winner_;}
private:
    std::uint32_t best_{},winner_{};
    float bestDistance_{};
};

// Reports a target only after it has stayed the same for the dwell time.
class GazeDwell {
public:
    [[nodiscard]] std::uint32_t update(std::uint32_t target,double seconds) noexcept {
        if (target!=target_) {target_=target;since_=seconds;}
        return target_ && seconds-since_>=gazeDwellSeconds ? target_ : 0;
    }
    void reset() noexcept {*this={};}
private:
    std::uint32_t target_{};
    double since_{};
};

// Fade value advanced by elapsed seconds; returns the new opacity in [0, 1].
inline float fadeToward(float opacity,bool visible,double elapsedSeconds) noexcept {
    const float step=static_cast<float>(std::clamp(elapsedSeconds,0.,.1)/panelFadeSeconds);
    return std::clamp(opacity+(visible?step:-step),0.f,1.f);
}
}
