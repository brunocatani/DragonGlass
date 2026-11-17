#pragma once
#include "PanelSettings.h"
#include "DialoguePanel.h"
#include "Gaze.h"
#include <RPS_UI_Framework/Framework.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace dg {
// Where a conversation's panel stands. NPC mode (initialize): beside the NPC, placed once
// per conversation and translated with the NPC. Player mode (initializeFollow): at arm's
// reach in front of the player's eyes, catching up with turning and movement through
// follow(). Engine-free; game units.
class PanelAnchor {
public:
    bool initialize(const std::array<float,3>& npc,const std::array<float,3>& player,const PanelSettings& settings) noexcept {
        const float dx=player[0]-npc[0],dy=player[1]-npc[1];
        const float distance=std::hypot(dx,dy);
        if (!std::isfinite(distance) || distance<1.f) return false;
        const std::array forward{dx/distance,dy/distance,0.f};
        const std::array right{-forward[1],forward[0],0.f};
        for (unsigned i=0;i<3;++i) offset_[i]=unitsPerMeter*(right[i]*settings.sideOffsetMeters+forward[i]*settings.forwardOffsetMeters);
        offset_[2]=unitsPerMeter*settings.heightOffsetMeters;
        // Aim from the offset panel center, not from the NPC's feet. Capture
        // that initial yaw only; later player movement never rotates the panel.
        const float cx=dx-offset_[0],cy=dy-offset_[1],length=std::hypot(cx,cy);
        const float fx=length>=1.f?cx/length:forward[0],fy=length>=1.f?cy/length:forward[1];
        const float yaw=settings.yawOffsetDegrees*std::numbers::pi_v<float>/180.f;
        const float pitch=settings.pitchDegrees*std::numbers::pi_v<float>/180.f;
        const float x=fx*std::cos(yaw)-fy*std::sin(yaw),y=fy*std::cos(yaw)+fx*std::sin(yaw);
        pose_.right[0]=-y;pose_.right[1]=x;pose_.right[2]=0;
        pose_.front[0]=x*std::cos(pitch);pose_.front[1]=y*std::cos(pitch);pose_.front[2]=std::sin(pitch);
        pose_.up[0]=-x*std::sin(pitch);pose_.up[1]=-y*std::sin(pitch);pose_.up[2]=std::cos(pitch);
        size(settings.widthMeters);
        following_=false;ready_=true;return true;
    }
    // Player mode. The panel starts in the NPC's direction, where the player looked to
    // start the conversation; follow() then turns it toward wherever the head faces.
    bool initializeFollow(const HeadPose& head,const std::array<float,3>& npc,const std::array<float,3>& player,
        const PanelSettings& settings) noexcept {
        const float dx=npc[0]-head.position[0],dy=npc[1]-head.position[1];
        const float distance=std::hypot(dx,dy);
        if (!std::isfinite(distance) || distance<1.f) return false;
        for (unsigned i=0;i<3;++i) headOffset_[i]=head.position[i]-player[i];
        player_=player;yaw_=std::atan2(dy,dx);
        distance_=settings.followDistanceMeters*unitsPerMeter;
        side_=settings.followSideOffsetMeters*unitsPerMeter;
        height_=settings.followHeightOffsetMeters*unitsPerMeter;
        turnDeadzone_=settings.followTurnDeadzoneDegrees*std::numbers::pi_v<float>/180.f;
        catchUpSeconds_=settings.followCatchUpSeconds;
        size(settings.followWidthMeters);
        turning_=moving_=false;following_=true;ready_=true;return true;
    }
    // Player mode, once per frame. Stick locomotion moves the player and the head together,
    // so the panel translates with the player at once and never trails behind. The head's
    // offset from the player (leaning, room-scale steps) and its facing catch up only once
    // they leave their dead zones, easing in over CatchUpSeconds until settled, so the panel
    // never tracks the head one-to-one. Without a head pose only the translation applies.
    void follow(const HeadPose* head,const std::array<float,3>& player,double elapsedSeconds) noexcept {
        if (!following_) return;
        player_=player;
        if (!head) return;
        const float step=elapsedSeconds>0 ?
            static_cast<float>(1.-std::exp(-std::min(elapsedSeconds,.1)/catchUpSeconds_)) : 0.f;
        std::array<float,3> delta{};
        for (unsigned i=0;i<3;++i) delta[i]=head->position[i]-player[i]-headOffset_[i];
        const float drift=std::hypot(delta[0],delta[1],delta[2]);
        if (!std::isfinite(drift)) return;
        if (drift>moveDeadzoneMeters*unitsPerMeter) moving_=true;
        if (moving_) {
            for (unsigned i=0;i<3;++i) headOffset_[i]+=delta[i]*step;
            if (drift*(1.f-step)<settledMeters*unitsPerMeter) moving_=false;
        }
        // Looking straight up or down has no facing to follow.
        if (std::hypot(head->forward[0],head->forward[1])<.2f) return;
        constexpr float turnCircle=2.f*std::numbers::pi_v<float>;
        const float turn=std::remainder(std::atan2(head->forward[1],head->forward[0])-yaw_,turnCircle);
        if (std::abs(turn)>turnDeadzone_) turning_=true;
        if (turning_) {
            yaw_=std::remainder(yaw_+turn*step,turnCircle);
            if (std::abs(turn)*(1.f-step)<settledRadians) turning_=false;
        }
    }
    bool ready() const noexcept {return ready_;}
    bool follows() const noexcept {return following_;}
    rpsui::api::framework::PanelPose at(const std::array<float,3>& npc) const noexcept {
        auto value=pose_;
        if (!following_) {
            for(unsigned i=0;i<3;++i)value.center[i]=npc[i]+offset_[i];
            return value;
        }
        const float fx=std::cos(yaw_),fy=std::sin(yaw_);
        const std::array forward{fx,fy,0.f},right{fy,-fx,0.f};
        std::array<float,3> eyes{},front{};
        for (unsigned i=0;i<3;++i) {
            eyes[i]=player_[i]+headOffset_[i];
            value.center[i]=eyes[i]+forward[i]*distance_+right[i]*side_;
        }
        value.center[2]+=height_;
        // Face the eyes squarely; the distance keeps the facing off the vertical.
        for (unsigned i=0;i<3;++i) front[i]=eyes[i]-value.center[i];
        const float length=std::hypot(front[0],front[1],front[2]),level=std::hypot(front[0],front[1]);
        for (float& component:front) component/=length;
        value.front[0]=front[0];value.front[1]=front[1];value.front[2]=front[2];
        value.right[0]=-front[1]*length/level;value.right[1]=front[0]*length/level;value.right[2]=0;
        value.up[0]=-front[2]*value.right[1];value.up[1]=front[2]*value.right[0];
        value.up[2]=front[0]*value.right[1]-front[1]*value.right[0];
        return value;
    }
private:
    static constexpr float unitsPerMeter=70.f;
    // Head drift from the player that starts the panel catching up, and when it rests again.
    static constexpr float moveDeadzoneMeters=.15f,settledMeters=.01f;
    static constexpr float settledRadians=std::numbers::pi_v<float>/180.f;
    void size(float widthMeters) noexcept {
        pose_.physicalWidth=widthMeters*unitsPerMeter;
        pose_.physicalHeight=pose_.physicalWidth*panelLayoutHeight/panelLayoutWidth;
    }
    bool ready_{},following_{},turning_{},moving_{};
    std::array<float,3> offset_{};
    // Player mode: the player's position, the eyes' eased offset from it and the panel's facing.
    std::array<float,3> player_{},headOffset_{};
    float yaw_{},distance_{},side_{},height_{},turnDeadzone_{},catchUpSeconds_{1.f};
    rpsui::api::framework::PanelPose pose_;
};
}
