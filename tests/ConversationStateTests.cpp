#include "ConversationState.h"
#include "DialogueRange.h"
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
}

int main() try {
    using namespace dg;
    require(dialogueRange({0,0,0},{210,0,0},70,3)==RangeResult::Inside,"3-meter boundary left prematurely");
    require(dialogueRange({0,0,0},{210.1f,0,0},70,3)==RangeResult::Leave,"beyond 3 meters did not fully leave");
    require(dialogueRange({0,0,0},{350,0,0},70,6)==RangeResult::Inside,"custom larger radius was ignored");
    require(dialogueRange({0,0,0},{140.1f,0,0},70,2)==RangeResult::Leave,"custom smaller radius was ignored");
    require(dialogueRange({0,0,0},{700,0,0},70,10)==RangeResult::Inside,"configured 10-meter boundary changed");
    require(dialogueRange({1000,2000,0},{1126,2168,0},70,3)==RangeResult::Inside,"world-space translation changed radius");
    require(dialogueRange({0,0,0},{0,0,211},70,3)==RangeResult::Leave,"vertical separation ignored");
    require(dialogueRange({0,0,0},{301,0,0},100,3)==RangeResult::Leave,"world scale was ignored");
    require(dialogueRange({0,0,0},{1,0,0},0,3)==RangeResult::Invalid,"invalid scale silently ended conversation");
    require(dialogueRange({NAN,0,0},{1,0,0},70,3)==RangeResult::Invalid,"invalid pose silently ended conversation");
    require(dialogueRange({0,0,0},{1,0,0},70,NAN)==RangeResult::Invalid &&
        dialogueRange({0,0,0},{1,0,0},70,0)==RangeResult::Invalid,"invalid configured radius accepted");
    require(activationDistanceMeters(2)==2 && activationDistanceMeters(10)==3,"activation exceeded the configured leave radius");
    ConversationState state;
    Conversation a{.id=1, .actorId=101, .sceneId=201, .phase=3, .stage=Stage::Waiting};
    Conversation b{.id=2, .actorId=102, .sceneId=202, .phase=7, .stage=Stage::Suspended};
    state.focus(a.id);
    require(state.next(nullptr, &a) == Handoff{0,1}, "first focus did not acquire conversation");
    require(state.commit({0,1}), "first native handoff rejected");
    require(state.select(a, {1,1,3}), "valid response rejected");
    require(!state.select(a, {1,1,0}), "double-click replaced a pending response");
    state.focus(b.id);
    require(!state.take(a), "response escaped after focus moved");
    a.stage=Stage::Speaking;
    require(!state.next(&a,&b), "native ownership switched while an exchange was in flight");
    require(!state.select(a,{1,1,3}), "unfocused speaking panel dispatched input");
    a.stage=Stage::Waiting;
    require(state.next(&a,&b) == Handoff{1,2}, "quiescent conversation did not offer handoff");
    require(!state.commit({0,2}) && state.active()==1, "stale native completion overwrote ownership");
    require(state.commit({1,2}), "native handoff completion rejected");
    a.stage=Stage::Suspended; b.stage=Stage::Waiting;
    require(a.phase==3 && b.phase==7, "focus switch changed native progression");
    require(!state.select(a,{1,1,3}), "suspended conversation dispatched a response");
    require(!state.select(b,{2,0,3}), "stale option revision accepted");
    require(state.select(b,{2,1,3}), "second conversation could not select");
    ++b.revision;
    require(!state.take(b), "choice remained valid after options changed");
    state.focus(0);
    require(state.next(&b,nullptr)==Handoff{2,0}, "pointing away did not suspend");
    require(state.commit({2,0}), "suspension failed");
    state.focus(a.id);
    require(state.next(nullptr,&a)==Handoff{0,1}, "parked conversation was not resumable");
    require(state.commit({0,1}), "resume failed");
    a.stage=Stage::Waiting;
    require(a.phase==3 && state.select(a,{1,1,0}), "resumption lost progression or choices");
    require(state.take(a).has_value() && !state.take(a), "response dispatched twice");
    state.forget(a.id);
    require(!state.active() && !state.focused(), "actor invalidation retained ownership");
    a.valid=false;
    state.focus(a.id);
    require(!state.next(nullptr,&a), "invalid actor resumed");
    state.reset();
    require(!state.active() && !state.focused(), "load reset retained ownership");
    std::cout << "Conversation ownership, resumption, and stale-input tests passed\n";
    return EXIT_SUCCESS;
} catch(const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
}
