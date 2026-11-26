#include "PCH.h"
#include "Runtime.h"
#include "DialoguePanel.h"
#include "DialogueRange.h"
#include "GazeControl.h"
#include "PanelAnchor.h"
#include "NativeDialogue.h"
#include <RPS_UI_Framework/Client.h>
#include <RPS_UI_Framework/Cooperation.h>
#include <RPS_UI_Framework/FocusedPanel.h>
#include <RPS_UI_Framework/Input.h>
#include <RPS/Runtime/SavedForm.h>

namespace dg {
namespace {
constexpr std::size_t capacity=128;
constexpr float unitsPerMeter=70.f;
struct SavedSession {
    std::uint32_t actor{},scene{},action{};
    std::int32_t phase{-1};
    std::uint32_t paused{};
};
static_assert(sizeof(SavedSession)==20);
struct Entry {
    native::Identity identity;
    Conversation conversation;
    std::unique_ptr<DialoguePanel> view;
    std::uint64_t panel{},sequence{},speechKey{};
    std::shared_ptr<DialogueSnapshot> snapshot;
    PanelAnchor anchor;
    std::uint64_t lastSkippedSpeech{};
    // Gaze control: the highlighted choice, kept per choice list (revision).
    int highlight{-1};
    std::uint64_t highlightRevision{};
    bool gazed{};
    // Presentation: shown follows gaze or the cursor; opacity fades toward it.
    // A new entry starts shown so RPS validates its pose before native ownership.
    float opacity{};
    bool shown{true},presented{};
    bool closing{},leaveRequested{},stopRequested{},needsRefresh{true};
    // Ended because the player chose another NPC; that NPC may be greeted again.
    bool switched{};
    // A placement setting changed: the panel is placed again at the next observation.
    bool replace{};
};
struct State {
    const rpsui::api::framework::Api* api{};
    const rpsui::api::focused_panel::Api* focusedApi{};
    const rpsui::api::cooperation::Api* cooperation{};
    const rpsui::api::input::Api* input{};
    std::uint64_t owner{},subscription{},nextId{1};
    ConversationState controls;
    PanelSettings panelSettings;
    std::vector<std::unique_ptr<Entry>> entries;
    std::array<std::uint32_t,capacity> attempted{};
    std::vector<SavedSession> restore;
    std::mutex persistenceMutex;
    std::array<SavedSession,capacity> persisted{};
    std::uint32_t persistedCount{};
    std::size_t attemptCursor{},attemptCheckCursor{};
    GazeSweep sweep;
    GazeDwell dwell;
    GazeNavigator navigator;
    bool gazeCapture{};
    std::optional<HeadPose> head;
    bool headAvailable{true};
    double lastSeconds{};
    std::atomic_bool loaded{},resetRequested{},faulted{};
    std::atomic_bool saving{};
    DWORD thread{};
    native::ReadStage lastReadStage{native::ReadStage::Ready};
    native::EntryDiagnostic lastEntryDiagnostic;
    std::uint64_t nextEntryLog{};
    std::uint64_t nextDiscoveryFrame{};
    std::uint64_t nextFocusLog{},nextFailureLog{},inputSequence{};
    int readiness{-1};
    State() {entries.reserve(capacity);restore.reserve(capacity);}
};
State& state() {static State value;return value;}
Entry* entry(SessionId id) noexcept {
    for (auto& value:state().entries) if (value->conversation.id==id) return value.get();
    return nullptr;
}
Entry* sceneEntry(std::uint32_t scene) noexcept {
    for (auto& value:state().entries) if (value->identity.sceneId==scene && !value->closing) return value.get();
    return nullptr;
}
void publish(Entry& value) {
    if (!value.snapshot) return;
    auto copy=std::make_shared<DialogueSnapshot>(*value.snapshot);
    copy->conversation=value.conversation;
    value.snapshot=copy;value.view->publish(std::move(copy));
}
bool refresh(Entry& value) {
    auto result=native::inspect(value.identity);
    if (!result.snapshot) {
        if (result.stage!=state().lastReadStage) {
            state().lastReadStage=result.stage;
            spdlog::warn("Dialogue read stopped at stage {} actor={:08X} scene={:08X}",
                static_cast<unsigned>(result.stage),value.identity.actorId,value.identity.sceneId);
        }
        return false;
    }
    value.snapshot=std::make_shared<DialogueSnapshot>(std::move(*result.snapshot));
    value.snapshot->worldUnitsPerMeter=unitsPerMeter;
    ++value.conversation.revision;
    value.needsRefresh=false;
    publish(value);
    return true;
}
bool remembered(std::uint32_t actor) noexcept {
    const auto& attempted=state().attempted;
    return actor && std::find(attempted.begin(),attempted.end(),actor)!=attempted.end();
}
void remember(std::uint32_t actor) noexcept {
    auto& s=state();
    if (actor && !remembered(actor)) s.attempted[s.attemptCursor++%capacity]=actor;
}
void hide(Entry& value) {
    if (!value.presented) return;
    auto& s=state();
    rpsui::api::framework::PanelPresentation hidden;hidden.sequence=++value.sequence;
    (void)s.api->submitPanelPresentation(s.owner,value.panel,&hidden);
    value.presented=false;
}
bool pointed(const Entry& value) {
    auto& s=state();
    rpsui::api::framework::PanelState panel;
    return value.presented && s.api->getPanelState(s.owner,value.panel,&panel)==rpsui::api::Result::Ok && panel.pointerValid;
}
// Fade an ending panel. One under the cursor vanishes at once so it never holds
// the pointer's stick capture after its conversation is gone.
void fadeOut(Entry& value,double elapsed) {
    value.shown=false;
    value.opacity=pointed(value)?0.f:fadeToward(value.opacity,false,elapsed);
    value.view->setOpacity(value.opacity);
    if (value.opacity<=0.f) hide(value);
}
void close(Entry& value) {
    if (value.closing) return;
    auto& s=state();
    value.closing=true;value.shown=false;value.conversation.stage=Stage::Ended;
    native::releasePresentation(value.identity.sceneId);
    s.controls.forget(value.conversation.id);
    // The last text fades out with inactive rows.
    publish(value);
    // An ended NPC is not greeted again until the player leaves its radius;
    // one the player turned away from for someone else may be greeted again.
    if (value.switched) {
        for (auto& attempted:s.attempted) if (attempted==value.identity.actorId) attempted=0;
    } else remember(value.identity.actorId);
}
void retire() {
    auto& s=state();
    std::erase_if(s.entries,[&](const std::unique_ptr<Entry>& value) {
        if (!value->closing || value->opacity>0.f) return false;
        hide(*value);value->view->publish({});
        const auto result=s.cooperation->unregisterPanelSafely(s.owner,value->panel);
        // Busy has already closed callback admission; preserve context until
        // the next ordinary input callback can finish the handshake.
        return result==rpsui::api::Result::Ok || result==rpsui::api::Result::PanelNotRegistered;
    });
}
Entry* adopt(const native::Observation& observed) {
    auto& s=state();
    if (auto* existing=sceneEntry(observed.identity.sceneId)) return existing;
    if (s.entries.size()>=capacity) return nullptr;
    auto value=std::make_unique<Entry>();
    value->identity=observed.identity;
    value->conversation={.id=s.nextId++,.actorId=observed.identity.actorId,
        .sceneId=observed.identity.sceneId,.actionId=observed.identity.actionId,
        .phase=observed.identity.phase,.stage=observed.stage};
    value->view=std::make_unique<DialoguePanel>();
    value->view->setStyle(s.panelSettings.style);
    value->view->setTheme(s.panelSettings.theme);
    // A quest may replace SCEN while the same NPC exchange is still open.
    // Preserve its established placement across that native handoff.
    for (const auto& previous:s.entries) if (!previous->closing && previous->identity.actorId==observed.identity.actorId) {
        value->anchor=previous->anchor;break;
    }
    if (!value->anchor.ready()) {
        const bool placed=s.panelSettings.anchor==PanelAnchorMode::Player ?
            s.head && value->anchor.initializeFollow(*s.head,observed.npcPosition,observed.playerPosition,s.panelSettings) :
            value->anchor.initialize(observed.npcPosition,observed.playerPosition,s.panelSettings);
        if (!placed) {
            spdlog::warn("Dialogue panel placement rejected actor={:08X} scene={:08X} anchor={} head={}",observed.identity.actorId,
                observed.identity.sceneId,static_cast<unsigned>(s.panelSettings.anchor),s.head.has_value());
            return nullptr;
        }
    }
    rpsui::api::framework::PanelRegistration registration;
    std::snprintf(registration.panelId,sizeof(registration.panelId),"DragonGlass_%llu",value->conversation.id);
    std::snprintf(registration.displayName,sizeof(registration.displayName),"Dialogue %08X",observed.identity.actorId);
    value->view->describe(registration);
    registration.defaultPhysicalWidth=s.panelSettings.panelWidthMeters()*unitsPerMeter;
    // Any width the settings allow, so a live change of Width reaches the open panel; FixedSize
    // keeps the player from resizing it.
    registration.minimumPhysicalWidth=minimumPanelWidthMeters*unitsPerMeter;
    registration.maximumPhysicalWidth=maximumPanelWidthMeters*unitsPerMeter;
    registration.flags=static_cast<unsigned>(rpsui::api::framework::PanelFlag::Transparent)|
        static_cast<unsigned>(rpsui::api::framework::PanelFlag::FixedSize);
    registration.sortOrder=100;
    const auto result=s.focusedApi->registerPanel(s.owner,&registration,&value->panel);
    if (result!=rpsui::api::Result::Ok) {
        spdlog::error("Dialogue panel registration failed: {}",static_cast<unsigned>(result));return nullptr;
    }
    auto* resultValue=value.get();
    s.entries.push_back(std::move(value));
    if (!refresh(*resultValue)) {close(*resultValue);return nullptr;}
    spdlog::info("Conversation opened actor={:08X} scene={:08X} phase={} session={}",
        observed.identity.actorId,observed.identity.sceneId,observed.identity.phase,resultValue->conversation.id);
    return resultValue;
}
bool pose(Entry& value,const native::Observation& observation) {
    if (!value.anchor.ready()) return false;
    value.view->setOpacity(value.opacity);
    if (!value.shown && value.opacity<=0.f) {hide(value);return true;}
    rpsui::api::framework::PanelPresentation presentation;
    presentation.sequence=++value.sequence;presentation.open=1;
    presentation.pose=value.anchor.at(observation.npcPosition);
    if (state().api->submitPanelPresentation(state().owner,value.panel,&presentation)!=rpsui::api::Result::Ok) return false;
    value.presented=true;return true;
}
// The player looks at the NPC's body or at the panel beside it. Once shown, a
// panel keeps showing inside a wider release cone. A panel following the player
// goes wherever they look, so looking away never hides it.
bool looked(const Entry& value,const native::Observation& observation) {
    const auto& s=state();
    if (value.anchor.follows()) return true;
    if (!s.head) return true; // An HMD read failure never hides an open conversation.
    const float cone=s.panelSettings.gazeAngleDegrees+(value.shown?gazeReleaseMarginDegrees:0.f);
    if (angleToNpc(*s.head,observation.npcPosition,unitsPerMeter)<=cone) return true;
    const auto panel=value.anchor.at(observation.npcPosition);
    return angleToPanel(*s.head,{panel.center[0],panel.center[1],panel.center[2]},panel.physicalWidth*.5f)<=cone;
}
// The player's head aims at the panel itself (not merely the NPC), within a small margin.
bool gazesAtPanel(const Entry& value,const native::Observation& observation) {
    const auto& s=state();
    if (!s.head || !value.presented) return false;
    const auto panel=value.anchor.at(observation.npcPosition);
    const auto vector=[](const float* v){return std::array<float,3>{v[0],v[1],v[2]};};
    return dg::lookingAtPanel(*s.head,vector(panel.center),vector(panel.right),vector(panel.up),vector(panel.front),
        panel.physicalWidth*.5f,panel.physicalHeight*.5f,gazePanelMarginMeters*unitsPerMeter);
}
// Hands the right controller's trigger, grip and the stick's vertical axis to the panel
// the player looks at, or gives them back. Renewed every input callback while held.
void captureForGaze(bool active) {
    auto& s=state();
    if (!active && !s.gazeCapture) return;
    rpsui::api::input::Capture request;
    if (active) {
        request.buttons[1]=(1ull<<33)|(1ull<<2);
        request.stickAxes[1]=static_cast<std::uint8_t>(rpsui::api::input::StickAxis::Vertical);
    }
    const bool held=s.input->capture(s.subscription,&request) && active;
    if (held!=s.gazeCapture) spdlog::info("Dialogue gaze control {}",held?"took the right trigger, grip and stick up/down":"released the right controller");
    s.gazeCapture=held;
}
bool skipLine(Entry& value,std::uint64_t speechKey) {
    if (speechKey==value.lastSkippedSpeech || !native::skip(value.identity,speechKey)) return false;
    value.lastSkippedSpeech=speechKey;
    spdlog::info("Dialogue skip requested actor={:08X} scene={:08X} speech={:016X}",
        value.identity.actorId,value.identity.sceneId,speechKey);
    return true;
}
void choose(Entry& value,const Selection& selection) {
    auto& s=state();
    if (!s.controls.select(value.conversation,selection)) return;
    const auto queued=s.controls.take(value.conversation);
    if (!queued || queued->option>=value.snapshot->choices.size()) return;
    const auto& row=value.snapshot->choices[queued->option];
    if (native::select(value.identity,row.nativeOption,row.infoId)) {
        value.conversation.stage=Stage::Speaking;publish(value);
        spdlog::info("Dialogue response actor={:08X} scene={:08X} info={:08X}",
            value.identity.actorId,value.identity.sceneId,row.infoId);
    } else value.needsRefresh=true;
}
// One gaze-controlled frame of the conversation the player looks at: the stick moves the
// highlight, trigger chooses it (or skips the NPC's line), grip ends the conversation.
void gazeControl(Entry& value,const rpsui::api::input::HandInput& hand,double seconds) {
    auto& s=state();
    const auto& choices=value.snapshot->choices;
    if (value.highlightRevision!=value.conversation.revision) {
        value.highlightRevision=value.conversation.revision;value.highlight=firstEnabled(choices);
    }
    const auto command=s.navigator.update({hand.stick[1],(hand.pressed&(1ull<<33))!=0,
        (hand.pressed&((1ull<<2)|(1ull<<34)))!=0},seconds);
    if (command.step) value.highlight=moveHighlight(choices,value.highlight,command.step);
    if (command.dismiss) {
        value.leaveRequested=true;
        spdlog::info("Dialogue dismissed with grip actor={:08X} scene={:08X}",value.identity.actorId,value.identity.sceneId);
    } else if (command.confirm) {
        if (value.conversation.stage==Stage::Speaking && value.speechKey) (void)skipLine(value,value.speechKey);
        else if (value.conversation.stage==Stage::Waiting && value.highlight>=0 &&
            static_cast<std::size_t>(value.highlight)<choices.size() && choices[static_cast<std::size_t>(value.highlight)].enabled)
            choose(value,{value.conversation.id,value.conversation.revision,static_cast<std::uint32_t>(value.highlight)});
    }
    value.view->setHighlight(value.highlight);
}
// Only one conversation exists at a time. Keep the native owner, else the
// newest; the rest take the ordinary full exit. Covers save restores and
// scenes the game starts itself while another conversation is retained.
void keepSingleConversation() {
    auto& s=state();
    Entry* keeper=entry(s.controls.active());
    if (keeper && (keeper->closing || keeper->leaveRequested)) keeper=nullptr;
    if (!keeper) for (auto& value:s.entries) if (!value->closing && !value->leaveRequested &&
        (!keeper || value->conversation.id>keeper->conversation.id)) keeper=value.get();
    for (auto& value:s.entries) if (value.get()!=keeper && !value->closing && !value->leaveRequested) {
        value->leaveRequested=true;
        spdlog::info("Dialogue single-conversation exit actor={:08X} scene={:08X} kept actor={:08X}",
            value->identity.actorId,value->identity.sceneId,keeper?keeper->identity.actorId:0);
    }
}
Entry* presentCurrent(const native::Observation& current) {
    auto& s=state();auto* value=adopt(current);
    if (!value) {(void)native::leave(current.identity);return nullptr;}
    if (auto* previous=entry(s.controls.active());previous && previous!=value) {
        if (previous->conversation.stage==Stage::Waiting && native::observe(previous->identity)) {
            native::setOwnedPause(previous->identity.sceneId,true);
            previous->conversation.stage=Stage::Suspended;publish(*previous);
            (void)s.controls.commit({previous->conversation.id,0});
        } else {
            native::setOwnedPause(previous->identity.sceneId,false);close(*previous);
        }
    }
    if (!s.controls.active()) (void)s.controls.commit({0,value->conversation.id});
    if (value->identity!=current.identity) {
        value->lastSkippedSpeech=0;
        value->identity=current.identity;
        value->conversation.actorId=current.identity.actorId;value->conversation.actionId=current.identity.actionId;
        value->conversation.phase=current.identity.phase;value->needsRefresh=true;
    }
    if (value->conversation.stage!=current.stage) {
        value->conversation.stage=current.stage;value->needsRefresh=true;
    }
    if (value->speechKey!=current.speechKey) {
        value->speechKey=current.speechKey;value->lastSkippedSpeech=0;value->needsRefresh=true;
    }
    if (current.readStage!=native::ReadStage::Ready && s.inputSequence>=s.nextFailureLog) {
        s.nextFailureLog=s.inputSequence+300;
        spdlog::warn("Spoken-line read stopped at stage {} actor={:08X}",
            static_cast<unsigned>(current.readStage),current.identity.actorId);
    }
    // Native startup remains authoritative until content and a visible pose
    // are accepted. Never suppress its update on provider readiness alone.
    if (!pose(*value,current) || !native::serviceCurrent(current.identity,current.stage==Stage::Waiting)) {
        value->leaveRequested=true;
        spdlog::error("Dialogue presentation/ownership rejected actor={:08X} scene={:08X}",
            current.identity.actorId,current.identity.sceneId);
    }
    return value;
}
bool reset() {
    auto& s=state();
    std::unique_lock lock(s.persistenceMutex,std::try_to_lock);
    if (!lock.owns_lock()) return false;
    native::setPresentationReady(false);
    native::resetOwnedPauses();
    for (const auto& saved:s.restore) if (saved.paused) native::setOwnedPause(saved.scene,true);
    s.controls.reset();s.sweep.reset();s.dwell.reset();s.nextDiscoveryFrame=0;
    for (auto& value:s.entries) {close(*value);value->opacity=0;}
    retire();
    s.attempted={};
    return true;
}
bool finishExit(Entry& value) {
    const bool done=value.stopRequested ? native::completeStop(value.identity) : native::leave(value.identity);
    if (!done) {
        auto& s=state();
        if (s.inputSequence>=s.nextFailureLog) {
            s.nextFailureLog=s.inputSequence+300;
            spdlog::warn("Dialogue cleanup retained for retry actor={:08X} scene={:08X}",
                value.identity.actorId,value.identity.sceneId);
        }
        return false;
    }
    native::setOwnedPause(value.identity.sceneId,false);close(value);return true;
}
void tick(const rpsui::api::input::Frame& frame) {
    auto& s=state();
    if (!s.thread) s.thread=GetCurrentThreadId();
    s.inputSequence=frame.sequence;
    if (s.thread!=GetCurrentThreadId()) {
        native::setPresentationReady(false);return;
    }
    const double elapsed=s.lastSeconds>0 && frame.seconds>s.lastSeconds ? frame.seconds-s.lastSeconds : 0;
    s.lastSeconds=frame.seconds;
    if (s.resetRequested.load()) {
        if (!reset()) return;
        s.resetRequested=false;
    }
    for (auto& value:s.entries) if (value->closing) fadeOut(*value,elapsed);
    retire();
    if (!s.loaded.load() || s.saving) return;
    const bool providerReady=!s.faulted && s.api->isFrameworkReady();
    const int readiness=(providerReady?1:0)|(frame.ready?2:0);
    if (readiness!=s.readiness) {
        s.readiness=readiness;
        spdlog::info("Dialogue gameplay readiness: renderer={} input={} frame={}",providerReady,frame.ready!=0,frame.sequence);
    }
    // A renderer loss can leave input callbacks alive. Retire owned dialogues
    // through their native cleanup instead of releasing all parked scenes at
    // once into the shared player context. No further discovery is allowed.
    if (!providerReady) for (auto& value:s.entries) if (!value->closing) value->leaveRequested=true;
    native::setPresentationReady(providerReady || !s.entries.empty());
    if (frame.ready || !providerReady) (void)native::completeEntry(providerReady,s.panelSettings.leaveDistanceMeters);
    if (!frame.ready) {s.controls.focus(0);return;}
    // Read before any panel is placed: a panel following the player starts from it.
    s.head=native::headPose();
    if (s.head.has_value()!=s.headAvailable) {
        s.headAvailable=s.head.has_value();
        if (s.headAvailable) spdlog::info("Dialogue gaze available");
        else spdlog::warn("Dialogue gaze unavailable: HMD pose rejected; open panels stay visible and no conversation starts");
    }

    std::vector<SavedSession> restored;
    {
        std::unique_lock lock(s.persistenceMutex,std::try_to_lock);
        if (lock.owns_lock() && !s.restore.empty()) restored.swap(s.restore);
    }
    for (const auto& saved:restored) {
        const native::Identity identity{saved.actor,saved.scene,saved.action,saved.phase};
        bool accepted=false;
        if (auto observed=native::observe(identity)) {
            if (auto* value=adopt(*observed)) {
                accepted=true;
                if (saved.paused) {
                    native::setOwnedPause(identity.sceneId,true);
                    value->conversation.stage=Stage::Suspended;publish(*value);
                }
            }
        }
        if (!accepted) {
            // Invalid restore records may still own a parked identity installed
            // by the serialization callback. Never strand it without an entry.
            native::setOwnedPause(identity.sceneId,false);
        }
    }
    const auto current=native::observeCurrent();
    if (current) {
        (void)presentCurrent(*current);
    } else if (auto* old=entry(s.controls.active()); old && native::currentSceneId()!=old->identity.sceneId) {
        native::setOwnedPause(old->identity.sceneId,false);close(*old);
    }
    if (!current) {
        const auto diagnostic=native::entryDiagnostic();
        if ((diagnostic.pendingActor || diagnostic.managerActive || diagnostic.inputLayer || diagnostic.playerScene) &&
            (diagnostic!=s.lastEntryDiagnostic || frame.sequence>=s.nextEntryLog)) {
            s.lastEntryDiagnostic=diagnostic;s.nextEntryLog=frame.sequence+300;
            spdlog::info("Dialogue entry waiting: stage={} playerScene={:08X} speaker={:08X} speakerScene={:08X} presented={:08X} managerActive={} inputLayer={} vanillaMenuOpen={} phase={} flags={:X} pendingActor={:08X} pendingScene={:08X}",
                static_cast<unsigned>(diagnostic.stage),diagnostic.playerScene,diagnostic.speaker,diagnostic.speakerScene,
                diagnostic.presentedScene,diagnostic.managerActive,diagnostic.inputLayer,diagnostic.vanillaMenuOpen,diagnostic.phase,diagnostic.sceneFlags,
                diagnostic.pendingActor,diagnostic.pendingScene);
        }
    }
    if (const auto stop=native::takeStopRequest()) if (auto* value=sceneEntry(stop)) {
        value->stopRequested=true;value->leaveRequested=true;
    }
    keepSingleConversation();
    SessionId focused{};
    for (auto& value:s.entries) {
        if (value->closing) continue;
        const auto observation=native::observe(value->identity);
        if (observation && value->replace) {
            PanelAnchor placed;
            const bool ok=s.panelSettings.anchor==PanelAnchorMode::Player ?
                s.head && placed.initializeFollow(*s.head,observation->npcPosition,observation->playerPosition,s.panelSettings) :
                placed.initialize(observation->npcPosition,observation->playerPosition,s.panelSettings);
            if (ok) {value->anchor=placed;value->replace=false;}
        }
        if (!observation) {
            value->stopRequested=true;value->leaveRequested=true;
        } else value->anchor.follow(s.head?&*s.head:nullptr,observation->playerPosition,elapsed);
        if (observation && dialogueRange(observation->playerPosition,observation->npcPosition,unitsPerMeter,s.panelSettings.leaveDistanceMeters)!=RangeResult::Inside)
            value->leaveRequested=true;
        if (value->view->failed()) value->leaveRequested=true;
        if (value->leaveRequested) {
            fadeOut(*value,elapsed);
            if (observation) (void)pose(*value,*observation);
            else {value->opacity=0;hide(*value);}
            continue;
        }
        if (value->needsRefresh) (void)refresh(*value);
        // Cursor focus keeps a panel showing while the player reads it at an angle.
        const bool cursor=pointed(*value);
        value->shown=cursor || looked(*value,*observation);
        value->opacity=fadeToward(value->opacity,value->shown,elapsed);
        if (!pose(*value,*observation)) continue;
        // Looking at the panel focuses it as the pointer does; the pointer wins while on it.
        value->gazed=!cursor && value->opacity>=1.f && gazesAtPanel(*value,*observation);
        if ((cursor || value->gazed) && value->presented) focused=value->conversation.id;
    }
    s.controls.focus(focused);
    auto* active=entry(s.controls.active());
    if (active && active->leaveRequested) {
        if (!finishExit(*active)) return;
        active=nullptr;
    }
    // Finish deferred full exits in their own native context. An ordinary focus
    // switch never uses this path and never executes scene-exit fragments.
    if (!active || active->conversation.stage==Stage::Waiting) {
        for (auto& value:s.entries) if (!value->closing && value->leaveRequested) {
            if (active) {
                if (!native::suspend(active->identity)) break;
                active->conversation.stage=Stage::Suspended;publish(*active);
                (void)s.controls.commit({active->conversation.id,0});active=nullptr;
            }
            if (!finishExit(*value)) return;
            break;
        }
    }
    auto* desired=entry(focused);
    const auto handoff=s.controls.next(active?&active->conversation:nullptr,desired?&desired->conversation:nullptr);
    if (handoff) {
        if (active && !native::suspend(active->identity)) return;
        if (active) {active->conversation.stage=Stage::Suspended;publish(*active);}
        SessionId resumed{};
        if (desired && !desired->closing && !desired->leaveRequested && native::resume(desired->identity)) {
            resumed=desired->conversation.id;desired->conversation.stage=Stage::Waiting;
            desired->needsRefresh=true;(void)refresh(*desired);
        }
        (void)s.controls.commit({handoff->suspend,resumed});
        if (frame.sequence>=s.nextFocusLog) {
            s.nextFocusLog=frame.sequence+90;
            spdlog::info("Dialogue focus handoff frame={} suspended={} resumed={} focused={}",frame.sequence,handoff->suspend,resumed,focused);
        }
    }
    active=entry(s.controls.active());
    // Gaze control belongs to the active conversation while the player looks at its panel.
    Entry* gazing=active && active->gazed && !active->closing && !active->leaveRequested && active->snapshot &&
        s.controls.focused()==active->conversation.id &&
        (active->conversation.stage==Stage::Waiting || active->conversation.stage==Stage::Speaking) ? active : nullptr;
    captureForGaze(gazing!=nullptr);
    if (!gazing) s.navigator.reset();
    for (auto& value:s.entries) if (value.get()!=gazing) value->view->setHighlight(-1);
    if (gazing && s.gazeCapture) gazeControl(*gazing,frame.hands[1],frame.seconds);
    for (auto& value:s.entries) {
        const auto skip=value->view->takeSkip();
        if (skip && !value->closing && !value->leaveRequested && value->snapshot &&
            value.get()==active && s.controls.focused()==value->conversation.id &&
            value->conversation.stage==Stage::Speaking && skip->session==value->conversation.id &&
            skip->revision==value->conversation.revision && skip->speechKey==value->speechKey)
            (void)skipLine(*value,skip->speechKey);
        const auto selection=value->view->takeSelection();
        if (!selection || value->closing || value->leaveRequested || !value->snapshot) continue;
        choose(*value,*selection);
    }
    // Conversations start only with the closest NPC the player keeps looking at.
    // Looking at another NPC ends a retained conversation only once its panel
    // has faded (a panel following the player never fades; gaze at it focuses it),
    // its cursor is gone, its NPC line has finished and the new NPC has a
    // greeting, so a passing glance never loses a conversation.
    const auto gazed=providerReady && s.head && !native::entryPending() ?
        native::gazeCandidate(s.sweep,*s.head,s.panelSettings.gazeAngleDegrees,s.panelSettings.leaveDistanceMeters) : 0;
    const auto chosen=s.dwell.update(gazed,frame.seconds);
    if (chosen && !remembered(chosen) && frame.sequence>=s.nextDiscoveryFrame) {
        Entry* live{};bool exiting{};
        for (auto& value:s.entries) if (!value->closing) {
            if (value->leaveRequested) exiting=true;
            else live=value.get();
        }
        if (!live && !exiting) {
            const auto result=native::begin(chosen);
            // Ambient speech/loading is temporary. Do not blacklist an
            // otherwise eligible NPC until the player leaves the radius.
            if (result==native::BeginResult::Busy) s.nextDiscoveryFrame=frame.sequence+90;
            else {
                remember(chosen);
                spdlog::info("Dialogue gaze request actor={:08X} accepted={} scene={:08X}",
                    chosen,result==native::BeginResult::Started,native::currentSceneId());
            }
            if (result==native::BeginResult::Started && native::completeEntry(providerReady,s.panelSettings.leaveDistanceMeters)) {
                if (const auto entered=native::observeCurrent()) (void)presentCurrent(*entered);
            }
        } else if (live && live->identity.actorId!=chosen && (live->anchor.follows() || (!live->shown && live->opacity<=0.f)) &&
            live->conversation.id!=focused && !(live==active && live->conversation.stage==Stage::Speaking)) {
            if (native::canGreet(chosen)) {
                live->leaveRequested=true;live->switched=true;
                spdlog::info("Dialogue gaze switch from actor={:08X} scene={:08X} to actor={:08X}",
                    live->identity.actorId,live->identity.sceneId,chosen);
            } else s.nextDiscoveryFrame=frame.sequence+90;
        }
    }
    for (unsigned work=0;work<4;++work) {
        auto& attempted=s.attempted[s.attemptCheckCursor++%capacity];
        if (!attempted) continue;
        const auto distance=native::distanceMeters(attempted);
        if (!distance || *distance>s.panelSettings.leaveDistanceMeters) attempted=0;
    }
    {
        std::unique_lock lock(s.persistenceMutex,std::try_to_lock);
        if (lock.owns_lock()) {
            s.persistedCount=0;
            for (const auto& value:s.entries) if (!value->closing && !value->leaveRequested) {
                const auto& id=value->identity;
                s.persisted[s.persistedCount++]={id.actorId,id.sceneId,id.actionId,id.phase,
                    value->conversation.stage==Stage::Suspended?1u:0u};
            }
        }
    }
}
void RPSUI_CALL onFrame(const rpsui::api::input::Frame* frame,void*) noexcept {
    try {if (frame && frame->size>=sizeof(*frame)) tick(*frame);}
    catch (...) {
        if (!state().faulted.exchange(true)) spdlog::error("Dialogue callback failed; closing owned conversations on the game thread");
    }
}
}
void configurePanel(const PanelSettings& settings) {
    // Game thread: at startup, and for each Mods Config change, preview, Save or Discard; the input
    // callback reads the settings on the same thread. Open panels take the look at once and are
    // placed again when a placement setting changed.
    auto& s=state();
    auto before=s.panelSettings;
    before.style=settings.style;before.theme=settings.theme;
    before.leaveDistanceMeters=settings.leaveDistanceMeters;before.gazeAngleDegrees=settings.gazeAngleDegrees;
    const bool placementChanged=!(before==settings);
    s.panelSettings=settings;
    for (auto& value:s.entries) {
        if (value->closing) continue;
        value->view->setStyle(settings.style);value->view->setTheme(settings.theme);
        value->replace|=placementChanged;
    }
}
bool startRuntime() {
    auto& s=state();
    if (s.subscription) return true;
    const auto module=GetModuleHandleW(rpsui::api::kModuleName);
    const auto query=module?reinterpret_cast<rpsui::api::QueryInterfaceV1>(GetProcAddress(module,rpsui::api::kQueryExportName)):nullptr;
    if (rpsui::api::acquire(query,s.api)!=rpsui::api::Result::Ok || rpsui::api::acquire(query,s.focusedApi)!=rpsui::api::Result::Ok ||
        rpsui::api::acquire(query,s.cooperation)!=rpsui::api::Result::Ok || rpsui::api::acquire(query,s.input)!=rpsui::api::Result::Ok) return false;
    rpsui::api::framework::ConsumerRegistration registration;
    strcpy_s(registration.consumerId,"DragonGlass");strcpy_s(registration.displayName,"DragonGlass");
    rpsui::api::framework::ConsumerHandle owner;
    if (s.api->registerConsumer(&registration,&owner)!=rpsui::api::Result::Ok) return false;
    s.owner=owner.ownerToken;s.subscription=s.input->subscribe(&onFrame,nullptr);
    if (!s.subscription) {(void)s.cooperation->unregisterConsumerSafely(s.owner);s.owner=0;return false;}
    return true;
}
void beginLoad() noexcept {
    auto& s=state();s.loaded=false;s.resetRequested=true;s.saving=false;s.faulted=false;
    native::setPresentationReady(false);
    std::scoped_lock lock(s.persistenceMutex);s.persistedCount=0;s.restore.clear();
}
void finishLoad(bool success) noexcept {state().loaded=success;}
void beforeSave() noexcept {
    state().saving=true;
}
void afterSave() noexcept {state().saving=false;}
// Session record (0x53444744) version 2: a u32 count, then per session the actor and scene as
// saved forms (plugin and local ID) followed by SavedSession as version 1
// stored it (its own actor and scene fields hold the saving session's IDs).
// Version 1 held SavedSession alone, its IDs resolved through F4SE.
constexpr std::uint32_t sessionRecord=0x53444744,sessionVersion=2,rawSessionVersion=1;
namespace saved_forms=RPS::Runtime::SavedForms;
using SavedFormDirectory=saved_forms::EngineFormDirectory<RE::TESDataHandler,RE::TESForm>;
void save(const F4SE::SerializationInterface* stream) {
    auto* handler=RE::TESDataHandler::GetSingleton();
    if (!stream || !handler || !stream->OpenRecord(sessionRecord,sessionVersion)) return;
    const SavedFormDirectory directory{*handler};
    const auto write=[&](const void* data,std::uint32_t bytes){return stream->WriteRecordData(data,bytes);};
    const auto form=[&](std::uint32_t id){
        auto saved=saved_forms::save(id,directory);
        if (!saved) spdlog::warn("Session form {:08X} names no loaded plugin; saved as none",id);
        return saved.value_or(saved_forms::SavedForm{});
    };
    auto& s=state();
    std::scoped_lock lock(s.persistenceMutex);
    const auto count=s.persistedCount;
    if (!stream->WriteRecordData(&count,sizeof(count))) return;
    for (std::uint32_t index=0;index<count;++index) {
        const auto& record=s.persisted[index];
        if (!saved_forms::write(form(record.actor),write) || !saved_forms::write(form(record.scene),write) ||
            !stream->WriteRecordData(&record,sizeof(record))) return;
    }
    spdlog::info("Saved {} dialogue sessions (version {})",count,sessionVersion);
}
void load(const F4SE::SerializationInterface* stream) {
    auto& s=state();std::scoped_lock lock(s.persistenceMutex);s.restore.clear();s.persistedCount=0;
    if (!stream) return;
    auto* handler=RE::TESDataHandler::GetSingleton();
    std::uint32_t type{},version{},length{};
    while (stream->GetNextRecordInfo(type,version,length)) {
        if (type!=sessionRecord || (version!=rawSessionVersion && version!=sessionVersion)) continue;
        const bool savedForms=version==sessionVersion;
        if (savedForms && !handler) continue;
        std::uint32_t count{},remaining=length;
        if (length<sizeof(count) || stream->ReadRecordData(&count,sizeof(count))!=sizeof(count) || count>capacity ||
            (!savedForms && length!=sizeof(count)+count*sizeof(SavedSession))) continue;
        remaining-=sizeof(count);
        const auto read=[&](void* data,std::uint32_t bytes){return stream->ReadRecordData(data,bytes);};
        std::size_t dropped{};
        for (std::uint32_t index=0;index<count;++index) {
            SavedSession record;
            std::optional<std::uint32_t> actor,scene;
            if (savedForms) {
                const auto savedActor=saved_forms::read(read,remaining);
                const auto savedScene=savedActor?saved_forms::read(read,remaining):std::nullopt;
                if (!savedScene || remaining<sizeof(record) || stream->ReadRecordData(&record,sizeof(record))!=sizeof(record)) {s.restore.clear();return;}
                remaining-=sizeof(record);
                const SavedFormDirectory directory{*handler};
                const auto resolvedActor=saved_forms::resolve(*savedActor,directory),resolvedScene=saved_forms::resolve(*savedScene,directory);
                if (resolvedActor) actor=resolvedActor.formID;
                if (resolvedScene) scene=resolvedScene.formID;
                if ((!actor || !scene) && dropped++<8) {
                    const auto& lost=actor?*savedScene:*savedActor;
                    spdlog::info("Dialogue session dropped: {} {:06X} {}",lost.file,lost.id,saved_forms::statusName((actor?resolvedScene:resolvedActor).status));
                }
            } else {
                if (stream->ReadRecordData(&record,sizeof(record))!=sizeof(record)) {s.restore.clear();return;}
                actor=stream->ResolveFormID(record.actor);scene=stream->ResolveFormID(record.scene);
            }
            if (record.phase<0 || record.paused>1 || !actor || !scene) continue;
            if (s.restore.size()>=capacity || std::any_of(s.restore.begin(),s.restore.end(),
                [&](const SavedSession& saved){return saved.scene==*scene;})) continue;
            record.actor=*actor;record.scene=*scene;s.restore.push_back(record);
            if (record.paused) native::setOwnedPause(*scene,true);
        }
        spdlog::info("Loaded {} dialogue sessions (version {})",s.restore.size(),version);
    }
}
}
