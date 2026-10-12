#include "PCH.h"
#include "Runtime.cpp"
#include "DialogueEntry.h"
#include "FrameworkRuntime.h"
#include <iostream>
#include <map>

// Exercise the actual coordinator and RPS registration/presentation contracts.
// No hooks, native addresses, game settings, GPU calls, or production data.
namespace rpsui::input {
bool start() noexcept {return true;}
bool installed() noexcept {return true;}
bool rawButton(unsigned,unsigned) noexcept {return false;}
bool captureHost(unsigned,bool,bool,bool) noexcept {return true;}
void beginHostFrame() noexcept {}
void endHostFrame() noexcept {}
}
namespace rpsui::render::SceneDepthCapture {
void SetCaptureRequested(bool) noexcept {}
}
namespace REL {
bool testRunning{};
Module::Module() {}
IDDB::IDDB() {}
std::size_t IDDB::id2offset(std::uint64_t) const {
    if(testRunning) throw std::runtime_error("test touched native relocation");
    return 0;
}
}
namespace fixture {
struct NativeScene {
    dg::native::Observation observation;
    bool valid{true},parked{};
};
std::map<std::uint32_t,NativeScene> scenes;
std::uint32_t current{},stopRequest{},pendingScene{},presentedScene{},candidate{};
std::vector<std::uint32_t> exits,suspends,resumes;
struct Panel {void* context{};bool open{};rpsui::sdk::PanelPoseV1 pose;};
std::map<std::uint64_t,Panel> panels;
std::uint64_t focus{};
bool retireBusy{},providerReady{true},resumeFailure{},leaveFailure{},presentationFailure{},serviceBeforePose{};
bool deferEntry{},busyEntry{};
unsigned beginCount{};
std::optional<dg::Selection> clicked;
void require(bool condition,const char* message) {if(!condition) throw std::runtime_error(message);}
}
namespace dg {
struct DialoguePanel::Graphics {};
DialoguePanel::DialoguePanel():graphics_(std::make_unique<Graphics>()){}
DialoguePanel::~DialoguePanel()=default;
void DialoguePanel::publish(std::shared_ptr<const DialogueSnapshot> value) noexcept {snapshot_.store(std::move(value));}
std::optional<Selection> DialoguePanel::takeSelection() noexcept {return std::exchange(selection_,{});}
void RPSUI_CALL DialoguePanel::render(const rpsui::sdk::PanelRenderFrameV1*,void* context) noexcept {
    static_cast<DialoguePanel*>(context)->selection_=std::exchange(fixture::clicked,{});
}
}
namespace dg::native {
bool initialize() noexcept {return true;}
bool installHooks() noexcept {return true;}
void setPresentationReady(bool) noexcept {}
void releasePresentation(std::uint32_t scene) noexcept {if(fixture::presentedScene==scene)fixture::presentedScene=0;}
EntryDiagnostic entryDiagnostic() {return {.playerScene=fixture::current,.presentedScene=fixture::presentedScene};}
bool entryPending() noexcept {return fixture::pendingScene!=0;}
bool completeEntry(bool providerReady) {
    if(!providerReady){fixture::pendingScene=0;return false;}
    if(fixture::current)return true;
    if(!fixture::pendingScene || fixture::deferEntry)return false;
    fixture::current=std::exchange(fixture::pendingScene,0);return true;
}
std::uint32_t currentSceneId() noexcept {return fixture::current;}
std::optional<Observation> observe(const Identity& id) {
    auto found=fixture::scenes.find(id.sceneId);
    if (found==fixture::scenes.end() || !found->second.valid) return {};
    auto value=found->second.observation;
    if (found->second.parked) value.stage=Stage::Suspended;
    return value;
}
std::optional<Observation> observeCurrent() {return observe({.sceneId=fixture::current});}
ReadResult inspect(const Identity& id) {
    const auto observed=observe(id);
    if (!observed) return {ReadStage::Scene,{}};
    DialogueSnapshot value;
    value.conversation={.actorId=id.actorId,.sceneId=id.sceneId,.actionId=id.actionId,.phase=id.phase,.stage=observed->stage};
    value.name=id.sceneId==201?"Ada":"Mara";
    value.npcPosition=observed->npcPosition;value.playerPosition=observed->playerPosition;
    value.choices.push_back({.infoId=id.sceneId+100,.nativeOption=3,.text="Tell me what happened."});
    return {ReadStage::Ready,std::move(value)};
}
ReadResult current() {const auto value=observeCurrent();return value?inspect(value->identity):ReadResult{};}
bool select(const Identity& id,std::uint32_t,std::uint32_t) {
    if (fixture::current!=id.sceneId) return false;
    fixture::scenes.at(id.sceneId).observation.stage=Stage::Speaking;return true;
}
bool serviceCurrent(const Identity& id,bool) {
    if(!std::any_of(fixture::panels.begin(),fixture::panels.end(),[](const auto& p){return p.second.open;}))fixture::serviceBeforePose=true;
    if(fixture::current!=id.sceneId)return false;
    fixture::presentedScene=id.sceneId;return true;
}
void setOwnedPause(std::uint32_t scene,bool paused) noexcept {
    if (const auto it=fixture::scenes.find(scene);it!=fixture::scenes.end()) it->second.parked=paused;
}
void resetOwnedPauses() noexcept {for(auto& [id,value]:fixture::scenes) value.parked=false;fixture::presentedScene=0;fixture::pendingScene=0;}
bool suspend(const Identity& id) {
    auto& scene=fixture::scenes.at(id.sceneId);
    if (fixture::current!=id.sceneId || scene.observation.stage!=Stage::Waiting) return false;
    fixture::suspends.push_back(id.sceneId);scene.parked=true;fixture::current=0;releasePresentation(id.sceneId);return true;
}
bool resume(const Identity& id) {
    auto& scene=fixture::scenes.at(id.sceneId);
    if (fixture::resumeFailure || fixture::current || !scene.valid) return false;
    fixture::resumes.push_back(id.sceneId);scene.parked=false;fixture::current=id.sceneId;fixture::presentedScene=id.sceneId;return true;
}
bool leave(const Identity& id) {
    if(fixture::leaveFailure || (fixture::current && fixture::current!=id.sceneId)) return false;
    if(!fixture::current && !fixture::scenes.at(id.sceneId).parked) return false;
    fixture::exits.push_back(id.sceneId);fixture::scenes.at(id.sceneId).valid=false;fixture::current=0;return true;
}
std::uint32_t takeStopRequest() noexcept {return std::exchange(fixture::stopRequest,0);}
bool completeStop(const Identity& id) {
    if(fixture::current && fixture::current!=id.sceneId)return false;
    fixture::current=id.sceneId;return leave(id);
}
std::optional<std::uint32_t> nearbyCandidate(std::size_t&) {return fixture::candidate?std::optional(fixture::candidate):std::nullopt;}
BeginResult begin(std::uint32_t actor) {
    ++fixture::beginCount;
    if(fixture::busyEntry)return BeginResult::Busy;
    for(const auto& [id,scene]:fixture::scenes)if(scene.observation.identity.actorId==actor){fixture::pendingScene=id;return BeginResult::Started;}
    return BeginResult::Ineligible;
}
std::optional<double> distanceMeters(std::uint32_t) {return 2.0;}
}
namespace {
using namespace rpsui::sdk;
bool RPSUI_CALL ready() noexcept {return fixture::providerReady;}
ResultV1 RPSUI_CALL registerPanel(std::uint64_t owner,const PanelRegistrationV1* registration,std::uint64_t* handle) noexcept {
    const auto result=rpsui::FrameworkRuntime::get().registerFocusedPanel(owner,*registration,*handle);
    if(result==ResultV1::Ok)fixture::panels[*handle].context=registration->userData;
    return result;
}
ResultV1 RPSUI_CALL present(std::uint64_t owner,std::uint64_t handle,const PanelPresentationV1* value) noexcept {
    if(fixture::presentationFailure)return ResultV1::InvalidArgument;
    const auto result=rpsui::FrameworkRuntime::get().submitPanelPresentation(owner,handle,*value);
    if(result!=ResultV1::Ok)return result;
    auto& p=fixture::panels.at(handle);p.open=value->open!=0;p.pose=value->pose;return ResultV1::Ok;
}
ResultV1 RPSUI_CALL get(std::uint64_t,std::uint64_t handle,PanelStateV1* result) noexcept {
    const auto& p=fixture::panels.at(handle);result->open=p.open;result->pointerValid=p.open && fixture::focus==handle;
    result->pose=p.pose;return ResultV1::Ok;
}
ResultV1 RPSUI_CALL retire(std::uint64_t owner,std::uint64_t handle) noexcept {
    if(fixture::retireBusy)return ResultV1::CallbackBusy;
    const auto result=rpsui::FrameworkRuntime::get().unregisterPanelSafely(owner,handle);
    if(result==ResultV1::Ok || result==ResultV1::PanelNotRegistered)fixture::panels.erase(handle);
    return result;
}
}
int main() try {
    REL::testRunning=true;
    using namespace dg;using fixture::require;
    auto& s=dg::state();
    ApiV1 api;api.isFrameworkReady=&ready;api.submitPanelPresentation=&present;api.getPanelState=&get;
    FocusedPanelApiV1 focusedApi;focusedApi.registerPanel=&registerPanel;
    CooperationApiV1 cooperation;cooperation.unregisterPanelSafely=&retire;
    ConsumerRegistrationV1 consumer;strcpy_s(consumer.consumerId,"DGDialogue-test");strcpy_s(consumer.displayName,"Dialogue contract test");
    ConsumerHandleV1 owner;
    require(rpsui::FrameworkRuntime::get().registerConsumer(consumer,owner)==ResultV1::Ok,"real framework consumer rejected");
    s.api=&api;s.focusedApi=&focusedApi;s.cooperation=&cooperation;s.owner=owner.ownerToken;s.loaded=true;
    PanelRegistrationV1 rejected;strcpy_s(rejected.panelId,"old-400px");strcpy_s(rejected.displayName,"Rejected old texture");
    rejected.pixelWidth=1120;rejected.pixelHeight=400;rejected.flags=static_cast<unsigned>(PanelFlagV1::FixedSize);
    rejected.renderCallback=&DialoguePanel::render;std::uint64_t rejectedHandle{};
    require(rpsui::FrameworkRuntime::get().registerFocusedPanel(s.owner,rejected,rejectedHandle)==ResultV1::InvalidArgument,
        "reported 400px rejection was not reproduced against the real RPS registry");
    fixture::scenes[201]={.observation={{101,201,301,3},Stage::Waiting,{0,140,0},{0,0,0}}};
    fixture::scenes[202]={.observation={{102,202,302,7},Stage::Waiting,{100,140,0},{0,0,0}},.parked=true};
    fixture::current=0;fixture::pendingScene=201;
    require(!dg::ownsNativeDialogueUpdate(true,fixture::current,fixture::presentedScene),
        "native startup suppressed before the player attached to the NPC scene");
    InputFrameV1 frame;frame.ready=true;
    const auto step=[&] {++frame.sequence;dg::tick(frame);};
    step();
    auto* a=dg::sceneEntry(201);
    require(!fixture::serviceBeforePose,"native ownership transferred before panel presentation succeeded");
    require(a && fixture::current==0 && fixture::scenes[201].parked,"initial unfocused dialogue was not suspended");
    auto* b=dg::adopt(fixture::scenes[202].observation);require(b,"second dialogue adoption failed");
    b->conversation.stage=Stage::Suspended;
    const auto aId=a->conversation.id,bId=b->conversation.id,aPanel=a->panel,bPanel=b->panel;
    fixture::focus=aPanel;step();
    require(s.controls.active()==aId && fixture::current==201,"pointer focus did not resume A");
    fixture::scenes[201].observation.stage=Stage::Speaking;fixture::focus=bPanel;step();
    require(s.controls.focused()==bId && s.controls.active()==aId,"native exchange interrupted before safe handoff");
    fixture::scenes[201].observation.stage=Stage::Waiting;step();
    require(fixture::current==202 && fixture::scenes[201].parked && s.controls.active()==bId,
        "safe boundary did not transfer native ownership to B");
    require(a->identity.phase==3 && b->identity.phase==7 && fixture::exits.empty(),"focus switch executed leave or lost phase");
    fixture::scenes[202].observation.stage=Stage::Speaking;
    fixture::scenes[201].observation.npcPosition={0,701,0};step();
    require(a->leaveRequested && !fixture::panels[aPanel].open && fixture::exits.empty(),
        "out-of-range parked panel remained visible or interrupted another exchange");
    fixture::scenes[202].observation.stage=Stage::Waiting;fixture::retireBusy=true;step();
    require(a->closing && fixture::exits==std::vector<std::uint32_t>{201},"10-meter full exit missing");
    step();require(dg::entry(aId) && fixture::panels.contains(aPanel),"busy callback context destroyed");
    fixture::retireBusy=false;step();require(!dg::entry(aId) && !fixture::panels.contains(aPanel),"safe retirement never completed");
    require(fixture::current==202 && s.controls.active()==bId,"full exit corrupted the other conversation");
    fixture::focus=0;step();require(fixture::current==0 && b->conversation.stage==Stage::Suspended,
        "cursor loss ended rather than suspended B");
    fixture::stopRequest=202;fixture::scenes[202].valid=false;step();
    require(b->closing && fixture::exits.back()==202,"external stop was dropped when native scene validation failed");
    step();require(s.entries.empty() && fixture::panels.empty(),"final retirement retained sessions");
    fixture::scenes[203]={.observation={{103,203,303,8},Stage::Waiting,{0,140,0},{0,0,0}}};
    fixture::current=203;step();
    auto* c=dg::sceneEntry(203);require(c,"third conversation missing");
    const auto cId=c->conversation.id,cPanel=c->panel;
    fixture::resumeFailure=true;fixture::focus=cPanel;step();
    require(!s.controls.active() && fixture::scenes[203].parked && !c->closing,
        "failed resume destroyed the retained session");
    fixture::resumeFailure=false;step();
    require(s.controls.active()==cId && fixture::current==203,"resume did not recover");
    fixture::providerReady=false;fixture::leaveFailure=true;step();
    require(!c->closing && c->leaveRequested && !fixture::panels[cPanel].open,
        "provider loss discarded a failed native exit");
    fixture::leaveFailure=false;step();step();
    require(!dg::entry(cId) && !fixture::current && fixture::panels.empty(),
        "provider loss retained input or native sessions");
    fixture::providerReady=true;
    fixture::scenes[204]={.observation={{104,204,304,8},Stage::Waiting,{0,140,0},{0,0,0}},.parked=true};
    s.restore.push_back({104,204,304,8,1});
    fixture::scenes[204].valid=false;step();
    require(!fixture::scenes[204].parked && s.restore.empty(),"invalid restored scene stranded a park");
    s.persistedCount=1;s.restore.push_back({104,204,304,8,1});
    dg::beginLoad();
    require(s.persistedCount==0 && s.restore.empty() && !s.loaded,"new load retained previous save records");
    fixture::scenes[204].valid=true;s.restore.push_back({104,204,304,8,1});
    frame.ready=false;step();
    require(fixture::scenes[204].parked,"reset unparked a restored scene before gameplay became ready");
    dg::finishLoad(true);frame.ready=true;step();
    auto* d=dg::sceneEntry(204);require(d && d->conversation.stage==Stage::Suspended,"saved suspended conversation did not restore");
    fixture::focus=d->panel;step();
    fixture::scenes[205]={.observation={{105,205,305,9},Stage::Speaking,{0,140,0},{0,0,0}}};
    fixture::current=205;step();
    require(s.controls.active()!=d->conversation.id && fixture::scenes[204].parked,
        "externally started scene left coordinator owning the previous dialogue");
    dg::beginLoad();fixture::current=0;fixture::pendingScene=0;step();dg::finishLoad(true);
    fixture::scenes[206]={.observation={{106,206,306,1},Stage::Waiting,{0,140,0},{0,0,0}}};
    fixture::pendingScene=206;fixture::presentationFailure=true;step();
    require(!fixture::presentedScene && !fixture::current && fixture::exits.back()==206,
        "failed presentation retained native ownership/controls without a panel");
    fixture::presentationFailure=false;step();
    fixture::scenes[207]={.observation={{107,207,307,1},Stage::Waiting,{0,140,0},{0,0,0}}};
    fixture::candidate=107;step();fixture::candidate=0;
    require(dg::sceneEntry(207) && fixture::current==207 && fixture::presentedScene==207,
        "accepted proximity request with no player scene did not attach and present in the same frame");
    require(dg::ownsNativeDialogueUpdate(true,fixture::current,fixture::presentedScene),
        "presented native scene did not acquire update ownership");
    require(!dg::ownsNativeDialogueUpdate(false,207,207) && !dg::ownsNativeDialogueUpdate(true,208,207),
        "provider loss or external scene transition retained stale native suppression");
    dg::beginLoad();fixture::current=0;step();dg::finishLoad(true);
    fixture::deferEntry=true;fixture::candidate=107;step();
    const auto attempts=fixture::beginCount;
    require(fixture::pendingScene==207 && fixture::panels.empty() && !fixture::presentedScene,
        "pending native greeting acquired controls before a scene/panel existed");
    fixture::candidate=108;
    for(unsigned i=0;i<20;++i)step();
    require(fixture::beginCount==attempts && fixture::pendingScene==207,
        "another proximity request replaced the pending greeting");
    fixture::providerReady=false;frame.ready=false;step();
    require(!fixture::pendingScene && !fixture::presentedScene,"provider loss stranded startup while input was unavailable");
    fixture::providerReady=true;frame.ready=true;fixture::deferEntry=false;step();
    require(!fixture::pendingScene && !fixture::current && fixture::panels.empty(),
        "NPC with no eligible greeting created an empty dialogue");
    fixture::candidate=0;
    fixture::scenes[209]={.observation={{109,209,309,1},Stage::Waiting,{0,140,0},{0,0,0}}};
    fixture::busyEntry=true;fixture::candidate=109;step();
    const auto busyAttempts=fixture::beginCount;
    fixture::busyEntry=false;step();
    require(fixture::beginCount==busyAttempts && !fixture::current,"busy NPC was retried every frame");
    frame.sequence+=90;step();fixture::candidate=0;
    require(dg::sceneEntry(209),"temporarily busy NPC was blacklisted until radius exit");
    require(ownsDialogueEntry(101,201,0,0) && ownsDialogueEntry(101,201,101,201) &&
        !ownsDialogueEntry(101,201,102,0) && !ownsDialogueEntry(101,201,101,202) && !ownsDialogueEntry(0,0,0,0),
        "startup lease captured an unrelated native context");
    require(!entryExpired(9999,false) && entryExpired(10000,false) && !entryExpired(60000,true),
        "startup watchdog abandoned live speech or retained an empty attempt indefinitely");
    std::cout<<"Native handoff coordination, 10m exits, deferred stops, and safe panel retirement passed\n";
    return 0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
