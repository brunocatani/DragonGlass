#include "PreviewModel.h"
#include "DialogueRange.h"
#include <algorithm>
#include <cmath>

namespace dg::preview {
namespace {
constexpr const char* names[]{"Iris", "Rowan"};
constexpr const char* replies[]{
    "The patrol went east, toward the water tower. We found their supplies beside the tracks, but there was no sign of the crew. If you go looking for them, take the raised path. The tunnel is flooded.",
    "I can set aside water, bandages and a spare radio. The last caravan crossed the rail yard yesterday. Their driver said the northern bridge was still passable."};
std::vector<Choice> choices(int actor,int phase) {
    const std::array<const char*,4> first=actor==0?std::array{
        "What happened near the water tower?",
        "I can help. Where was your patrol last seen?",
        "You know more than you are telling me. I need the whole story.",
        "Is the northern bridge still safe for a caravan?"}:
        std::array{
        "What supplies do you have for the trip?",
        "Who brought in the damaged radio?",
        "We are helping the settlement. Can you give us a better price?",
        "Have any caravans come through from the north?"};
    const std::array<const char*,4> later=actor==0?std::array{
        "I will check the tracks east of the tower.","Was anyone injured?","Where did you find their supplies?",
        "I will speak to Rowan before I leave. Keep the supplies here until I get back."}:
        std::array{
        "Set aside some water and medical supplies.","Tell me about the caravan's route.","I spoke to Iris about the missing patrol.",
        "Hold those supplies for me while I check with the others."};
    std::vector<Choice> result;
    for (unsigned i=0;i<4;++i) result.push_back({.infoId=1000+unsigned(actor)*100+i,.nativeOption=i,
        .text=phase==0?first[i]:later[i],.said=phase>1 && i==0,.challenge=phase==0 && i==2?2u:0u});
    return result;
}
}
Model::Model(){reset();}
void Model::reset(){
    controls_.reset();selections_=0;
    for(int i=0;i<2;++i){sessions_[i].distance=2;sessions_[i].dismissed=false;open(i);close(i);}
    look(0);
}
void Model::open(int i){
    auto view=std::make_shared<DialogueSnapshot>();view->name=names[i];
    view->conversation={.id=nextId_++,.actorId=unsigned(i+1),.sceneId=unsigned(i+101),
        .actionId=1,.phase=0,.stage=Stage::Suspended};
    view->choices=choices(i,0);sessions_[i].snapshot=std::move(view);sessions_[i].open=true;sessions_[i].leaving=false;
}
int Model::index(SessionId id) const {for(int i=0;i<2;++i)if(sessions_[i].snapshot->conversation.id==id)return i;return -1;}
int Model::focused() const{return index(controls_.focused());}
int Model::speaking() const{const int i=index(controls_.active());return i>=0 && sessions_[i].snapshot->conversation.stage==Stage::Speaking?i:-1;}
void Model::stage(int i,Stage value){
    if(sessions_[i].snapshot->conversation.stage==value)return;
    auto copy=std::make_shared<DialogueSnapshot>(*sessions_[i].snapshot);
    copy->conversation.stage=value;++copy->conversation.revision;sessions_[i].snapshot=std::move(copy);
}
void Model::close(int i){stage(i,Stage::Ended);sessions_[i].open=false;sessions_[i].leaving=false;controls_.forget(sessions_[i].snapshot->conversation.id);}
void Model::update(){
    if(speaking()<0)for(int i=0;i<2;++i)if(sessions_[i].leaving)close(i);
    // Mirrors the coordinator: a looked-at NPC in range starts a conversation;
    // it replaces the other one only when that is not pointed at or speaking.
    const int other=1-looked_;
    if(looked_>=0 && !sessions_[looked_].open && !sessions_[looked_].dismissed &&
        sessions_[looked_].distance<=activationDistanceMeters(defaultLeaveDistanceMeters)){
        const auto& previous=sessions_[other];
        if(previous.open && !previous.leaving && focused()!=other && speaking()!=other)close(other);
        if(!sessions_[other].open)open(looked_);
    }
    const int old=index(controls_.active()),desired=index(controls_.focused());
    const auto transfer=controls_.next(old>=0?&sessions_[old].snapshot->conversation:nullptr,
        desired>=0?&sessions_[desired].snapshot->conversation:nullptr);
    if(!transfer)return;
    if(old>=0)stage(old,Stage::Suspended);
    if(desired>=0)stage(desired,Stage::Waiting);
    (void)controls_.commit(*transfer);
}
void Model::look(int i){looked_=i>=0 && i<2?i:-1;update();}
void Model::focus(int i){
    controls_.focus(i>=0 && i<2 && sessions_[i].open && !sessions_[i].leaving?sessions_[i].snapshot->conversation.id:0);
    update();
}
bool Model::select(int i,Selection selection){
    if(i<0 || i>=2)return false;
    auto& s=sessions_[i];
    if(!s.open || s.leaving || selection.option>=s.snapshot->choices.size() ||
        !controls_.select(s.snapshot->conversation,selection) || !controls_.take(s.snapshot->conversation))return false;
    auto copy=std::make_shared<DialogueSnapshot>(*s.snapshot);
    copy->conversation.stage=Stage::Speaking;++copy->conversation.revision;
    copy->speechKey=(static_cast<std::uint64_t>(copy->choices[selection.option].infoId)<<32)|1;
    copy->spokenText=replies[i];s.snapshot=std::move(copy);++selections_;return true;
}
bool Model::skip(int i,SkipRequest request) {
    if (i<0 || i>=2 || focused()!=i || speaking()!=i) return false;
    const auto& value=*sessions_[i].snapshot;
    if (request.session!=value.conversation.id || request.revision!=value.conversation.revision ||
        !request.speechKey || request.speechKey!=value.speechKey) return false;
    finishReply();return true;
}
void Model::finishReply(){
    const int i=speaking();if(i<0)return;
    auto copy=std::make_shared<DialogueSnapshot>(*sessions_[i].snapshot);
    ++copy->conversation.phase;++copy->conversation.revision;copy->conversation.stage=Stage::Waiting;
    copy->spokenText.clear();copy->speechKey=0;copy->choices=choices(i,copy->conversation.phase);
    sessions_[i].snapshot=std::move(copy);update();
}
void Model::dismiss(int i){
    if(i<0 || i>=2 || !sessions_[i].open || sessions_[i].leaving)return;
    close(i);sessions_[i].dismissed=true;update();
}
void Model::distance(int i,float meters){
    if(i<0 || i>=2 || !std::isfinite(meters))return;
    auto& s=sessions_[i];s.distance=std::clamp(meters,0.f,14.f);
    const bool outside=dialogueRange({0,0,0},{0,s.distance*70,0},70,defaultLeaveDistanceMeters)==RangeResult::Leave;
    if(outside)s.dismissed=false;
    if(s.open && outside){
        if(speaking()>=0 && speaking()!=i)s.leaving=true;else close(i);
        if(focused()==i)controls_.focus(0);
    }
    update();
}
}
