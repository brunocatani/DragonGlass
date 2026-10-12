#include "PCH.h"
#include "Runtime.h"
#include "DialoguePanel.h"
#include "DialogueRange.h"
#include "PanelAnchor.h"
#include "NativeDialogue.h"
#include "RPSUICooperationApi.h"
#include "RPSUIFocusedPanelApi.h"
#include "RPSUIInputApi.h"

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
    bool closing{},leaveRequested{},stopRequested{},needsRefresh{true};
};
struct State {
    const rpsui::sdk::ApiV1* api{};
    const rpsui::sdk::FocusedPanelApiV1* focusedApi{};
    const rpsui::sdk::CooperationApiV1* cooperation{};
    const rpsui::sdk::InputApiV1* input{};
    std::uint64_t owner{},subscription{},nextId{1};
    ConversationState controls;
    PanelSettings panelSettings;
    std::vector<std::unique_ptr<Entry>> entries;
    std::array<std::uint32_t,capacity> attempted{};
    std::vector<SavedSession> restore;
    std::mutex persistenceMutex;
    std::array<SavedSession,capacity> persisted{};
    std::uint32_t persistedCount{};
    std::size_t discoveryCursor{},attemptCursor{},attemptCheckCursor{};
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
void close(Entry& value) {
    if (value.closing) return;
    auto& s=state();
    value.closing=true;value.conversation.stage=Stage::Ended;
    native::releasePresentation(value.identity.sceneId);
    s.controls.forget(value.conversation.id);
    rpsui::sdk::PanelPresentationV1 presentation;
    presentation.sequence=++value.sequence;
    (void)s.api->submitPanelPresentation(s.owner,value.panel,&presentation);
    value.view->publish({});
}
void retire() {
    auto& s=state();
    std::erase_if(s.entries,[&](const std::unique_ptr<Entry>& value) {
        if (!value->closing) return false;
        const auto result=s.cooperation->unregisterPanelSafely(s.owner,value->panel);
        // Busy has already closed callback admission; preserve context until
        // the next ordinary input callback can finish the handshake.
        return result==rpsui::sdk::ResultV1::Ok || result==rpsui::sdk::ResultV1::PanelNotRegistered;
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
    // A quest may replace SCEN while the same NPC exchange is still open.
    // Preserve its established placement across that native handoff.
    for (const auto& previous:s.entries) if (!previous->closing && previous->identity.actorId==observed.identity.actorId) {
        value->anchor=previous->anchor;break;
    }
    if (!value->anchor.ready() && !value->anchor.initialize(observed.npcPosition,observed.playerPosition,s.panelSettings)) return nullptr;
    rpsui::sdk::PanelRegistrationV1 registration;
    std::snprintf(registration.panelId,sizeof(registration.panelId),"DGDialogue_%llu",value->conversation.id);
    std::snprintf(registration.displayName,sizeof(registration.displayName),"Dialogue %08X",observed.identity.actorId);
    registration.pixelWidth=panelPixelWidth;registration.pixelHeight=panelPixelHeight;
    registration.defaultPhysicalWidth=s.panelSettings.widthMeters*unitsPerMeter;
    registration.minimumPhysicalWidth=registration.maximumPhysicalWidth=registration.defaultPhysicalWidth;
    registration.flags=static_cast<unsigned>(rpsui::sdk::PanelFlagV1::Transparent)|
        static_cast<unsigned>(rpsui::sdk::PanelFlagV1::FixedSize);
    registration.sortOrder=100;registration.renderCallback=&DialoguePanel::render;registration.userData=value->view.get();
    const auto result=s.focusedApi->registerPanel(s.owner,&registration,&value->panel);
    if (result!=rpsui::sdk::ResultV1::Ok) {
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
    rpsui::sdk::PanelPresentationV1 presentation;
    presentation.sequence=++value.sequence;presentation.open=1;
    presentation.pose=value.anchor.at(observation.npcPosition);
    return state().api->submitPanelPresentation(state().owner,value.panel,&presentation)==rpsui::sdk::ResultV1::Ok;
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
    s.controls.reset();s.attempted={};s.discoveryCursor=0;s.nextDiscoveryFrame=0;
    for (auto& value:s.entries) close(*value);
    retire();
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
void tick(const rpsui::sdk::InputFrameV1& frame) {
    auto& s=state();
    if (!s.thread) s.thread=GetCurrentThreadId();
    s.inputSequence=frame.sequence;
    if (s.thread!=GetCurrentThreadId()) {
        native::setPresentationReady(false);return;
    }
    if (s.resetRequested.load()) {
        if (!reset()) return;
        s.resetRequested=false;
    }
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
    SessionId focused{};
    for (auto& value:s.entries) {
        if (value->closing) continue;
        const auto observation=native::observe(value->identity);
        if (!observation) {
            value->stopRequested=true;value->leaveRequested=true;
        }
        if (observation && dialogueRange(observation->playerPosition,observation->npcPosition,unitsPerMeter,s.panelSettings.leaveDistanceMeters)!=RangeResult::Inside)
            value->leaveRequested=true;
        if (value->view->failed()) value->leaveRequested=true;
        if (value->leaveRequested) {
            rpsui::sdk::PanelPresentationV1 hidden;hidden.sequence=++value->sequence;
            (void)s.api->submitPanelPresentation(s.owner,value->panel,&hidden);
            continue;
        }
        if (value->needsRefresh) (void)refresh(*value);
        if (!pose(*value,*observation)) continue;
        rpsui::sdk::PanelStateV1 panel;
        if (s.api->getPanelState(s.owner,value->panel,&panel)==rpsui::sdk::ResultV1::Ok && panel.pointerValid)
            focused=value->conversation.id;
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
    for (auto& value:s.entries) {
        const auto skip=value->view->takeSkip();
        if (skip && !value->closing && !value->leaveRequested && value->snapshot &&
            value.get()==active && s.controls.focused()==value->conversation.id &&
            value->conversation.stage==Stage::Speaking && skip->session==value->conversation.id &&
            skip->revision==value->conversation.revision && skip->speechKey==value->speechKey &&
            skip->speechKey!=value->lastSkippedSpeech && native::skip(value->identity,skip->speechKey)) {
            value->lastSkippedSpeech=skip->speechKey;
            spdlog::info("Dialogue skip requested actor={:08X} scene={:08X} speech={:016X}",
                value->identity.actorId,value->identity.sceneId,skip->speechKey);
        }
        const auto selection=value->view->takeSelection();
        if (!selection || value->closing || !value->snapshot) continue;
        if (s.controls.select(value->conversation,*selection)) {
            const auto queued=s.controls.take(value->conversation);
            if (queued && queued->option<value->snapshot->choices.size()) {
                const auto& row=value->snapshot->choices[queued->option];
                if (native::select(value->identity,row.nativeOption,row.infoId)) {
                    value->conversation.stage=Stage::Speaking;publish(*value);
                    spdlog::info("Dialogue response actor={:08X} scene={:08X} info={:08X}",
                        value->identity.actorId,value->identity.sceneId,row.infoId);
                } else value->needsRefresh=true;
            }
        }
    }
    if (providerReady && !native::entryPending() && !active && !focused && s.entries.size()<capacity && frame.sequence>=s.nextDiscoveryFrame) {
        if (const auto candidate=native::nearbyCandidate(s.discoveryCursor,s.panelSettings.leaveDistanceMeters)) {
            const bool known=std::any_of(s.entries.begin(),s.entries.end(),[&](const auto& value) {
                return value->identity.actorId==*candidate && !value->closing;
            });
            if (!known && std::find(s.attempted.begin(),s.attempted.end(),*candidate)==s.attempted.end()) {
                const auto result=native::begin(*candidate);
                // Ambient speech/loading is temporary. Do not blacklist an
                // otherwise eligible NPC until the player leaves the radius.
                if (result==native::BeginResult::Busy) s.nextDiscoveryFrame=frame.sequence+90;
                else {
                    s.attempted[s.attemptCursor++%capacity]=*candidate;
                    spdlog::info("Dialogue proximity request actor={:08X} accepted={} scene={:08X}",
                        *candidate,result==native::BeginResult::Started,native::currentSceneId());
                }
                if (result==native::BeginResult::Started && native::completeEntry(providerReady,s.panelSettings.leaveDistanceMeters)) {
                    if (const auto entered=native::observeCurrent()) (void)presentCurrent(*entered);
                }
            }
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
void RPSUI_CALL onFrame(const rpsui::sdk::InputFrameV1* frame,void*) noexcept {
    try {if (frame && frame->structSize>=sizeof(*frame)) tick(*frame);}
    catch (...) {
        if (!state().faulted.exchange(true)) spdlog::error("Dialogue callback failed; closing owned conversations on the game thread");
    }
}
}
void configurePanel(const PanelSettings& settings) {
    // Written before subscription; callbacks only read these immutable values.
    if (!state().subscription) state().panelSettings=settings;
}
bool startRuntime() {
    auto& s=state();
    if (s.subscription) return true;
    s.api=rpsui::sdk::RequestApiV1();s.focusedApi=rpsui::sdk::RequestFocusedPanelApiV1();
    s.cooperation=rpsui::sdk::RequestCooperationApiV1();s.input=rpsui::sdk::RequestInputApiV1();
    if (!s.api || !s.focusedApi || !s.cooperation || !s.input) return false;
    rpsui::sdk::ConsumerRegistrationV1 registration;
    strcpy_s(registration.consumerId,"DGDialogue");strcpy_s(registration.displayName,"DG Dialogue");
    registration.requestedFeatures=s.api->featureBits;
    rpsui::sdk::ConsumerHandleV1 owner;
    if (s.api->registerConsumer(&registration,&owner)!=rpsui::sdk::ResultV1::Ok) return false;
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
void save(const F4SE::SerializationInterface* stream) {
    if (!stream || !stream->OpenRecord(0x53444744,1)) return;
    auto& s=state();
    std::scoped_lock lock(s.persistenceMutex);
    const auto count=s.persistedCount;
    if (!stream->WriteRecordData(&count,sizeof(count))) return;
    for (std::uint32_t index=0;index<count;++index) {
        const auto& record=s.persisted[index];
        if (!stream->WriteRecordData(&record,sizeof(record))) return;
    }
}
void load(const F4SE::SerializationInterface* stream) {
    auto& s=state();std::scoped_lock lock(s.persistenceMutex);s.restore.clear();s.persistedCount=0;
    if (!stream) return;
    std::uint32_t type{},version{},length{};
    while (stream->GetNextRecordInfo(type,version,length)) {
        if (type!=0x53444744 || version!=1) continue;
        std::uint32_t count{};
        if (length<sizeof(count) || stream->ReadRecordData(&count,sizeof(count))!=sizeof(count) ||
            count>capacity || length!=sizeof(count)+count*sizeof(SavedSession)) continue;
        for (std::uint32_t index=0;index<count;++index) {
            SavedSession record;
            if (stream->ReadRecordData(&record,sizeof(record))!=sizeof(record)) {s.restore.clear();return;}
            const auto actor=stream->ResolveFormID(record.actor),scene=stream->ResolveFormID(record.scene);
            if (record.phase<0 || record.paused>1 || !actor || !scene) continue;
            if (s.restore.size()>=capacity || std::any_of(s.restore.begin(),s.restore.end(),
                [&](const SavedSession& saved){return saved.scene==*scene;})) continue;
            record.actor=*actor;record.scene=*scene;s.restore.push_back(record);
            if (record.paused) native::setOwnedPause(*scene,true);
        }
    }
}
}
