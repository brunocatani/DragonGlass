#pragma once
#include "DialogueModel.h"
#include "Gaze.h"
#include <array>
#include <cmath>
#include <vector>

namespace dg {
/*
 * Gaze control: while the player's head aims at the dialogue panel (and the pointer is
 * not on it), the right controller drives it like the game's quick loot list. Stick up
 * and down move one highlighted choice, trigger chooses it or skips the NPC's line,
 * grip ends the conversation. Turning on the stick's horizontal axis stays the game's.
 * Engine-free so the game and the desktop preview share it.
 */

// Head ray against the panel's rectangle, widened by `margin` game units on every side.
// The panel is the rectangle centred at `center` spanning `right` and `up` (unit vectors)
// with its face along `front`.
inline bool lookingAtPanel(const HeadPose& head,const std::array<float,3>& center,const std::array<float,3>& right,
    const std::array<float,3>& up,const std::array<float,3>& front,float halfWidth,float halfHeight,float margin) noexcept {
    const auto dot=[](const std::array<float,3>& a,const std::array<float,3>& b) {
        return static_cast<double>(a[0])*b[0]+static_cast<double>(a[1])*b[1]+static_cast<double>(a[2])*b[2];
    };
    const double facing=dot(head.forward,front);
    if (!std::isfinite(facing) || std::abs(facing)<1e-4) return false;
    const std::array<float,3> toCenter{center[0]-head.position[0],center[1]-head.position[1],center[2]-head.position[2]};
    const double distance=dot(toCenter,front)/facing;
    if (!std::isfinite(distance) || distance<=0) return false;
    std::array<float,3> offset{};
    for (unsigned i=0;i<3;++i) offset[i]=static_cast<float>(head.position[i]+head.forward[i]*distance-center[i]);
    return std::abs(dot(offset,right))<=halfWidth+margin && std::abs(dot(offset,up))<=halfHeight+margin;
}

// Margin around the panel that still counts as looking at it.
inline constexpr float gazePanelMarginMeters=.08f;

struct GazeInput {
    float stickY{}; // up is positive
    bool trigger{},grip{};
};
struct GazeCommand {
    int step{}; // -1 up the list, +1 down
    bool confirm{},dismiss{};
};

// Turns one hand's stick and buttons into list steps and presses. A press or stick
// deflection already held when control begins does nothing until released, so looking
// at the panel with the trigger down never chooses anything.
class GazeNavigator {
public:
    static constexpr float pressThreshold=.6f,releaseThreshold=.35f;
    static constexpr double repeatDelaySeconds=.45,repeatIntervalSeconds=.16;

    GazeCommand update(const GazeInput& input,double seconds) noexcept {
        GazeCommand out;
        if (!started_) {
            started_=true;trigger_=input.trigger;grip_=input.grip;
            stickBlocked_=std::abs(input.stickY)>=releaseThreshold;direction_=0;
        }
        out.confirm=input.trigger && !trigger_;
        out.dismiss=input.grip && !grip_;
        trigger_=input.trigger;grip_=input.grip;
        const float y=std::isfinite(input.stickY)?input.stickY:0.f;
        int direction=y>=pressThreshold?-1:y<=-pressThreshold?1:0;
        if (!direction && std::abs(y)>=releaseThreshold) direction=direction_; // between thresholds: keep
        if (!direction) {direction_=0;stickBlocked_=false;return out;}
        if (stickBlocked_) return out;
        if (direction!=direction_) {
            out.step=direction;direction_=direction;nextRepeat_=seconds+repeatDelaySeconds;
        } else if (seconds>=nextRepeat_) {
            out.step=direction;nextRepeat_=seconds+repeatIntervalSeconds;
        }
        return out;
    }
    void reset() noexcept {*this={};}
private:
    bool started_{},trigger_{},grip_{},stickBlocked_{};
    int direction_{};
    double nextRepeat_{};
};

// The first choice that can be chosen, or -1.
inline int firstEnabled(const std::vector<Choice>& choices) noexcept {
    for (std::size_t i=0;i<choices.size();++i) if (choices[i].enabled) return static_cast<int>(i);
    return -1;
}

// The next choosable choice from `from` in the step's direction; `from` when there is none.
inline int moveHighlight(const std::vector<Choice>& choices,int from,int step) noexcept {
    if (from<0 || from>=static_cast<int>(choices.size())) return firstEnabled(choices);
    for (int i=from+step;step && i>=0 && i<static_cast<int>(choices.size());i+=step)
        if (choices[static_cast<std::size_t>(i)].enabled) return i;
    return from;
}
}
