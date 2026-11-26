#include "PCH.h"
#include "Runtime.cpp"
#include "DialogueEntry.h"
#include "FrameworkRuntime.h"
#include "Haptics.h"
#include "UiSettings.h"
#include <iostream>
#include <map>

// Exercise the actual coordinator and RPS registration/presentation contracts.
// No hooks, native addresses, game settings, GPU calls, or production data.
namespace rpsui::input {
std::array<bool,2> captured{},stickCaptured{};
bool start() noexcept {return true;}
bool installed() noexcept {return true;}
bool rawButton(unsigned,unsigned) noexcept {return false;}
bool captureHost(unsigned hand,bool active,bool,bool stick) noexcept {captured[hand]=active;stickCaptured[hand]=active && stick;return true;}
void beginHostFrame() noexcept {}
void endHostFrame() noexcept {}
bool headPosition(float (&)[3]) noexcept {return false;}
}
namespace rpsui::render::SceneDepthCapture {
void SetCaptureRequested(bool) noexcept {}
}
// Controller pulses and RPS_UI.toml are services beside the registry; this test needs
// neither, so pulses are dropped and the settings are their defaults.
namespace rpsui::haptics {
void request(api::framework::PhysicalHand,float) noexcept {}
}
namespace rpsui::settings {
std::shared_ptr<const Snapshot> current() noexcept {
    static const auto value=std::make_shared<const Snapshot>();
    return value;
}
}
// The real registry checks each panel's Dear ImGui build; this test draws nothing.
namespace rpsui::render::panel_imgui {
api::framework::ImGuiBuild hostBuild() noexcept {api::framework::ImGuiBuild build;build.versionNum=1;return build;}
bool buildMatches(const api::framework::ImGuiBuild& build) noexcept {return build.versionNum==1;}
void retire(std::uint64_t) noexcept {}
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
struct Panel {void* context{};bool open{};rpsui::api::framework::PanelPose pose;};
std::map<std::uint64_t,Panel> panels;
std::uint64_t focus{};
bool retireBusy{},providerReady{true},resumeFailure{},leaveFailure{},presentationFailure{},serviceBeforePose{};
bool deferEntry{},busyEntry{},greetable{true};
// Eye height above the NPCs' feet, looking along +Y toward them.
std::optional<dg::HeadPose> head=dg::HeadPose{{0,0,112},{0,1,0}};
bool detachedCurrent{};
float lastEntryRadius{},lastDiscoveryRadius{};
unsigned beginCount{};
std::optional<dg::Selection> clicked;
std::optional<dg::SkipRequest> skipClicked;
std::vector<std::uint64_t> skips;
void require(bool condition,const char* message) {if(!condition) throw std::runtime_error(message);}
}
namespace dg {
struct DialoguePanel::Graphics {};
DialoguePanel::DialoguePanel():graphics_(std::make_unique<Graphics>()){}
DialoguePanel::~DialoguePanel()=default;
void DialoguePanel::publish(std::shared_ptr<const DialogueSnapshot> value) noexcept {snapshot_.store(std::move(value));}
std::optional<Selection> DialoguePanel::takeSelection() noexcept {return std::exchange(selection_,{});}
std::optional<SkipRequest> DialoguePanel::takeSkip() noexcept {return std::exchange(skip_,{});}
void DialoguePanel::describe(rpsui::api::framework::PanelRegistration& registration) noexcept {
    registration.layoutWidth=panelLayoutWidth;registration.layoutHeight=panelLayoutHeight;
    registration.imgui=rpsui::render::panel_imgui::hostBuild();
    registration.drawCallback=&DialoguePanel::draw;registration.userData=this;
}
void RPSUI_CALL DialoguePanel::setup(const rpsui::api::framework::PanelSetup*,void*) noexcept {}
void RPSUI_CALL DialoguePanel::draw(const rpsui::api::framework::PanelDrawFrame*,void* context) noexcept {
    static_cast<DialoguePanel*>(context)->selection_=std::exchange(fixture::clicked,{});
    static_cast<DialoguePanel*>(context)->skip_=std::exchange(fixture::skipClicked,{});
}
}
namespace dg::native {
bool initialize() noexcept {return true;}
bool installHooks() noexcept {return true;}
void setPresentationReady(bool) noexcept {}
void releasePresentation(std::uint32_t scene) noexcept {if(fixture::presentedScene==scene)fixture::presentedScene=0;}
EntryDiagnostic entryDiagnostic() {return {.playerScene=fixture::current,.presentedScene=fixture::presentedScene};}
bool entryPending() noexcept {return fixture::pendingScene!=0;}
void detachReassertedPause() {
    const auto scene=fixture::scenes.find(fixture::current);
    if (detachedParkedContext(fixture::current,scene!=fixture::scenes.end() && scene->second.parked,
        fixture::detachedCurrent?0u:1u,!fixture::detachedCurrent,fixture::presentedScene,fixture::pendingScene!=0)) {
        fixture::current=0;fixture::detachedCurrent=false;
    }
}
bool completeEntry(bool providerReady,float leaveDistanceMeters) {
    fixture::lastEntryRadius=leaveDistanceMeters;detachReassertedPause();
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
std::optional<Observation> observeCurrent() {return fixture::detachedCurrent?std::nullopt:observe({.sceneId=fixture::current});}
ReadResult inspect(const Identity& id) {
    const auto observed=observe(id);
    if (!observed) return {ReadStage::Scene,{}};
    DialogueSnapshot value;
    value.conversation={.actorId=id.actorId,.sceneId=id.sceneId,.actionId=id.actionId,.phase=id.phase,.stage=observed->stage};
    value.name=id.sceneId==201?"Ada":"Mara";
    value.speechKey=observed->speechKey;
    value.npcPosition=observed->npcPosition;value.playerPosition=observed->playerPosition;
    value.choices.push_back({.infoId=id.sceneId+100,.nativeOption=3,.text="Tell me what happened."});
    return {ReadStage::Ready,std::move(value)};
}
ReadResult current() {const auto value=observeCurrent();return value?inspect(value->identity):ReadResult{};}
bool select(const Identity& id,std::uint32_t,std::uint32_t) {
    if (fixture::current!=id.sceneId) return false;
    fixture::scenes.at(id.sceneId).observation.stage=Stage::Speaking;return true;
}
bool skip(const Identity& id,std::uint64_t key) {
    const auto value=observeCurrent();
    if(!value || value->identity!=id || value->stage!=Stage::Speaking || value->speechKey!=key)return false;
    fixture::skips.push_back(key);return true;
}
bool serviceCurrent(const Identity& id,bool) {
    if(!std::any_of(fixture::panels.begin(),fixture::panels.end(),[](const auto& p){return p.second.open;}))fixture::serviceBeforePose=true;
    if(fixture::current!=id.sceneId)return false;
    fixture::presentedScene=id.sceneId;return true;
}
void setOwnedPause(std::uint32_t scene,bool paused) noexcept {
    if (const auto it=fixture::scenes.find(scene);it!=fixture::scenes.end()) it->second.parked=paused;
}
void resetOwnedPauses() noexcept {for(auto& [id,value]:fixture::scenes) value.parked=false;fixture::presentedScene=0;fixture::pendingScene=0;fixture::detachedCurrent=false;}
bool suspend(const Identity& id) {
    auto& scene=fixture::scenes.at(id.sceneId);
    if (fixture::current!=id.sceneId || scene.observation.stage!=Stage::Waiting) return false;
    fixture::suspends.push_back(id.sceneId);scene.parked=true;fixture::current=0;releasePresentation(id.sceneId);return true;
}
bool resume(const Identity& id) {
    detachReassertedPause();
    auto& scene=fixture::scenes.at(id.sceneId);
    if (fixture::resumeFailure || fixture::current || !scene.valid) return false;
    fixture::resumes.push_back(id.sceneId);scene.parked=false;fixture::current=id.sceneId;fixture::presentedScene=id.sceneId;return true;
}
bool leave(const Identity& id) {
    detachReassertedPause();
    if(fixture::leaveFailure || (fixture::current && fixture::current!=id.sceneId)) return false;
    if(!fixture::current && !fixture::scenes.at(id.sceneId).parked) return false;
    fixture::exits.push_back(id.sceneId);fixture::scenes.at(id.sceneId).valid=false;fixture::current=0;return true;
}
std::uint32_t takeStopRequest() noexcept {return std::exchange(fixture::stopRequest,0);}
bool completeStop(const Identity& id) {
    if(fixture::current && fixture::current!=id.sceneId)return false;
    fixture::current=id.sceneId;return leave(id);
}
std::optional<HeadPose> headPose() {return fixture::head;}
std::uint32_t gazeCandidate(GazeSweep&,const HeadPose&,float,float leaveDistanceMeters) {
    fixture::lastDiscoveryRadius=leaveDistanceMeters;
    return fixture::candidate;
}
bool canGreet(std::uint32_t) {return fixture::greetable;}
BeginResult begin(std::uint32_t actor) {
    ++fixture::beginCount;
    if(fixture::busyEntry)return BeginResult::Busy;
    for(const auto& [id,scene]:fixture::scenes)if(scene.observation.identity.actorId==actor){fixture::pendingScene=id;return BeginResult::Started;}
    return BeginResult::Ineligible;
}
std::optional<double> distanceMeters(std::uint32_t) {return 2.0;}
}
namespace {
using namespace rpsui::api;
bool RPSUI_CALL ready() noexcept {return fixture::providerReady;}
Result RPSUI_CALL registerPanel(std::uint64_t owner,const framework::PanelRegistration* registration,std::uint64_t* handle) noexcept {
    const auto result=rpsui::FrameworkRuntime::get().registerFocusedPanel(owner,*registration,*handle);
    if(result==Result::Ok)fixture::panels[*handle].context=registration->userData;
    return result;
}
Result RPSUI_CALL present(std::uint64_t owner,std::uint64_t handle,const framework::PanelPresentation* value) noexcept {
    if(fixture::presentationFailure)return Result::InvalidArgument;
    const auto result=rpsui::FrameworkRuntime::get().submitPanelPresentation(owner,handle,*value);
    if(result!=Result::Ok)return result;
    auto& p=fixture::panels.at(handle);p.open=value->open!=0;p.pose=value->pose;return Result::Ok;
}
Result RPSUI_CALL get(std::uint64_t,std::uint64_t handle,framework::PanelState* result) noexcept {
    const auto& p=fixture::panels.at(handle);result->open=p.open;result->pointerValid=p.open && fixture::focus==handle;
    result->pose=p.pose;return Result::Ok;
}
Result RPSUI_CALL retire(std::uint64_t owner,std::uint64_t handle) noexcept {
    if(fixture::retireBusy)return Result::CallbackBusy;
    const auto result=rpsui::FrameworkRuntime::get().unregisterPanelSafely(owner,handle);
    if(result==Result::Ok || result==Result::PanelNotRegistered)fixture::panels.erase(handle);
    return result;
}
}
int main() try {
    REL::testRunning=true;
    using namespace dg;using fixture::require;
    auto& s=dg::state();
    framework::Api api;api.isFrameworkReady=&ready;api.submitPanelPresentation=&present;api.getPanelState=&get;
    focused_panel::Api focusedApi;focusedApi.registerPanel=&registerPanel;
    cooperation::Api cooperation;cooperation.unregisterPanelSafely=&retire;
    framework::ConsumerRegistration consumer;strcpy_s(consumer.consumerId,"DragonGlass-test");strcpy_s(consumer.displayName,"Dialogue contract test");
    framework::ConsumerHandle owner;
    require(rpsui::FrameworkRuntime::get().registerConsumer(consumer,owner)==Result::Ok,"real framework consumer rejected");
    s.api=&api;s.focusedApi=&focusedApi;s.cooperation=&cooperation;s.owner=owner.ownerToken;s.loaded=true;
    framework::PanelRegistration rejected;strcpy_s(rejected.displayName,"Scroll contract");
    rejected.flags=static_cast<unsigned>(framework::PanelFlag::FixedSize);
    rejected.drawCallback=&DialoguePanel::draw;rejected.imgui=rpsui::render::panel_imgui::hostBuild();
    fixture::scenes[201]={.observation={{101,201,301,3},Stage::Waiting,{0,140,0},{0,0,0}}};
    fixture::scenes[202]={.observation={{102,202,302,7},Stage::Waiting,{20,140,0},{0,0,0}},.parked=true};
    fixture::current=0;fixture::pendingScene=201;
    require(!dg::ownsNativeDialogueUpdate(true,fixture::current,fixture::presentedScene),
        "native startup suppressed before the player attached to the NPC scene");
    input::Frame frame;frame.ready=true;
    // 0.125 s per callback: fades finish in three steps, gaze dwell in four.
    const auto step=[&] {++frame.sequence;frame.seconds+=.125;dg::tick(frame);};
    const auto steps=[&](unsigned count) {for(unsigned i=0;i<count;++i)step();};
    const auto live=[&] {
        return std::count_if(s.entries.begin(),s.entries.end(),[](const auto& value){return !value->closing && !value->leaveRequested;});
    };
    step();
    auto* a=dg::sceneEntry(201);
    require(!fixture::serviceBeforePose,"native ownership transferred before panel presentation succeeded");
    require(a && fixture::current==0 && fixture::scenes[201].parked,"initial unfocused dialogue was not suspended");
    const auto anchored=fixture::panels[a->panel].pose;
    require(anchored.front[0]<-.4f && anchored.front[2]>.15f,"initial panel did not angle from its center toward the player");
    fixture::scenes[201].observation.playerPosition={140,0,0};
    fixture::scenes[201].observation.npcPosition[0]=20;step();
    const auto moved=fixture::panels[a->panel].pose;
    require(moved.front[0]==anchored.front[0] && moved.front[1]==anchored.front[1] && moved.front[2]==anchored.front[2] &&
        moved.center[0]==anchored.center[0]+20,"panel tracked the player's view or failed to follow NPC translation");
    fixture::scenes[201].observation.playerPosition={0,0,0};fixture::scenes[201].observation.npcPosition[0]=0;step();
    const auto aId=a->conversation.id,aPanel=a->panel;
    // Reproduce the reported run: the player points to the parked scene again,
    // but native manager speaker/active ownership remain empty after suspension.
    fixture::current=201;fixture::detachedCurrent=true;fixture::focus=aPanel;step();
    require(s.controls.active()==aId && fixture::current==201,"pointer focus did not resume A");
    require(!fixture::detachedCurrent && a->identity.phase==3 && fixture::exits.empty(),
        "reasserted parked scene blocked resume or executed leave instead of resuming");
    fixture::scenes[201].observation.stage=Stage::Speaking;fixture::focus=0;step();
    require(s.controls.active()==aId && fixture::current==201,"cursor loss interrupted a spoken NPC line");
    fixture::scenes[201].observation.stage=Stage::Waiting;step();
    require(!s.controls.active() && !fixture::current && fixture::scenes[201].parked && a->identity.phase==3 && fixture::exits.empty(),
        "safe boundary did not suspend A without leaving or losing its phase");
    // Looking away hides and keeps the conversation; looking back shows it again.
    fixture::head->forward={0,-1,0};steps(4);
    require(!fixture::panels[aPanel].open && a->opacity==0 && !a->leaveRequested && !a->closing && fixture::exits.empty(),
        "looking away ended the conversation or kept its panel showing");
    fixture::head->forward={0,1,0};steps(4);
    require(fixture::panels[aPanel].open && a->opacity==1,"looking back did not show the retained conversation");
    // A second scene (a save restore or one the game starts itself) must not
    // leave two conversations: the older one takes the ordinary full exit.
    auto* b=dg::adopt(fixture::scenes[202].observation);require(b,"second dialogue adoption failed");
    b->conversation.stage=Stage::Suspended;
    const auto bId=b->conversation.id,bPanel=b->panel;
    fixture::retireBusy=true;step();
    require(live()==1 && a->closing && !b->leaveRequested && fixture::exits==std::vector<std::uint32_t>{201},
        "two conversations remained or the newer one was retired");
    require(fixture::panels.contains(aPanel) && fixture::panels[aPanel].open,"retired conversation vanished instead of fading");
    steps(4);require(dg::entry(aId) && fixture::panels.contains(aPanel) && !fixture::panels[aPanel].open,
        "busy callback context destroyed or faded panel kept showing");
    fixture::retireBusy=false;step();require(!dg::entry(aId) && !fixture::panels.contains(aPanel),"safe retirement never completed");
    fixture::focus=bPanel;step();
    require(fixture::current==202 && s.controls.active()==bId && b->identity.phase==7,"retained conversation did not resume");
    fixture::focus=0;step();require(fixture::current==0 && b->conversation.stage==Stage::Suspended,
        "cursor loss ended rather than suspended B");
    fixture::stopRequest=202;fixture::scenes[202].valid=false;step();
    require(b->closing && fixture::exits.back()==202,"external stop was dropped when native scene validation failed");
    steps(4);require(s.entries.empty() && fixture::panels.empty(),"final retirement retained sessions");
    fixture::scenes[203]={.observation={{103,203,303,8},Stage::Waiting,{0,140,0},{0,0,0}}};
    fixture::current=203;step();
    auto* c=dg::sceneEntry(203);require(c,"third conversation missing");
    const auto cId=c->conversation.id,cPanel=c->panel;
    fixture::resumeFailure=true;fixture::focus=cPanel;step();
    require(!s.controls.active() && fixture::scenes[203].parked && !c->closing,
        "failed resume destroyed the retained session");
    fixture::resumeFailure=false;step();
    require(s.controls.active()==cId && fixture::current==203,"resume did not recover");
    fixture::providerReady=false;fixture::leaveFailure=true;steps(4);
    require(!c->closing && c->leaveRequested && !fixture::panels[cPanel].open,
        "provider loss discarded a failed native exit or kept its panel showing");
    fixture::leaveFailure=false;steps(5);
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
    require(s.controls.active()!=d->conversation.id && fixture::scenes[204].parked && d->leaveRequested,
        "externally started scene kept the previous conversation");
    fixture::scenes[205].observation.stage=Stage::Waiting;step();
    require(fixture::exits.back()==204 && live()==1,"previous conversation was not retired after the new line");
    dg::beginLoad();fixture::current=0;fixture::pendingScene=0;step();dg::finishLoad(true);
    fixture::scenes[206]={.observation={{106,206,306,1},Stage::Waiting,{0,140,0},{0,0,0}}};
    fixture::pendingScene=206;fixture::presentationFailure=true;step();
    require(!fixture::presentedScene && !fixture::current && fixture::exits.back()==206,
        "failed presentation retained native ownership/controls without a panel");
    fixture::presentationFailure=false;steps(4);
    // Gaze starts a conversation only after the dwell, and attaches in that frame.
    const auto gazeUntilBegin=[&](std::uint32_t actor) {
        fixture::candidate=actor;const auto before=fixture::beginCount;
        for(unsigned i=0;i<12 && fixture::beginCount==before;++i)step();
        require(fixture::beginCount==before+1,"sustained gaze did not request the NPC");
    };
    fixture::scenes[207]={.observation={{107,207,307,1},Stage::Waiting,{0,140,0},{0,0,0}}};
    fixture::candidate=107;step();
    require(fixture::beginCount==0,"a single-frame glance started a conversation");
    gazeUntilBegin(107);fixture::candidate=0;
    require(dg::sceneEntry(207) && fixture::current==207 && fixture::presentedScene==207,
        "accepted gaze request with no player scene did not attach and present in the same frame");
    require(dg::ownsNativeDialogueUpdate(true,fixture::current,fixture::presentedScene),
        "presented native scene did not acquire update ownership");
    require(!dg::ownsNativeDialogueUpdate(false,207,207) && !dg::ownsNativeDialogueUpdate(true,208,207),
        "provider loss or external scene transition retained stale native suppression");
    dg::beginLoad();fixture::current=0;steps(4);dg::finishLoad(true);
    fixture::deferEntry=true;gazeUntilBegin(107);
    const auto attempts=fixture::beginCount;
    require(fixture::pendingScene==207 && fixture::panels.empty() && !fixture::presentedScene,
        "pending native greeting acquired controls before a scene/panel existed");
    fixture::candidate=108;
    steps(20);
    require(fixture::beginCount==attempts && fixture::pendingScene==207,
        "another gaze request replaced the pending greeting");
    fixture::providerReady=false;frame.ready=false;step();
    require(!fixture::pendingScene && !fixture::presentedScene,"provider loss stranded startup while input was unavailable");
    fixture::providerReady=true;frame.ready=true;fixture::deferEntry=false;step();
    require(!fixture::pendingScene && !fixture::current && fixture::panels.empty(),
        "NPC with no eligible greeting created an empty dialogue");
    fixture::candidate=0;
    fixture::scenes[209]={.observation={{109,209,309,1},Stage::Waiting,{0,140,0},{0,0,0}}};
    fixture::busyEntry=true;gazeUntilBegin(109);
    const auto busyAttempts=fixture::beginCount;
    fixture::busyEntry=false;step();
    require(fixture::beginCount==busyAttempts && !fixture::current,"busy NPC was retried every frame");
    frame.sequence+=90;step();fixture::candidate=0;
    require(dg::sceneEntry(209),"temporarily busy NPC was blacklisted until radius exit");
    auto* speaking=dg::sceneEntry(209);fixture::focus=speaking->panel;step();
    fixture::scenes[209].observation.stage=Stage::Speaking;fixture::scenes[209].observation.speechKey=9001;step();
    const auto requestSkip=[&](SkipRequest request) {
        fixture::skipClicked=request;DialoguePanel::draw(nullptr,fixture::panels[speaking->panel].context);step();
    };
    const SkipRequest valid{speaking->conversation.id,speaking->conversation.revision,9001};
    auto stale=valid;--stale.revision;requestSkip(stale);
    require(fixture::skips.empty(),"stale skip command reached native dialogue");
    fixture::focus=0;requestSkip(valid);
    require(fixture::skips.empty(),"off-panel skip reached native dialogue");
    fixture::focus=speaking->panel;step();requestSkip(valid);requestSkip(valid);
    require(fixture::skips==std::vector<std::uint64_t>{9001} && speaking->conversation.stage==Stage::Speaking,
        "skip repeated on one line or forced a scene/choice transition");
    fixture::scenes[209].observation.speechKey=9002;step();requestSkip(valid);
    require(fixture::skips.size()==1,"skip for an older spoken line reached the new line");
    require(ownsDialogueEntry(101,201,0,0) && ownsDialogueEntry(101,201,101,201) &&
        !ownsDialogueEntry(101,201,102,0) && !ownsDialogueEntry(101,201,101,202) && !ownsDialogueEntry(0,0,0,0),
        "startup lease captured an unrelated native context");
    require(!entryExpired(9999,false) && entryExpired(10000,false) && !entryExpired(60000,true),
        "startup watchdog abandoned live speech or retained an empty attempt indefinitely");
    require(detachedParkedContext(201,true,0,false,0,false) &&
        !detachedParkedContext(201,false,0,false,0,false) && !detachedParkedContext(201,true,101,false,0,false) &&
        !detachedParkedContext(201,true,0,true,0,false) && !detachedParkedContext(201,true,0,false,202,false) &&
        !detachedParkedContext(201,true,0,false,0,true),"repair captured foreign, active, presented or starting dialogue");
    // Turning to another NPC replaces the conversation only once its panel has
    // faded and the new NPC can greet; a glance while the panel shows never does.
    dg::beginLoad();fixture::current=0;steps(4);dg::finishLoad(true);fixture::focus=0;
    fixture::scenes[212]={.observation={{112,212,312,1},Stage::Waiting,{0,140,0},{0,0,0}}};
    fixture::scenes[213]={.observation={{113,213,313,1},Stage::Waiting,{0,-140,0},{0,0,0}}};
    gazeUntilBegin(112);
    auto* first=dg::sceneEntry(212);require(first,"gazed NPC conversation missing");
    fixture::candidate=113;steps(8);
    require(!first->leaveRequested && !dg::sceneEntry(213),"a glance at another NPC ended the visible conversation");
    fixture::head->forward={0,-1,0};fixture::greetable=false;steps(8);
    require(!first->leaveRequested,"conversation ended for an NPC without a greeting");
    // Checked before the faded entry retires on the following callback.
    fixture::greetable=true;frame.sequence+=90;steps(2);
    require(first->closing && first->switched && fixture::exits.back()==212,"turning to another NPC did not replace the conversation");
    steps(6);
    require(dg::sceneEntry(213) && live()==1 && !dg::remembered(112),
        "replacement conversation missing, duplicated, or the previous NPC stayed blocked");
    fixture::candidate=0;fixture::head->forward={0,1,0};
    dg::beginLoad();fixture::current=0;steps(4);dg::finishLoad(true);fixture::focus=0;
    fixture::scenes[210]={.observation={{110,210,310,2},Stage::Waiting,{0,210,0},{0,0,0}}};
    fixture::current=210;step();
    auto* atBoundary=dg::sceneEntry(210);
    require(atBoundary && !atBoundary->closing && fixture::scenes[210].parked,"3-meter boundary ended the retained conversation");
    fixture::current=210;fixture::detachedCurrent=true;fixture::scenes[210].observation.npcPosition[1]=211;step();
    require(atBoundary->closing && !fixture::current && fixture::exits.back()==210,
        "speaker-less parked scene stranded the configured full-leave cleanup");
    steps(4);require(s.entries.empty(),"radius recovery left a hidden blocking session");
    // Configuration reaches current, suspended and pending/discovery paths.
    PanelSettings radiusSettings;radiusSettings.leaveDistanceMeters=5;dg::configurePanel(radiusSettings);
    fixture::scenes[211]={.observation={{111,211,311,2},Stage::Waiting,{0,280,0},{0,0,0}}};
    fixture::current=211;step();
    auto* withinCustom=dg::sceneEntry(211);
    require(withinCustom && !withinCustom->closing && fixture::lastEntryRadius==5 && fixture::lastDiscoveryRadius==5,
        "custom leave distance was not applied to all coordinator entry paths");
    fixture::scenes[211].observation.npcPosition[1]=351;steps(5);
    require(s.entries.empty() && fixture::exits.back()==211,"custom 5-meter exit retained a conversation");
    // Exercise RPS's real hand selection, wheel publication, and capture calls.
    dg::beginLoad();fixture::current=0;step();
    auto& host=rpsui::FrameworkRuntime::get();host.setRendererReady(true);
    rejected.layoutWidth=panelLayoutWidth;rejected.layoutHeight=panelLayoutHeight;
    strcpy_s(rejected.panelId,"scroll-contract");std::uint64_t scrollPanel{};
    require(host.registerFocusedPanel(s.owner,rejected,scrollPanel)==Result::Ok,"scroll fixture rejected");
    framework::PanelPresentation scrollPose;scrollPose.sequence=1;scrollPose.open=1;scrollPose.pose.physicalHeight=scrollPose.pose.physicalWidth*400.f/1120.f;
    require(host.submitPanelPresentation(s.owner,scrollPanel,scrollPose)==Result::Ok,"scroll pose rejected");
    input::Frame inputFrame;inputFrame.ready=true;inputFrame.sequence=100000;
    inputFrame.hands[0].valid=true;inputFrame.hands[0].position[1]=-100;inputFrame.hands[0].forward[1]=1;
    inputFrame.hands[0].stick[1]=.8f;
    const auto sample=[&] {++inputFrame.sequence;host.handleInputFrame(inputFrame);rpsui::RenderPanelBatch result;host.snapshotRenderPanels(result);return result;};
    host.handleInputFrame({});auto routed=sample();routed=sample();
    require(routed.count==1 && routed.panels[0].pointerValid && routed.panels[0].scrollAxisY>0 &&
        rpsui::input::stickCaptured[0] && !rpsui::input::stickCaptured[1],"left pointer did not own vertical scroll/capture");
    inputFrame.hands[0].valid=false;inputFrame.hands[1]=inputFrame.hands[0];inputFrame.hands[1].valid=true;inputFrame.hands[1].stick[1]=-.8f;
    routed=sample();routed=sample();
    require(routed.panels[0].pointerHand==framework::PhysicalHand::Right && routed.panels[0].scrollAxisY<0 &&
        !rpsui::input::stickCaptured[0] && rpsui::input::stickCaptured[1],"right pointer did not take scroll/capture ownership");
    inputFrame.hands[1].forward[0]=1;inputFrame.hands[1].forward[1]=0;routed=sample();
    require(!routed.panels[0].pointerValid && routed.panels[0].scrollAxisY==0 &&
        !rpsui::input::stickCaptured[0] && !rpsui::input::stickCaptured[1],"pointer exit retained vertical input or stick capture");
    PanelSettings adjusted;adjusted.sideOffsetMeters=-.8f;adjusted.forwardOffsetMeters=.2f;
    adjusted.heightOffsetMeters=1.8f;adjusted.widthMeters=1.6f;adjusted.yawOffsetDegrees=-24.5f;adjusted.pitchDegrees=12.f;
    PanelAnchor customized;
    require(customized.initialize({0,140,0},{0,0,0},adjusted),"custom panel anchor rejected");
    scrollPose.pose=customized.at({0,140,0});++scrollPose.sequence;
    require(host.submitPanelPresentation(s.owner,scrollPanel,scrollPose)==Result::Ok &&
        std::abs(scrollPose.pose.center[0]+56.f)<.001f && std::abs(scrollPose.pose.center[1]-126.f)<.001f &&
        std::abs(scrollPose.pose.center[2]-126.f)<.001f && std::abs(scrollPose.pose.physicalWidth-112.f)<.001f,
        "INI-adjusted geometry failed the actual RPS pose contract");
    // Player anchor: starts toward the NPC, holds through a turn inside the dead zone,
    // then settles in front of the new facing, always as a pose RPS accepts.
    PanelSettings following;following.anchor=PanelAnchorMode::Player;following.followWidthMeters=1.2f;
    PanelAnchor follower;HeadPose eyes{{0,0,120},{0,1,0}};
    require(follower.initializeFollow(eyes,{0,140,0},{0,0,0},following),"player panel anchor rejected");
    const auto followed=[&](std::array<float,3> forward,int frames) {
        eyes.forward=forward;
        for (int frame=0;frame<frames;++frame) follower.follow(&eyes,{0,0,0},1./90.);
        scrollPose.pose=follower.at({0,140,0});++scrollPose.sequence;
        return host.submitPanelPresentation(s.owner,scrollPanel,scrollPose)==Result::Ok;
    };
    require(followed({std::sin(.17f),std::cos(.17f),0},90) && std::abs(scrollPose.pose.center[0])<.001f &&
        std::abs(scrollPose.pose.center[1]-38.5f)<.001f && std::abs(scrollPose.pose.center[2]-102.5f)<.001f,
        "player panel moved inside its turn dead zone");
    // It rests once within a degree of the facing: under 0.7 units at this distance.
    require(followed({1,0,0},270) && std::abs(scrollPose.pose.center[0]-38.5f)<.1f && std::abs(scrollPose.pose.center[1])<1.f &&
        std::abs(scrollPose.pose.center[2]-102.5f)<.1f && scrollPose.pose.front[0]<0,
        "player panel did not settle facing the eyes after a turn");
    std::cout<<"Single gaze-selected conversation, native handoff, configured exits, detached-pause recovery and safe panel retirement passed\n";
    return 0;
}catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
