#include "GazeControl.h"
#include <cstdio>

namespace {
int failures=0;
void expect(bool value,const char* label) {
    if (!value) {std::printf("FAILED: %s\n",label);++failures;}
}

void panelHits() {
    // A 1 x 0.5 panel 2 units ahead, facing back toward the head.
    const std::array<float,3> center{0,2,0},right{1,0,0},up{0,0,1},front{0,-1,0};
    const auto at=[&](std::array<float,3> forward) {
        const float length=std::sqrt(forward[0]*forward[0]+forward[1]*forward[1]+forward[2]*forward[2]);
        for (auto& v:forward) v/=length;
        return dg::lookingAtPanel({{0,0,0},forward},center,right,up,front,.5f,.25f,.1f);
    };
    expect(at({0,1,0}),"straight at the centre");
    expect(at({.29f,1,0}),"inside the margin");
    expect(!at({.4f,1,0}),"beside the panel");
    expect(!at({0,1,.2f}),"above the panel");
    expect(!at({0,-1,0}),"facing away");
    expect(!at({1,0,0}),"parallel to the panel");
}

void navigation() {
    dg::GazeNavigator navigator;
    // A trigger held when control begins never confirms until released and pressed again.
    expect(!navigator.update({0,true,false},0).confirm,"held trigger carried in");
    expect(!navigator.update({0,false,false},.1).confirm,"release");
    expect(navigator.update({0,true,false},.2).confirm,"fresh press confirms");
    expect(!navigator.update({0,true,false},.3).confirm,"one confirm per press");
    expect(navigator.update({0,false,true},.4).dismiss,"grip dismisses");

    navigator.reset();
    expect(navigator.update({.9f,false,false},0).step==0,"stick held when control begins");
    expect(navigator.update({0,false,false},.1).step==0,"neutral");
    expect(navigator.update({.9f,false,false},.2).step==-1,"up steps up at once");
    expect(navigator.update({.9f,false,false},.5).step==0,"no repeat before the delay");
    expect(navigator.update({.5f,false,false},.66).step==-1,"repeats after the delay, between thresholds");
    expect(navigator.update({.9f,false,false},.7).step==0,"repeat interval");
    expect(navigator.update({.9f,false,false},.83).step==-1,"repeats at the interval");
    expect(navigator.update({-.9f,false,false},.9).step==1,"down reverses at once");
}

void highlight() {
    std::vector<dg::Choice> choices(4);
    choices[0].enabled=false;choices[2].enabled=false;
    expect(dg::firstEnabled(choices)==1,"first choosable");
    expect(dg::moveHighlight(choices,1,1)==3,"skips a disabled choice");
    expect(dg::moveHighlight(choices,3,1)==3,"stops at the end");
    expect(dg::moveHighlight(choices,1,-1)==1,"stops at the top");
    expect(dg::moveHighlight(choices,-1,1)==1,"no highlight starts at the first");
    for (auto& choice:choices) choice.enabled=false;
    expect(dg::firstEnabled(choices)==-1,"nothing choosable");
}
}

int main() {
    panelHits();
    navigation();
    highlight();
    if (failures) return 1;
    std::printf("Gaze control passed\n");
    return 0;
}
