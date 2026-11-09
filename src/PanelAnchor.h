#pragma once
#include "PanelSettings.h"
#include "DialoguePanel.h"
#include <RPS_UI_Framework/Framework.h>
#include <array>
#include <cmath>
#include <numbers>

namespace dg {
class PanelAnchor {
public:
    bool initialize(const std::array<float,3>& npc,const std::array<float,3>& player,const PanelSettings& settings) noexcept {
        const float dx=player[0]-npc[0],dy=player[1]-npc[1];
        const float distance=std::hypot(dx,dy);
        if (!std::isfinite(distance) || distance<1.f) return false;
        constexpr float unitsPerMeter=70.f;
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
        pose_.physicalWidth=settings.widthMeters*unitsPerMeter;
        pose_.physicalHeight=pose_.physicalWidth*panelLayoutHeight/panelLayoutWidth;
        ready_=true;return true;
    }
    bool ready() const noexcept {return ready_;}
    rpsui::api::framework::PanelPose at(const std::array<float,3>& npc) const noexcept {
        auto value=pose_;
        for(unsigned i=0;i<3;++i)value.center[i]=npc[i]+offset_[i];
        return value;
    }
private:
    bool ready_{};
    std::array<float,3> offset_{};
    rpsui::api::framework::PanelPose pose_;
};
}
