#include "PCH.h"
#include "NativeDialogue.h"
#include "NativeMemory.h"
#include "DialogueEntry.h"
#include "DialogueRange.h"
#include <RPS/Runtime/HookChain.h>

namespace dg::native {
namespace {
bool initialized{};
std::uintptr_t image{};
std::atomic_bool presentationReady{};
std::atomic_uint32_t presentedScene{};
// The callback owns startup and its timestamp. Hooks only read the atomic pair;
// no transient actor/INFO/process pointers survive a native call.
std::atomic_uint64_t pendingEntry{};
std::uint64_t entryStartedMilliseconds{};
std::uint32_t pendingGreetingInfo{}; // callback-owned, for cancellation of its own queued greeting
bool menuCloseQueued{}; // game-thread service; one close per observed menu lifetime
std::uint64_t lastServiceMilliseconds{}; // owned manager's native skip debounce clock
std::uint64_t nextDetachLogMilliseconds{}; // callback-only recovery diagnostic throttle
// Published on the game callback; hooks may inspect the fixed identity set.
// Engine pointers are never published. At most the owned session budget can
// request deferred stops, so the queue cannot grow beyond this bounded set.
constexpr std::size_t sessionBudget=128;
std::array<std::atomic_uint32_t,sessionBudget> parkedScenes{},stopRequests{};
using ManagerUpdate=void(*)(void*);
using ShowMenu=void(*)();
using FaceTarget=void(*)(RE::PlayerCharacter*,RE::TESObjectREFR*,bool);
using SceneActive=void(*)(void*,bool);
using SceneUpdate=void(*)(void*);
ManagerUpdate originalManagerUpdate{};
ShowMenu originalShowMenu{};
FaceTarget originalFaceTarget{};
SceneActive originalSceneActive{};
SceneUpdate originalSceneUpdate{};

template<class T> T function(std::uintptr_t rva) noexcept {
    return reinterpret_cast<T>(image+rva);
}
// The native bytes, or another plugin's detour at that entry: DG only calls
// these functions, and calling the entry runs them either way.
bool guard(std::uintptr_t rva,std::initializer_list<std::uint8_t> expected) {
    if (!RPS::Runtime::HookChain::resolveEntry(image+rva,{expected.begin(),expected.size()})) {
        spdlog::error("DG native boundary rejected at RVA {:X}",rva); return false;
    }
    return true;
}
// What the gun-pose call reached: the native dispatch or another plugin's detour.
std::uintptr_t gunPoseCallee{};
RE::PlayerCharacter* player() noexcept {
    RE::PlayerCharacter* value{};
    return read(image+0x5b043f0,value) && plausible(reinterpret_cast<std::uintptr_t>(value)) ? value : nullptr;
}
void* manager() noexcept {
    void* value{};
    return read(image+0x5930600,value) && plausible(reinterpret_cast<std::uintptr_t>(value)) ? value : nullptr;
}
RE::NiPointer<RE::TESObjectREFR> resolve(std::uint32_t handle) {
    RE::NiPointer<RE::TESObjectREFR> result;
    if (handle && handle!=0xffffffff) {
        using Lookup=bool(*)(const std::uint32_t*,RE::NiPointer<RE::TESObjectREFR>*);
        function<Lookup>(0x00ac90)(&handle,&result);
    }
    return result;
}
RE::NiPointer<RE::TESObjectREFR> target(void* menu) {
    std::uint32_t handle{};
    return read(menu,0x14,handle) ? resolve(handle) : RE::NiPointer<RE::TESObjectREFR>{};
}
std::uint32_t formId(const void* form) noexcept {
    std::uint32_t id{};
    return form && read(form,0x14,id) ? id : 0;
}
bool formType(const void* form,std::uint8_t type) noexcept {
    std::uint8_t observed{};
    return form && read(form,0x1a,observed) && observed==type;
}
bool talking(RE::TESObjectREFR* ref) noexcept {
    std::uintptr_t table{},entry{};
    if (!ref || !read(ref,0,table) || !read(table+0x270,entry) || !plausible(entry)) return true;
    return reinterpret_cast<bool(*)(RE::TESObjectREFR*)>(entry)(ref);
}
bool inCombat(RE::Actor* actor) noexcept {
    // VR IsInCombat is slot FF, not the FE slot in this SDK. The latter
    // returns a float. Verified by IsInCombat's condition evaluator 1404B84E0,
    // Actor implementation 140E50320 and player override 140F5E200.
    std::uintptr_t table{},entry{};
    if (!actor || !read(actor,0,table) || !read(table+0x7f8,entry) || !plausible(entry)) return true;
    return reinterpret_cast<bool(*)(RE::Actor*)>(entry)(actor);
}
bool hasParkedScene(std::uint32_t id) noexcept {
    if (!id) return false;
    return std::any_of(parkedScenes.begin(),parkedScenes.end(),[id](const auto& value){return value.load()==id;});
}
bool detachReassertedPause() {
    auto* pc=player();auto* menu=manager();
    if (!pc || !menu) return false;
    const auto sceneId=formId(pc->GetCurrentScene());
    std::uint8_t active{};
    if (!sceneId || !read(menu,0x4c,active)) return false;
    auto speaker=target(menu);
    if (!detachedParkedContext(sceneId,hasParkedScene(sceneId),formId(speaker.get()),active!=0,
        presentedScene.load(std::memory_order_acquire),pendingEntry.load(std::memory_order_acquire)!=0)) return false;
    pc->SetCurrentScene(nullptr);
    const bool detached=pc->GetCurrentScene()==nullptr;
    const auto now=GetTickCount64();
    if (detached && now>=nextDetachLogMilliseconds) {
        nextDetachLogMilliseconds=now+3000;
        spdlog::info("Detached reasserted parked dialogue scene={:08X}; retained conversation is resumable",sceneId);
    }
    return detached;
}
struct Scene {
    void* address{};
    void* quest{};
    std::uint32_t id{},flags{};
    std::int32_t phase{-1};
    std::uintptr_t actions{};
    std::uint32_t count{};
    std::uint32_t phaseCount{};
};
bool readSceneDefinition(void* address,Scene& scene) noexcept {
    scene.address=address; scene.id=formId(address);
    return scene.id && formType(address,0x7e) && read(address,0x28,scene.flags) &&
        read(address,0xcc,scene.phase) && read(address,0x90,scene.actions) &&
        read(address,0xa0,scene.count) && read(address,0xa8,scene.quest) &&
        read(address,0x40,scene.phaseCount) && scene.phaseCount &&
        scene.count<=4096 && (scene.count==0 || plausible(scene.actions)) &&
        plausible(reinterpret_cast<std::uintptr_t>(scene.quest));
}
bool readScene(void* address,Scene& scene) noexcept {
    return readSceneDefinition(address,scene) && scene.phase>=0 &&
        static_cast<std::uint32_t>(scene.phase)<scene.phaseCount && (scene.flags&1) && !(scene.flags&0x100000);
}
struct Action {
    void* address{};
    std::uint32_t alias{},id{},input{4},flags{};
    std::uint8_t status{};
    std::uint16_t start{},end{};
};
bool readAction(void* address,Action& action) noexcept {
    std::uintptr_t table{};
    action.address=address;
    return read(address,0,table) && table==image+0x2ca0788 && read(address,8,action.alias) &&
        read(address,0x0c,action.start) && read(address,0x0e,action.end) &&
        read(address,0x10,action.flags) && read(address,0x14,action.status) &&
        read(address,0x18,action.id) && read(address,0xe0,action.input);
}
std::optional<Action> findAction(const Scene& scene) noexcept {
    // The engine action array is bounded before reading. No engine pointer
    // escapes this call. Construction/type and fields are in the raw audit.
    for (std::uint32_t index=0;index<scene.count;++index) {
        void* address{}; Action action;
        if (!read(scene.actions+index*sizeof(void*),address)) return std::nullopt;
        if (readAction(address,action) && !(action.status&2) &&
            ((action.status&1) || (action.start<=scene.phase && action.end>=scene.phase))) return action;
    }
    return std::nullopt;
}
bool containsDialogue(const Scene& scene) noexcept {
    for (std::uint32_t index=0;index<scene.count;++index) {
        void* address{}; Action action;
        if (!read(scene.actions+index*sizeof(void*),address)) return false;
        if (readAction(address,action)) return true;
    }
    return false;
}
bool managedContext() noexcept {
    if (!presentationReady.load(std::memory_order_acquire)) return false;
    auto* pc=player(); Scene scene;
    if (pc && readScene(pc->GetCurrentScene(),scene) && containsDialogue(scene)) return true;
    // CE9CA0 installs the speaker before it requests the menu; the player's
    // current-scene setter may run later in the same native entry sequence.
    // Cover that interval using the speaker's already-running scene.
    auto actor=target(manager());
    const auto pending=pendingEntry.load(std::memory_order_acquire);
    if (pending && actor && ownsDialogueEntry(static_cast<std::uint32_t>(pending>>32),
        static_cast<std::uint32_t>(pending),formId(actor.get()),pc?formId(pc->GetCurrentScene()):0)) return true;
    return actor && readScene(actor->GetCurrentScene(),scene) && containsDialogue(scene) && !hasParkedScene(scene.id);
}
void managerUpdateHook(void* value) noexcept {
    // CEA600 also attaches the initial NPC scene to the player (CEA968/CEAA22).
    // Suppressing it merely because the speaker has a scene deadlocks entry:
    // observeCurrent never sees a player scene, no panel is registered, and
    // the native entry's controls never reach serviceCurrent's release path.
    if (!presentationReady.load(std::memory_order_acquire)) {originalManagerUpdate(value);return;}
    auto* pc=player();
    const auto before=pc?formId(pc->GetCurrentScene()):0;
    if (!ownsNativeDialogueUpdate(presentationReady.load(std::memory_order_acquire),before,
        presentedScene.load(std::memory_order_acquire))) {
        originalManagerUpdate(value);
        const auto after=pc?formId(pc->GetCurrentScene()):0;
        if (after && after!=before) {
            try {spdlog::info("Native dialogue entry attached player scene={:08X}",after);} catch(...) {}
        }
    }
}
void showMenuHook() noexcept {
    if (!managedContext()) originalShowMenu();
}
void faceTargetHook(RE::PlayerCharacter* pc,RE::TESObjectREFR* actor,bool forced) noexcept {
    const auto pending=pendingEntry.load(std::memory_order_acquire);
    const bool starting=presentationReady.load(std::memory_order_acquire) && pending &&
        formId(actor)==static_cast<std::uint32_t>(pending>>32);
    if (!starting && !managedContext()) originalFaceTarget(pc,actor,forced);
}
bool dialogueGunPoseHook(RE::Actor* actor,std::uint32_t requestedPose) noexcept {
    // Only CE9CA0's entry call is intercepted. E561E0 dispatches a gun-pose
    // action; ordinary weapon input and other callers retain that function.
    if (actor==player() && managedContext()) return true;
    return reinterpret_cast<bool(*)(RE::Actor*,std::uint32_t)>(gunPoseCallee)(actor,requestedPose);
}
void sceneActiveHook(void* scene,bool active) noexcept {
    const auto id=formId(scene);
    if (!active && id) {
        for (std::size_t index=0;index<parkedScenes.size();++index) {
            if (parkedScenes[index].load()==id) {
                stopRequests[index].store(id);
                return;
            }
        }
    }
    originalSceneActive(scene,active);
}
void sceneUpdateHook(void* scene) noexcept {
    // Suppress the same update body gated by native PauseScene, but do not
    // change the engine's serialized pause flag. Saves remain usable without
    // this plugin and script-owned pause state is never cleared by us.
    if (!hasParkedScene(formId(scene))) originalSceneUpdate(scene);
}
struct Hook {
    std::uintptr_t rva{};
    std::span<const std::uint8_t> prefix;
    std::uintptr_t replacement{};
    void* continuation{};
};
void* prepareHook(Hook& hook) {
    const auto resolved=RPS::Runtime::HookChain::resolveEntry(image+hook.rva,hook.prefix);
    if (!resolved) return nullptr;
    if (resolved.foreign()) {
        // Another plugin's jump replaces the prologue: its detour is the
        // continuation, and DG's 5-byte branch replaces only that jump.
        spdlog::info("DG hook at RVA {:X} chains behind {}",hook.rva,resolved.owner);
        hook.continuation=reinterpret_cast<void*>(resolved.callee);
        return hook.continuation;
    }
    std::array<std::uint8_t,32> observed{};
    if (!copy(reinterpret_cast<void*>(image+hook.rva),observed.data(),hook.prefix.size())) return nullptr;
    auto* storage=static_cast<std::uint8_t*>(F4SE::GetTrampoline().allocate(hook.prefix.size()+14));
    std::memcpy(storage,observed.data(),hook.prefix.size());
    // All stolen instructions were checked in raw disassembly and contain no
    // relative addressing. The continuation uses an absolute indirect jump.
    const std::uint8_t jump[]{0xff,0x25,0,0,0,0};
    std::memcpy(storage+hook.prefix.size(),jump,sizeof(jump));
    const auto targetAddress=image+hook.rva+hook.prefix.size();
    std::memcpy(storage+hook.prefix.size()+6,&targetAddress,sizeof(targetAddress));
    hook.continuation=storage;
    return storage;
}
bool matchingCurrent(const Identity& identity) {
    auto* pc=player(); auto* menu=manager();
    if (!pc || !menu || formId(pc->GetCurrentScene())!=identity.sceneId) return false;
    auto actor=target(menu);
    return actor && formId(actor.get())==identity.actorId;
}
bool releaseManagerLayer(void* menu) noexcept {
    // The native reset owns its input-layer refcount; never memset a manager
    // or release a borrowed BSInputEnableLayer pointer from the consumer.
    function<void(*)(void*)>(0xce9b80)(menu);
    return true;
}
bool vanillaMenuOpen() {
    const auto* ui=RE::UI::GetSingleton();
    static const RE::BSFixedString name("DialogueMenu");
    return ui && ui->GetMenuOpen(name);
}
void closeVanillaMenu() {
    if (!vanillaMenuOpen()) {menuCloseQueued=false;return;}
    if (!menuCloseQueued) {
        // The native hide message destroys DialogueMenu and releases its OWN
        // +158 input layer and VR mode 5. Resetting MenuTopicManager's +20 layer
        // cannot release those controls. Hide does not advance the scene.
        function<void(*)()>(0x1339220)();menuCloseQueued=true;
    }
}
void clearManagerInput(void* menu) noexcept {
    releaseManagerLayer(menu);
    const std::uint8_t no=0;
    (void)write(menu,0x53,no);(void)write(menu,0x55,no);
}
struct GreetingMode {
    void* process;
    std::uint8_t previous;
    explicit GreetingMode(void* value):process(value),previous(function<std::uint8_t(*)(void*)>(0xe9cbe0)(value)) {
        function<void(*)(void*,std::uint8_t)>(0xe9cc00)(process,1);
    }
    ~GreetingMode() {function<void(*)(void*,std::uint8_t)>(0xe9cc00)(process,previous);}
    GreetingMode(const GreetingMode&)=delete;
    GreetingMode& operator=(const GreetingMode&)=delete;
};
void abandonEntry(const char* reason) {
    const auto pending=pendingEntry.load(std::memory_order_acquire);
    if (!pending) return;
    const auto actorId=static_cast<std::uint32_t>(pending>>32),sceneId=static_cast<std::uint32_t>(pending);
    auto* pc=player();auto* menu=manager();auto speaker=target(menu);
    auto* form=RE::TESForm::GetFormByID(actorId);
    auto* actor=formType(form,0x41)?static_cast<RE::Actor*>(form):nullptr;
    std::uint8_t active{};
    // Never clean up a different quest/manual conversation. Keep suppression
    // during native cleanup, then retire only this startup identity.
    if (pc && menu && actor && read(menu,0x4c,active) && (!active || formId(speaker.get())==actorId) &&
        (!pc->GetCurrentScene() || formId(pc->GetCurrentScene())==sceneId) &&
        (!actor->GetCurrentScene() || formId(actor->GetCurrentScene())==sceneId)) {
        Scene started;
        if (!pc->GetCurrentScene() && readScene(actor->GetCurrentScene(),started))
            pc->SetCurrentScene(static_cast<RE::BGSScene*>(started.address));
        // Radius/provider loss can happen before the greeting has assigned the
        // singleton speaker. Bind only its already-started scene for full exit.
        if (pc->GetCurrentScene() && (!active || formId(speaker.get())!=actorId)) {
            function<void(*)(void*,RE::TESObjectREFR*)>(0xceaf40)(menu,actor);
            releaseManagerLayer(menu);
            const std::uint8_t yes=1;(void)write(menu,0x4c,yes);active=1;
        }
        if (active) function<void(*)(void*,RE::TESObjectREFR*,RE::BGSScene*,bool)>(0xceb250)(menu,actor,pc->GetCurrentScene(),true);
        else {
            void* process{};void* high{};void* info{};
            if (read(actor,0x300,process) && read(process,0x10,high) && read(high,0x400,info) &&
                formType(info,0x4f) && formId(info)==pendingGreetingInfo) actor->StopCurrentDialogue(false);
        }
        if (formId(pc->GetCurrentScene())==sceneId) pc->SetCurrentScene(nullptr);
        clearManagerInput(menu);
        function<void(*)(void*,RE::TESObjectREFR*)>(0xceaf40)(menu,nullptr);
        closeVanillaMenu();
    }
    pendingEntry.store(0,std::memory_order_release);pendingGreetingInfo=0;
    spdlog::warn("Dialogue startup ended actor={:08X} scene={:08X} reason={}",actorId,sceneId,reason);
}
bool textCopy(const char* source,std::string& output) {
    output.clear();
    if (!source) return true;
    // Bounds protect corrupt string chains, not authored option counts/layout.
    constexpr std::size_t maxBytes=1024*1024;
    for (std::size_t offset=0;offset<maxBytes;++offset) {
        char value{};
        if (!read(reinterpret_cast<std::uintptr_t>(source)+offset,value)) return false;
        if (!value) return true;
        output.push_back(value);
    }
    return false;
}
struct Speech {
    // Borrowed only within observe/snapshot. The durable key is INFO + line
    // index, never an engine allocation address.
    void* response{};
    std::uint64_t key{};
};
ReadStage speech(RE::TESObjectREFR* actor,Speech& out) noexcept {
    if (!formType(actor,0x41) || !talking(actor)) return ReadStage::Ready;
    void* process{};void* high{};void* item{};
    // Actor +300 is consumed in 2AAD60 and CEAF40. The high-process +10 /
    // dialogue-item +438 chain is paired in E8EE00 (read) and E8E960 (clear).
    if (!read(actor,0x300,process)) return ReadStage::SpeechProcess;
    if (!process) return ReadStage::Ready;
    if (!read(process,0x10,high)) return ReadStage::SpeechProcess;
    if (!high) return ReadStage::Ready;
    if (!read(high,0x438,item)) return ReadStage::SpeechItem;
    if (!item) return ReadStage::Ready;
    std::uintptr_t entries{};std::uint32_t count{},index{};void* info{};
    // CE7B20 constructs the pointer array, INFO +18, and index +38;
    // CE7F20 independently bounds the current index by count +10.
    if (!read(item,0,entries) || !read(item,0x10,count) || !read(item,0x38,index) ||
        !read(item,0x18,info) || count>4096 || !formType(info,0x4f)) return ReadStage::SpeechItem;
    if (index>=count) return ReadStage::Ready;
    if (!plausible(entries) || !read(entries+index*sizeof(void*),out.response) ||
        !plausible(reinterpret_cast<std::uintptr_t>(out.response))) return ReadStage::SpeechResponse;
    out.key=(static_cast<std::uint64_t>(formId(info))<<32)|(static_cast<std::uint64_t>(index)+1);
    return ReadStage::Ready;
}
bool stringValue(const void* source,const char*& value) noexcept {
    // Localized/fixed strings can include a shallow indirection. Check the
    // root, then contain a rejected deeper native string read at this boundary.
    std::uintptr_t root{};
    if (!read(source,0,root) || (root && !plausible(root))) return false;
    __try {value=function<const char*(*)(const void*)>(0x1bb8e0)(source);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}
ReadStage choice(void* info,std::uint32_t index,void* quest,Choice& out) {
    if (!formType(info,0x4f)) return ReadStage::TopicInfo;
    out.infoId=formId(info); out.nativeOption=index;
    void* leaf=info;
    std::array<void*,64> visited{};
    for (unsigned depth=0;;++depth) {
        if (depth==visited.size()) return ReadStage::SharedInfo;
        if (std::find(visited.begin(),visited.begin()+depth,leaf)!=visited.begin()+depth)
            return ReadStage::SharedInfo;
        visited[depth]=leaf;
        void* next{};
        if (!read(leaf,0x30,next)) return ReadStage::SharedInfo;
        if (!next) break;
        if (!formType(next,0x4f)) return ReadStage::SharedInfo;
        leaf=next;
    }
    void* response{};
    if (!read(leaf,0x48,response) || !plausible(reinterpret_cast<std::uintptr_t>(response)))
        return ReadStage::Response;
    using GetText=const char*(*)(const void*);
    const char* fullText{};
    if (!stringValue(response,fullText) || !textCopy(fullText,out.text)) return ReadStage::Text;
    if (!textCopy(function<GetText>(0x60c850)(leaf),out.prompt)) return ReadStage::Text;
    if (out.text.empty()) out.text=out.prompt;
    if (out.text.empty()) return ReadStage::Text;
    // The native quest parser supplies live alias substitutions, as in the
    // vanilla button-text path. The engine owns the BSString allocation.
    if (quest) {
        std::uint32_t instance{};
        if (!read(quest,0x50,instance)) return ReadStage::Text;
        RE::BSStringT<char> buffer;
        function<void(*)(RE::BSStringT<char>*,const char*,std::uint64_t)>(0x044c90)(&buffer,out.text.c_str(),0);
        if (!buffer.c_str()) return ReadStage::Text;
        function<void(*)(RE::BSStringT<char>*,void*,std::uint32_t)>(0x55ff50)(&buffer,quest,instance);
        if (!buffer.c_str()) return ReadStage::Text;
        out.text=buffer.c_str();
    }
    std::uint16_t flags{};
    if (!read(leaf,0x44,flags)) return ReadStage::TopicInfo;
    out.said=(flags&0x4000)!=0;
    out.challenge=function<std::uint32_t(*)(void*)>(0x60c3b0)(leaf);
    out.challengeResult=function<std::int32_t(*)(void*)>(0x60c600)(leaf);
    return ReadStage::Ready;
}
// ---- XDI framework ---------------------------------------------------------
// Game-thread state: forms resolved at data ready, and the extended response the
// player submitted. select() arms it; the response-resolution hooks below read
// it. Scene updates, DG's input callback and both of those run on the game thread.
XdiForms xdiForms;
struct ExtendedSelection {
    std::uint32_t sceneId{},actionId{},slot{4},playerInfo{};
    std::int32_t index{-1};
    bool voiced{};
};
std::optional<ExtendedSelection> armed;
constexpr auto keywordType=static_cast<std::uint8_t>(RE::ENUM_FORM_ID::kKYWD);
constexpr auto globalType=static_cast<std::uint8_t>(RE::ENUM_FORM_ID::kGLOB);
bool sceneHasKeyword(void* scene,std::uint32_t keywordId) noexcept {
    auto* keyword=keywordId?RE::TESForm::GetFormByID(keywordId):nullptr;
    if (!formType(scene,0x7e) || !formType(keyword,keywordType)) return false;
    // BGSScene's keyword interface sits at +20 (vtable 142CEB430). Its slot 1,
    // 575B00, rebases by -20 and looks the scene up in the scene keyword map.
    return function<bool(*)(void*,void*,void*)>(0x575b00)(static_cast<std::uint8_t*>(scene)+0x20,keyword,nullptr);
}
bool extendedScene(void* scene) noexcept {
    return std::any_of(xdiForms.activationKeywords.begin(),xdiForms.activationKeywords.end(),
        [scene](std::uint32_t keyword){return sceneHasKeyword(scene,keyword);});
}
// The alias resolution of the native INFO resolver 2ABF70: TESQuest::GetAliasedRef
// (5C7A20) writes the alias's handle, which the handle table resolves.
RE::NiPointer<RE::TESObjectREFR> aliasRef(void* quest,std::uint32_t alias) {
    std::uint32_t handle{};
    auto* written=function<std::uint32_t*(*)(void*,std::uint32_t*,std::uint32_t)>(0x5c7a20)(quest,&handle,alias);
    return written?resolve(*written):RE::NiPointer<RE::TESObjectREFR>{};
}
// TESTopicInfo::CheckCondition (60DAA0): deleted and said-once state, the
// owning quest's dialogue conditions, then the INFO's own conditions.
bool infoAvailable(void* info,RE::TESObjectREFR* subject,RE::TESObjectREFR* target) noexcept {
    bool unused{};
    return function<bool(*)(void*,bool*,RE::TESObjectREFR*,RE::TESObjectREFR*)>(0x60daa0)(info,&unused,subject,target);
}
bool hasContent(void* info) noexcept {
    void* responses{};void* shared{};
    return formType(info,0x4f) && read(info,0x48,responses) && read(info,0x30,shared) && (responses || shared);
}
struct TopicInfos {
    std::uintptr_t entries{};
    std::uint32_t count{};
};
bool topicInfos(void* topic,TopicInfos& out) noexcept {
    // TESTopic +50 INFO* array (entries may be null), +60 count: TESTopic::Compact 6068A0.
    out={};
    return topic && read(topic,0x50,out.entries) && read(topic,0x60,out.count) &&
        out.count<=0xffff && (!out.count || plausible(out.entries));
}
void* topicInfo(const TopicInfos& infos,std::uint32_t index) noexcept {
    void* info{};
    return index<infos.count && read(infos.entries+index*sizeof(void*),info) && formType(info,0x4f)?info:nullptr;
}
struct ExtendedRow {
    void* info{};
    std::uint32_t slot{},first{},last{}; // npcResponse[slot] INFOs [first,last) answer it
};
// XDI's option list for a player dialogue action: every player INFO with content
// in response topics 0-3 (+20), in slot then array order, each paired with the NPC
// INFOs of npcResponse[slot] (+98) from its own index up to the next player INFO.
// The row index is the XDI option ID.
std::vector<ExtendedRow> extendedRows(void* action) {
    std::vector<ExtendedRow> rows;
    for (std::uint32_t slot=0;slot<4;++slot) {
        void* playerTopic{};void* npcTopic{};TopicInfos player,npc;
        if (!read(action,0x20+slot*8,playerTopic) || !topicInfos(playerTopic,player)) continue;
        if (!read(action,0x98+slot*8,npcTopic) || !topicInfos(npcTopic,npc)) npc={};
        for (std::uint32_t index=0;index<player.count;++index) {
            void* info=topicInfo(player,index);
            if (!hasContent(info)) continue;
            std::uint32_t next=index+1;
            while (next<player.count && !hasContent(topicInfo(player,next))) ++next;
            if (next==player.count && npc.count>player.count) next=npc.count;
            rows.push_back({info,slot,index,next});
        }
    }
    return rows;
}
void* extendedNpcInfo(void* action,const ExtendedRow& row,RE::TESObjectREFR* npc,RE::TESObjectREFR* pc) noexcept {
    void* topic{};TopicInfos infos;
    if (!read(action,0x98+row.slot*8,topic) || !topicInfos(topic,infos)) return nullptr;
    for (auto index=row.first;index<row.last && index<infos.count;++index)
        if (auto* info=topicInfo(infos,index);info && infoAvailable(info,npc,pc)) return info;
    return nullptr;
}
// XDI's rule for an NPC Response action: its response topics 0-3 (+20) flattened
// into option slots, where an info group (form flag 40) takes one slot and its
// children (TESTopicInfo::GetParentInfoGroup, 60BD50) fill it. The first
// available INFO in the chosen option's slot answers; an empty one answers nothing.
void* extendedResponseInfo(void* action,void* scene,std::int32_t option,RE::PlayerCharacter* pc) {
    void* quest{};std::uint32_t alias{};
    if (option<0 || !read(scene,0xa8,quest) || !read(action,8,alias)) return nullptr;
    auto npc=aliasRef(quest,alias);
    RE::TESObjectREFR* subject=npc?npc.get():pc;
    const auto wanted=static_cast<std::size_t>(option);
    std::vector<std::vector<void*>> slots(wanted+1);
    std::vector<std::pair<void*,std::size_t>> groups;
    std::size_t next=0;
    for (std::uint32_t c=0;c<4 && next<=wanted+1;++c) {
        void* topic{};TopicInfos infos;
        if (!read(action,0x20+c*8,topic) || !topicInfos(topic,infos)) continue;
        for (std::uint32_t index=0;index<infos.count && next<=wanted+1;++index) {
            void* info=topicInfo(infos,index);std::uint32_t flags{};
            if (!info || !read(info,0x10,flags)) continue;
            if (flags&0x40) {groups.emplace_back(info,next++);continue;}
            if (void* parent=function<void*(*)(void*)>(0x60bd50)(info)) {
                const auto group=std::find_if(groups.begin(),groups.end(),[parent](const auto& value){return value.first==parent;});
                if (group!=groups.end() && group->second<slots.size()) slots[group->second].push_back(info);
            } else if (next<=wanted) slots[next++].push_back(info);
            else break;
        }
    }
    for (void* info:slots[wanted]) if (infoAvailable(info,subject,pc)) return hasContent(info)?info:nullptr;
    return nullptr;
}
ReadStage extendedChoices(RE::PlayerCharacter* pc,const Scene& scene,const Action& action,std::vector<Choice>& out) {
    auto npc=aliasRef(scene.quest,action.alias);
    RE::TESObjectREFR* target=npc?npc.get():pc;
    const auto rows=extendedRows(action.address);
    for (std::size_t index=0;index<rows.size();++index) {
        // Like the native slots, an INFO whose conditions fail is not offered.
        if (!infoAvailable(rows[index].info,pc,target)) continue;
        Choice row;
        if (const auto stage=choice(rows[index].info,rows[index].slot,scene.quest,row);stage!=ReadStage::Ready) return stage;
        row.extendedIndex=static_cast<std::int32_t>(index);
        out.push_back(std::move(row));
    }
    return ReadStage::Ready;
}
// An extended response is submitted through its INFO's own slot, so every engine
// reader of the player's choice (PlayerCharacter +11AC, copied to the action's
// +E0 by its slot 16, 2AA450) stays in range. XDI's option+5 encoding is not
// used: 2A9570 and 2A9660 index four-entry tables with that value unchecked.
// What the call sites below reach: the native resolver or another plugin's detour.
std::uintptr_t playerInfoCallee{},npcInfoCallee{},playerGreetCallee{};
std::uintptr_t responseTopicCallee{},responseStopCallee{},responseInfoCallee{};
using InfoResolver=void*(*)(void*,void*,RE::TESObjectREFR*,std::uint32_t);
using ResponseResolver=void*(*)(void*,void*);
using Greet=bool(*)(void*,RE::Actor*,void*,void*,bool,bool,bool,bool);
bool armedAction(void* scene,void* action) noexcept {
    std::uint32_t id{},selected{};
    return armed && formId(scene)==armed->sceneId && read(action,0x18,id) && id==armed->actionId &&
        read(action,0xe0,selected) && selected==armed->slot;
}
void* armedPlayerInfo(void* action) {
    const auto rows=extendedRows(action);
    const auto index=static_cast<std::size_t>(armed->index);
    return index<rows.size() && formId(rows[index].info)==armed->playerInfo?rows[index].info:nullptr;
}
// Player dialogue action update, player INFO for the selection (call at 2AB166).
void* playerInfoHook(void* action,void* scene,RE::TESObjectREFR* target,std::uint32_t slot) noexcept {
    try {
        if (armed && formId(scene)==armed->sceneId) {
            if (armedAction(scene,action)) {
                if (auto* info=armedPlayerInfo(action)) return info;
                spdlog::error("XDI response INFO {:08X} (option {}) left scene={:08X}; no response is given",
                    armed->playerInfo,armed->index,armed->sceneId);
                armed.reset();
                return nullptr;
            }
            // A different native selection replaced the extended one. 4 means the
            // action has not copied a selection from the player yet.
            std::uint32_t selected{4};
            if (read(action,0xe0,selected) && selected<4) armed.reset();
        }
    } catch(...) {armed.reset();return nullptr;}
    return reinterpret_cast<InfoResolver>(playerInfoCallee)(action,scene,target,slot);
}
// AIProcess::ProcessGreet for the player's line (call at 2AB3B9). XDI plays no
// player line unless the scene has XDI_AllowPlayerVoice. The skipped line's end
// processing XDI performs is done here: said tracking (60DED0, as RunResult does)
// and its scene link through the engine's TESTopicInfo::StartScene (60DFD0).
bool playerGreetHook(void* process,RE::Actor* speaker,void* topic,void* info,bool a,bool b,bool c,bool d) noexcept {
    if (armed && !armed->voiced && speaker==player() && formId(info)==armed->playerInfo) {
        function<void(*)(void*)>(0x60ded0)(info);
        if (function<void*(*)(void*)>(0x60cf70)(info)) function<void(*)(void*,RE::TESObjectREFR*)>(0x60dfd0)(info,speaker);
        return true;
    }
    return reinterpret_cast<Greet>(playerGreetCallee)(process,speaker,topic,info,a,b,c,d);
}
// Player dialogue action update, NPC answer for the selection (call at 2AB4F5).
void* npcInfoHook(void* action,void* scene,RE::TESObjectREFR* target,std::uint32_t slot) noexcept {
    try {
        if (armedAction(scene,action)) {
            const auto rows=extendedRows(action);
            const auto index=static_cast<std::size_t>(armed->index);
            void* quest{};std::uint32_t alias{};auto* pc=player();
            if (index>=rows.size() || !pc || !read(scene,0xa8,quest) || !read(action,8,alias)) return nullptr;
            auto npc=aliasRef(quest,alias);
            void* answer=extendedNpcInfo(action,rows[index],npc?npc.get():pc,pc);
            // Without a player line the challenge result is not shown when the
            // player's voice timer runs out; XDI runs Actor::UpdateVoiceTimer (DFA7E0).
            if (!armed->voiced && function<std::uint32_t(*)(void*)>(0x60c3b0)(rows[index].info))
                function<void(*)(RE::Actor*,bool)>(0xdfa7e0)(pc,true);
            return answer;
        }
    } catch(...) {return nullptr;}
    return reinterpret_cast<InfoResolver>(npcInfoCallee)(action,scene,target,slot);
}
bool armedResponse(void* scene) noexcept {
    std::uint32_t input{};auto* pc=player();
    return armed && formId(scene)==armed->sceneId && pc && read(pc,0x11ac,input) && input==armed->slot;
}
// NPC Response action: start (2A8CDC, current topic), stop (2A8EB7, the line to
// fade) and update (2A9300, the line to speak) resolve the same answer.
void* responseTopicHook(void* action,void* scene) noexcept {
    try {
        if (armedResponse(scene)) {
            void* topic{};void* info=extendedResponseInfo(action,scene,armed->index,player());
            return info && read(info,0x20,topic)?topic:nullptr;
        }
    } catch(...) {return nullptr;}
    return reinterpret_cast<ResponseResolver>(responseTopicCallee)(action,scene);
}
void* responseStopHook(void* action,void* scene) noexcept {
    try {
        if (armedResponse(scene)) return extendedResponseInfo(action,scene,armed->index,player());
    } catch(...) {return nullptr;}
    return reinterpret_cast<ResponseResolver>(responseStopCallee)(action,scene);
}
void* responseInfoHook(void* action,void* scene) noexcept {
    try {
        if (armedResponse(scene)) return extendedResponseInfo(action,scene,armed->index,player());
    } catch(...) {return nullptr;}
    return reinterpret_cast<ResponseResolver>(responseInfoCallee)(action,scene);
}
void retireExtended(std::uint32_t sceneId) noexcept {
    if (armed && armed->sceneId==sceneId) armed.reset();
}
ReadResult snapshot(RE::PlayerCharacter* pc,RE::TESObjectREFR* actor,const Scene& scene,const Action& action) {
    ReadResult result;
    DialogueSnapshot value;
    value.conversation.actorId=formId(actor); value.conversation.sceneId=scene.id;
    value.conversation.actionId=action.id; value.conversation.phase=scene.phase;
    value.conversation.stage=((scene.flags&4) || hasParkedScene(scene.id)) ? Stage::Suspended : !action.address ? Stage::Speaking :
        action.input==4 && !talking(pc) && !talking(actor) ? Stage::Waiting : Stage::Speaking;
    if (!textCopy(actor->GetDisplayFullName(),value.name)) {result.stage=ReadStage::Speaker;return result;}
    if (!read(actor,0xd0,value.npcPosition) || !read(pc,0xd0,value.playerPosition)) {
        result.stage=ReadStage::Speaker;return result;
    }
    Speech line;
    result.stage=speech(actor,line);
    if (result.stage!=ReadStage::Ready) return result;
    value.speechKey=line.key;
    if (line.response) {
        const char* spoken{};
        // CE8EF0 copies the original response text into this response's first
        // BSFixedString, preserving live localization/text replacement.
        if (!stringValue(line.response,spoken) || !textCopy(spoken,value.spokenText)) {
            result.stage=ReadStage::Text;return result;
        }
    }
    using GetInfo=void*(*)(void*,void*,RE::TESObjectREFR*,std::uint32_t);
    if (action.address && extendedScene(scene.address)) {
        result.stage=extendedChoices(pc,scene,action,value.choices);
        if (result.stage!=ReadStage::Ready) return result;
    } else if (action.address) for (const auto index : {3u,0u,1u,2u}) {
        auto* info=function<GetInfo>(0x2abf70)(action.address,scene.address,actor,index);
        if (!info) continue;
        Choice row;
        result.stage=choice(info,index,scene.quest,row);
        if (result.stage!=ReadStage::Ready) return result;
        value.choices.push_back(std::move(row));
    }
    result.stage=ReadStage::Ready;
    result.snapshot=std::move(value);
    return result;
}
}

bool initialize() noexcept {
    try {
        image=REL::Module::get().base();
        initialized=guard(0x2abf70,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18}) &&
            (gunPoseCallee=RPS::Runtime::HookChain::resolveCall(image+0xce9e3e,image+0xe561e0).callee)!=0 &&
            guard(0xe561e0,{0x48,0x89,0x5c,0x24,0x18,0x48,0x89,0x6c,0x24,0x20}) &&
            guard(0x00ac90,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18}) &&
            guard(0x044c90,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10}) &&
            guard(0xce9b80,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18}) &&
            guard(0xceaf40,{0x48,0x89,0x54,0x24,0x10,0x53,0x48,0x83,0xec,0x60}) &&
            guard(0xceb250,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18}) &&
            guard(0xdd9540,{0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0xd9}) &&
            guard(0x3d6ca0,{0x48,0x89,0x5c,0x24,0x18,0x56,0x48,0x83,0xec,0x40}) &&
            guard(0x60cf70,{0x48,0x89,0x5c,0x24,0x10,0x57,0x48,0x83,0xec,0x30}) &&
            guard(0xdceba0,{0x40,0x55,0x57,0x41,0x54,0x41,0x55,0x41,0x56}) &&
            guard(0xe9cbe0,{0x48,0x8b,0x41,0x10,0x48,0x85,0xc0,0x74,0x08}) &&
            guard(0xe9cc00,{0x48,0x8b,0x41,0x10,0x48,0x85,0xc0,0x74,0x06}) &&
            guard(0x1339220,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10}) &&
            guard(0xcea150,{0x4c,0x8b,0xdc,0x41,0x56,0x48,0x81,0xec,0x80,0,0,0}) &&
            guard(0xf27020,{0x4c,0x8b,0xdc,0x56,0x48,0x83,0xec,0x30}) &&
            guard(0x1bb8e0,{0x40,0x53,0x48,0x83,0xec,0x20}) &&
            guard(0x60c850,{0x48,0x89,0x5c,0x24,0x18,0x57,0x48,0x83,0xec,0x20}) &&
            guard(0x60c3b0,{0x48,0x89,0x5c,0x24,0x10,0x57,0x48,0x83,0xec,0x20}) &&
            guard(0x60c600,{0x48,0x89,0x5c,0x24,0x10,0x57,0x48,0x83,0xec,0x20}) &&
            guard(0x55ff50,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10}) &&
            // XDI framework: alias resolution, INFO conditions, said tracking,
            // scene links, info groups, voice timer, scene keywords.
            guard(0x5c7a20,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10}) &&
            guard(0x60daa0,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18}) &&
            guard(0x60ded0,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57}) &&
            guard(0x60dfb0,{0x48,0x8b,0x01,0xba,0x00,0x00,0x00,0x80,0xc6,0x41,0x43,0x00}) &&
            guard(0x60dfd0,{0x40,0x56,0x57,0x41,0x56,0x48,0x83,0xec,0x20}) &&
            guard(0x60d020,{0x48,0x89,0x5c,0x24,0x10,0x57,0x48,0x83,0xec,0x30}) &&
            guard(0x60d0d0,{0x48,0x89,0x5c,0x24,0x08,0x56,0x48,0x83,0xec,0x40}) &&
            guard(0x60d2c0,{0x40,0x53,0x56,0x57,0x48,0x83,0xec,0x40}) &&
            guard(0x60bd50,{0x48,0x89,0x5c,0x24,0x10,0x57,0x48,0x83,0xec,0x20}) &&
            guard(0xdfa7e0,{0x40,0x56,0x41,0x57,0x48,0x81,0xec,0x88,0,0,0}) &&
            guard(0x575b00,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57}) &&
            guard(0xe7ed70,{0x4c,0x89,0x4c,0x24,0x20,0x53,0x55,0x41,0x55}) &&
            guard(0x2a9570,{0x48,0x89,0x5c,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x57}) &&
            guard(0x2a9660,{0x48,0x89,0x5c,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x57});
        return initialized;
    } catch(...) {return false;}
}
ReadResult current() {
    if (!initialized) return {};
    auto* pc=player(); if (!pc) return {ReadStage::Player,{}};
    auto* menu=manager(); if (!menu) return {ReadStage::Manager,{}};
    auto actor=target(menu); if (!actor || !formType(actor.get(),0x41)) return {ReadStage::Speaker,{}};
    Scene scene;
    if (!readScene(pc->GetCurrentScene(),scene)) return {ReadStage::Scene,{}};
    if (!containsDialogue(scene)) return {ReadStage::Action,{}};
    const auto action=findAction(scene).value_or(Action{.id=UINT32_MAX});
    return snapshot(pc,actor.get(),scene,action);
}
ReadResult inspect(const Identity& identity) {
    if (!initialized) return {};
    auto* pc=player(); if (!pc) return {ReadStage::Player,{}};
    auto* form=RE::TESForm::GetFormByID(identity.actorId);
    if (!formType(form,0x41)) return {ReadStage::Speaker,{}};
    RE::NiPointer<RE::TESObjectREFR> actor(static_cast<RE::Actor*>(form));
    Scene scene;
    if (!readScene(RE::TESForm::GetFormByID(identity.sceneId),scene)) return {ReadStage::Scene,{}};
    if (!containsDialogue(scene)) return {ReadStage::Action,{}};
    const auto action=findAction(scene).value_or(Action{.id=UINT32_MAX});
    if (action.id!=identity.actionId || scene.phase!=identity.phase) return {ReadStage::Action,{}};
    return snapshot(pc,actor.get(),scene,action);
}
bool select(const Identity& identity,std::uint32_t nativeOption,std::uint32_t expectedInfo) {
    // Re-read the authoritative engine context and re-evaluate the choice at
    // dispatch. A retained panel or cached string cannot authorize a response.
    auto latest=current();
    if (!latest.snapshot || latest.snapshot->conversation.stage!=Stage::Waiting) return false;
    const auto& value=*latest.snapshot;
    if (value.conversation.actorId!=identity.actorId || value.conversation.sceneId!=identity.sceneId ||
        value.conversation.actionId!=identity.actionId || value.conversation.phase!=identity.phase) return false;
    const auto row=std::find_if(value.choices.begin(),value.choices.end(),[&](const Choice& choice) {
        return choice.nativeOption==nativeOption && choice.infoId==expectedInfo && choice.enabled;
    });
    if (row==value.choices.end()) return false;
    if (row->extendedIndex>=0) {
        auto* scene=RE::TESForm::GetFormByID(identity.sceneId);
        armed=ExtendedSelection{identity.sceneId,identity.actionId,nativeOption,expectedInfo,row->extendedIndex,
            sceneHasKeyword(scene,xdiForms.allowPlayerVoice)};
        // XDI's menu stores the option ID in every registered result global
        // before it submits the choice; scene and INFO conditions read them.
        for (const auto id:xdiForms.resultGlobals) {
            auto* global=RE::TESForm::GetFormByID(id);
            if (formType(global,globalType)) static_cast<RE::TESGlobal*>(global)->value=static_cast<float>(row->extendedIndex);
        }
    } else armed.reset();
    function<void(*)(RE::PlayerCharacter*,std::uint32_t)>(0xf27020)(player(),nativeOption);
    return true;
}
bool skip(const Identity& identity,std::uint64_t expectedSpeech) {
    if (!expectedSpeech || !matchingCurrent(identity) || hasParkedScene(identity.sceneId)) return false;
    const auto observed=observeCurrent();
    if (!observed || observed->identity!=identity || observed->stage!=Stage::Speaking || observed->speechKey!=expectedSpeech) return false;
    auto* menu=manager();std::uint8_t choosing{};float elapsed{},minimum{};
    if (!read(menu,0x55,choosing) || choosing || !read(menu,0x34,elapsed) ||
        !read(image+0x3743860,minimum) || !std::isfinite(elapsed) || !std::isfinite(minimum) || elapsed<minimum) return false;
    // Vanilla button dispatch CEA480 and DialogueMenu input 12ED517 both
    // enter CEA150 while choices are unavailable. It fades the current line,
    // respects native deferral, and lets the engine run its normal completion.
    // Never stop the scene or set a player response to implement Skip.
    function<void(*)(void*,std::uint32_t)>(0xcea150)(menu,0x71);
    return true;
}
std::optional<Observation> observe(const Identity& identity) {
    if (!initialized) return std::nullopt;
    auto* pc=player();
    auto* actor=static_cast<RE::Actor*>(RE::TESForm::GetFormByID(identity.actorId));
    if (!pc || !formType(actor,0x41) || actor->IsDead(false) || !actor->Get3D()) return std::nullopt;
    Scene scene;
    if (!readScene(RE::TESForm::GetFormByID(identity.sceneId),scene)) return std::nullopt;
    if (!containsDialogue(scene)) return std::nullopt;
    const auto action=findAction(scene).value_or(Action{.id=UINT32_MAX});
    Observation value;
    value.identity={identity.actorId,scene.id,action.id,scene.phase};
    value.stage=((scene.flags&4) || hasParkedScene(scene.id)) ? Stage::Suspended : !action.address ? Stage::Speaking :
        action.input==4 && !talking(pc) && !talking(actor) ? Stage::Waiting : Stage::Speaking;
    if (!read(actor,0xd0,value.npcPosition) || !read(pc,0xd0,value.playerPosition)) return std::nullopt;
    Speech line;
    value.readStage=speech(actor,line);
    value.speechKey=line.key;
    return value;
}
std::optional<Observation> observeCurrent() {
    if (!initialized) return std::nullopt;
    auto* pc=player(); auto* menu=manager();
    if (!pc || !menu) return std::nullopt;
    auto actor=target(menu);
    if (!actor || !formType(actor.get(),0x41)) return std::nullopt;
    return observe({formId(actor.get()),formId(pc->GetCurrentScene())});
}
std::optional<HeadPose> headPose() {
    // PlayerCharacter's VR node block: primary wand +6F0 (verified by RPS UI)
    // and HMD +7E0 (FRIK/ROCK PlayerNodes). Forward is the node's local +Y in
    // world space, the same basis RPS uses for wand aim.
    auto* pc=player();
    void* node{};RE::NiTransform transform{};
    if (!pc || !read(pc,0x7e0,node) || !plausible(reinterpret_cast<std::uintptr_t>(node)) ||
        reinterpret_cast<std::uintptr_t>(node)%alignof(void*) ||
        !read(node,offsetof(RE::NiAVObject,world),transform)) return std::nullopt;
    if (!std::isfinite(transform.scale) || transform.scale<=0 || transform.scale>100) return std::nullopt;
    HeadPose head;
    for (unsigned axis=0;axis<3;++axis) {
        head.position[axis]=transform.translate[axis];
        head.forward[axis]=transform.rotate[1][axis];
        if (!std::isfinite(head.position[axis]) || std::fabs(head.position[axis])>1.e8f || !std::isfinite(head.forward[axis]))
            return std::nullopt;
    }
    const float length=std::hypot(head.forward[0],head.forward[1],head.forward[2]);
    if (length<.01f || length>100) return std::nullopt;
    for (float& component:head.forward) component/=length;
    return head;
}
std::uint32_t gazeCandidate(GazeSweep& sweep,const HeadPose& head,float gazeAngleDegrees,float leaveDistanceMeters) {
    if (!initialized) return 0;
    (void)detachReassertedPause();
    auto* pc=player();
    if (!pc || inCombat(pc)) {sweep.reset();return 0;}
    void* list{}; std::uintptr_t handles{}; std::uint32_t count{};
    if (!read(image+0x5930968,list) || !read(list,0x40,handles) || !read(list,0x50,count) || count>8192) {
        sweep.reset();return 0;
    }
    if (!count) {sweep.finishPass();return sweep.winner();}
    const float reach=activationDistanceMeters(leaveDistanceMeters)*70.f;
    // A fixed amount of discovery per callback; never scan every loaded actor.
    for (unsigned budget=0;budget<4;++budget) {
        if (sweep.cursor>=count) {sweep.finishPass();break;}
        std::uint32_t handle{};
        if (!read(handles+(sweep.cursor++)*sizeof(handle),handle)) {sweep.reset();return 0;}
        auto actor=resolve(handle);
        if (!actor || actor.get()==pc || !formType(actor.get(),0x41) || actor->IsDead(false) || !actor->Get3D()) continue;
        if (inCombat(static_cast<RE::Actor*>(actor.get()))) continue;
        // World-space game units; the 70 units/metre conversion is shared with
        // the engine's physics-space convention, not the user's headset scale.
        const auto delta=actor->GetPosition()-pc->GetPosition();
        const float distance=delta.Length();
        if (!(distance<=reach)) continue;
        const auto feet=actor->GetPosition();
        sweep.consider(formId(actor.get()),distance,angleToNpc(head,{feet.x,feet.y,feet.z},70.f),gazeAngleDegrees);
    }
    return sweep.winner();
}
namespace {
struct Greeting {
    void* info{};
    Scene destination;
};
void* highProcess(RE::Actor* actor) noexcept {
    void* process{};void* high{};
    return read(actor,0x300,process) && read(process,0x10,high) && plausible(reinterpret_cast<std::uintptr_t>(high)) ? process : nullptr;
}
// Native greeting lookup applies the exclusive branch, INFO conditions and
// quest priority. DCEBA0 uses this same requested-greeting mode.
std::optional<Greeting> greeting(RE::Actor* actor,void* process,std::uint32_t actorId,bool log) {
    if (!function<bool(*)(RE::Actor*)>(0xdd9540)(actor)) return std::nullopt;
    Greeting value;
    {
        GreetingMode requested(process);
        value.info=function<void*(*)(RE::Actor*)>(0x3d6ca0)(actor);
    }
    if (!formType(value.info,0x4f)) {
        if (log) spdlog::info("Dialogue gaze start ineligible actor={:08X} stage=greeting",actorId);
        return std::nullopt;
    }
    auto* linked=function<void*(*)(void*)>(0x60cf70)(value.info);
    if (!readSceneDefinition(linked,value.destination) || !containsDialogue(value.destination) ||
        (value.destination.flags&1) || hasParkedScene(value.destination.id)) {
        if (log) spdlog::info("Dialogue gaze start ineligible actor={:08X} info={:08X} linkedScene={:08X} stage=player-dialogue",
            actorId,formId(value.info),formId(linked));
        return std::nullopt;
    }
    return value;
}
}
bool canGreet(std::uint32_t actorId) {
    if (!initialized || entryPending()) return false;
    auto* pc=player(); auto* actor=static_cast<RE::Actor*>(RE::TESForm::GetFormByID(actorId));
    if (!pc || !formType(actor,0x41) || actor->IsDead(false) || !actor->Get3D() || actor->GetCurrentScene() ||
        inCombat(actor) || inCombat(pc) || talking(actor)) return false;
    auto* process=highProcess(actor);
    return process && greeting(actor,process,actorId,false).has_value();
}
BeginResult begin(std::uint32_t actorId) {
    if (!initialized || entryPending() || !presentationReady.load(std::memory_order_acquire)) return BeginResult::Busy;
    auto* pc=player(); auto* actor=static_cast<RE::Actor*>(RE::TESForm::GetFormByID(actorId));
    if (!pc || !formType(actor,0x41) || actor->IsDead(false)) return BeginResult::Ineligible;
    if (!actor->Get3D() || pc->GetCurrentScene() || actor->GetCurrentScene() ||
        inCombat(actor) || inCombat(pc) || talking(pc) || talking(actor)) return BeginResult::Busy;
    auto* menu=manager();std::uint8_t active{};
    if (!menu || !read(menu,0x4c,active) || active) return BeginResult::Busy;
    auto* process=highProcess(actor);
    if (!process) {
        spdlog::info("Dialogue gaze start unavailable actor={:08X} stage=high-process",actorId);return BeginResult::Busy;
    }
    const auto found=greeting(actor,process,actorId,true);
    if (!found) return BeginResult::Ineligible;
    void* info=found->info;const auto& destination=found->destination;
    pendingGreetingInfo=formId(info);
    pendingEntry.store((static_cast<std::uint64_t>(actorId)<<32)|destination.id,std::memory_order_release);
    entryStartedMilliseconds=GetTickCount64();
    spdlog::info("Dialogue greeting startup actor={:08X} info={:08X} scene={:08X}",actorId,formId(info),destination.id);
    // SetDialoguewithPlayer(true) only opens the menu. Native NPC activation
    // (5A16FC/5A1986) and the post-player-greeting path (F2FDFA) call DCEBA0
    // to speak the INFO; its normal response callback starts the linked SCEN.
    // This talk-only path cannot pickpocket or dispatch generic OnActivate.
    const bool accepted=function<bool(*)(RE::Actor*,void*,bool)>(0xdceba0)(actor,info,true);
    if (!accepted) abandonEntry("greeting-rejected");
    return accepted?BeginResult::Started:BeginResult::Ineligible;
}
bool entryPending() noexcept {return pendingEntry.load(std::memory_order_acquire)!=0;}
bool completeEntry(bool providerReady,float leaveDistanceMeters) {
    if (!initialized) return false;
    // Resume/discovery/full-leave must not mistake a speaker-less, DG-parked
    // player pointer for a foreign active exchange. Keep the scene parked and
    // its phase unchanged; clear only the dangling ownership pointer.
    (void)detachReassertedPause();
    auto* pc=player();auto* menu=manager();
    if (!pc || !menu) return false;
    const auto pending=pendingEntry.load(std::memory_order_acquire);
    auto actor=target(menu);
    if (pending) {
        std::uint8_t managerActive{};
        if (!read(menu,0x4c,managerActive)) {abandonEntry("manager-unreadable");return false;}
        if (!managerActive) actor.reset();
        const auto actorId=static_cast<std::uint32_t>(pending>>32),sceneId=static_cast<std::uint32_t>(pending);
        if (!ownsDialogueEntry(actorId,sceneId,formId(actor.get()),formId(pc->GetCurrentScene()))) {
            abandonEntry("native-context-replaced");return false;
        }
        auto* form=RE::TESForm::GetFormByID(actorId);
        const auto distance=distanceMeters(actorId);
        if (!providerReady || !formType(form,0x41) || !distance || *distance>leaveDistanceMeters) {
            abandonEntry(!providerReady?"provider-lost":"actor-left");return false;
        }
        RE::NiPointer<RE::TESObjectREFR> pendingActor(static_cast<RE::Actor*>(form));
        if (pendingActor->GetCurrentScene() && formId(pendingActor->GetCurrentScene())!=sceneId) {
            abandonEntry("actor-scene-replaced");return false;
        }
        if (static_cast<RE::Actor*>(pendingActor.get())->IsDead(false) || inCombat(static_cast<RE::Actor*>(pendingActor.get())) || inCombat(pc)) {
            abandonEntry("actor-unavailable");return false;
        }
        Scene started;
        if (readScene(pendingActor->GetCurrentScene(),started) && started.id==sceneId && containsDialogue(started)) {
            if (!actor) {
                function<void(*)(void*,RE::TESObjectREFR*)>(0xceaf40)(menu,pendingActor.get());
                releaseManagerLayer(menu);
                const std::uint8_t yes=1;(void)write(menu,0x4c,yes);
                actor=pendingActor;
            }
            if (!pc->GetCurrentScene()) pc->SetCurrentScene(static_cast<RE::BGSScene*>(started.address));
        } else if (entryExpired(GetTickCount64()-entryStartedMilliseconds,talking(pendingActor.get()) || talking(pc))) {
            abandonEntry("scene-did-not-start");return false;
        }
    }
    if (!providerReady || !presentationReady.load(std::memory_order_acquire)) return false;
    if (pc->GetCurrentScene()) return true;
    std::uint8_t active{};
    if (!read(menu,0x4c,active) || !active) return false;
    Scene scene;
    if (!actor || !formType(actor.get(),0x41) || static_cast<RE::Actor*>(actor.get())->IsDead(false) ||
        !actor->Get3D() || !readScene(actor->GetCurrentScene(),scene) ||
        !containsDialogue(scene) || hasParkedScene(scene.id)) return false;
    // This is the same actor-scene -> player-scene transfer performed by
    // CEA600 at CEA968 and CEAA22. Proximity is independent of the crosshair,
    // so waiting for its crosshair branch would strand an accepted request.
    // The scene is already running: do not start/reset it or advance its phase.
    pc->SetCurrentScene(static_cast<RE::BGSScene*>(scene.address));
    const bool attached=formId(pc->GetCurrentScene())==scene.id;
    if (attached) spdlog::info("Dialogue entry bound speaker={:08X} scene={:08X} phase={}",formId(actor.get()),scene.id,scene.phase);
    return attached;
}
bool serviceCurrent(const Identity& identity,bool allowInput) {
    if (!matchingCurrent(identity)) return false;
    auto* menu=manager();
    void* layer{};
    if (!read(menu,0x20,layer)) return false;
    if (layer) releaseManagerLayer(menu);
    const auto now=GetTickCount64();float elapsed{};
    if (!read(menu,0x34,elapsed) || !std::isfinite(elapsed)) return false;
    if (presentedScene.load(std::memory_order_acquire)==identity.sceneId && lastServiceMilliseconds) {
        elapsed+=static_cast<float>(std::min<std::uint64_t>(now-lastServiceMilliseconds,100))/1000.f;
        if (!write(menu,0x34,elapsed)) return false;
    }
    lastServiceMilliseconds=now;
    const std::uint8_t yes=1,no=0,allow=allowInput?1:0;
    const float zero=0;
    const bool ready=write(menu,0x4c,yes) && write(menu,0x53,yes) && write(menu,0x54,no) &&
        write(menu,0x55,allow) && write(menu,0x2c,zero);
    if (ready && presentedScene.exchange(identity.sceneId,std::memory_order_acq_rel)!=identity.sceneId) {
        void* remainingLayer{};(void)read(menu,0x20,remainingLayer);
        spdlog::info("Dialogue panel owns scene={:08X} managerInputLayer={} vanillaMenuOpen={}",
            identity.sceneId,remainingLayer!=nullptr,vanillaMenuOpen());
    }
    if (ready) {
        closeVanillaMenu();
        const auto pending=pendingEntry.load(std::memory_order_acquire);
        if (static_cast<std::uint32_t>(pending)==identity.sceneId &&
            static_cast<std::uint32_t>(pending>>32)==identity.actorId) {
            pendingEntry.store(0,std::memory_order_release);pendingGreetingInfo=0;
        }
    }
    return ready;
}
EntryDiagnostic entryDiagnostic() {
    EntryDiagnostic value;value.presentedScene=presentedScene.load(std::memory_order_acquire);
    const auto pending=pendingEntry.load(std::memory_order_acquire);
    value.pendingActor=static_cast<std::uint32_t>(pending>>32);value.pendingScene=static_cast<std::uint32_t>(pending);
    if (!initialized) return value;
    value.vanillaMenuOpen=vanillaMenuOpen();
    auto* pc=player();if (!pc) {value.stage=ReadStage::Player;return value;}
    auto* menu=manager();if (!menu) {value.stage=ReadStage::Manager;return value;}
    void* layer{};std::uint8_t active{};
    (void)read(menu,0x20,layer);(void)read(menu,0x4c,active);
    value.inputLayer=layer!=nullptr;value.managerActive=active!=0;
    auto* scene=pc->GetCurrentScene();value.playerScene=formId(scene);
    auto actor=target(menu);
    if (!actor) {value.stage=ReadStage::Speaker;return value;}
    value.speaker=formId(actor.get());value.speakerScene=formId(actor->GetCurrentScene());
    Scene observed;
    if (!readScene(scene?scene:actor->GetCurrentScene(),observed)) {value.stage=ReadStage::Scene;return value;}
    value.sceneFlags=observed.flags;value.phase=observed.phase;
    value.stage=!scene?ReadStage::Scene:containsDialogue(observed)?ReadStage::Ready:ReadStage::Action;
    return value;
}
void releasePresentation(std::uint32_t sceneId) noexcept {
    // Cleanup of an older scene must not release a newer scene's ownership.
    presentedScene.compare_exchange_strong(sceneId,0,std::memory_order_acq_rel);
}
std::optional<double> distanceMeters(std::uint32_t actorId) {
    auto* pc=player();auto* form=RE::TESForm::GetFormByID(actorId);
    if (!pc || !formType(form,0x41)) return std::nullopt;
    auto* actor=static_cast<RE::Actor*>(form);
    if (!actor->Get3D()) return std::nullopt;
    std::array<float,3> a{},b{};
    if (!read(pc,0xd0,a) || !read(actor,0xd0,b)) return std::nullopt;
    for (unsigned axis=0;axis<3;++axis) if (!std::isfinite(a[axis]) || !std::isfinite(b[axis])) return std::nullopt;
    return std::hypot(static_cast<double>(a[0])-b[0],static_cast<double>(a[1])-b[1],static_cast<double>(a[2])-b[2])/70.0;
}
std::uint32_t currentSceneId() noexcept {auto* pc=player();return pc?formId(pc->GetCurrentScene()):0;}

bool installHooks() noexcept {
    try {
        if (!initialized) return false;
        static constexpr std::uint8_t managerPrefix[]{0x40,0x55,0x53,0x41,0x54};
        static constexpr std::uint8_t showPrefix[]{0x48,0x89,0x5c,0x24,0x08};
        static constexpr std::uint8_t facePrefix[]{0x40,0x53,0x55,0x57,0x48,0x81,0xec,0x80,0,0,0};
        static constexpr std::uint8_t activePrefix[]{0x40,0x53,0x48,0x83,0xec,0x40};
        static constexpr std::uint8_t updatePrefix[]{0x4c,0x8b,0xdc,0x57,0x48,0x81,0xec,0xd0,0,0,0};
        std::array hooks{
            Hook{0xcea600,managerPrefix,reinterpret_cast<std::uintptr_t>(&managerUpdateHook)},
            Hook{0x1339150,showPrefix,reinterpret_cast<std::uintptr_t>(&showMenuHook)},
            Hook{0xf0cb20,facePrefix,reinterpret_cast<std::uintptr_t>(&faceTargetHook)},
            Hook{0x578590,activePrefix,reinterpret_cast<std::uintptr_t>(&sceneActiveHook)},
            Hook{0x577cd0,updatePrefix,reinterpret_cast<std::uintptr_t>(&sceneUpdateHook)},
        };
        for (auto& hook:hooks) if (!prepareHook(hook)) {
            spdlog::error("DG hook boundary rejected at RVA {:X}; no hooks installed",hook.rva);
            return false;
        }
        // XDI response resolution: calls inside the player dialogue action's update
        // (vtable 142CA0788 slot 21, 2AAD60) and the NPC Response action's start,
        // stop and update (vtable 142CEB6C8 slots 18, 19, 21).
        struct CallSite {
            std::uintptr_t site,callee,replacement;
            std::uintptr_t* continuation;
        };
        const std::array calls{
            CallSite{0x2ab166,0x2abf70,reinterpret_cast<std::uintptr_t>(&playerInfoHook),&playerInfoCallee},
            CallSite{0x2ab3b9,0xe7ed70,reinterpret_cast<std::uintptr_t>(&playerGreetHook),&playerGreetCallee},
            CallSite{0x2ab4f5,0x2abf70,reinterpret_cast<std::uintptr_t>(&npcInfoHook),&npcInfoCallee},
            CallSite{0x2a8cdc,0x2a9570,reinterpret_cast<std::uintptr_t>(&responseTopicHook),&responseTopicCallee},
            CallSite{0x2a8eb7,0x2a9660,reinterpret_cast<std::uintptr_t>(&responseStopHook),&responseStopCallee},
            CallSite{0x2a9300,0x2a9660,reinterpret_cast<std::uintptr_t>(&responseInfoHook),&responseInfoCallee},
        };
        for (const auto& call:calls) {
            const auto resolved=RPS::Runtime::HookChain::resolveCall(image+call.site,image+call.callee);
            if (!resolved) {
                spdlog::error("DG call boundary rejected at RVA {:X}; no hooks installed",call.site);
                return false;
            }
            if (resolved.foreign()) spdlog::info("DG call hook at RVA {:X} chains behind {}",call.site,resolved.owner);
            *call.continuation=resolved.callee;
        }
        originalManagerUpdate=reinterpret_cast<ManagerUpdate>(hooks[0].continuation);
        originalShowMenu=reinterpret_cast<ShowMenu>(hooks[1].continuation);
        originalFaceTarget=reinterpret_cast<FaceTarget>(hooks[2].continuation);
        originalSceneActive=reinterpret_cast<SceneActive>(hooks[3].continuation);
        originalSceneUpdate=reinterpret_cast<SceneUpdate>(hooks[4].continuation);
        for (const auto& hook:hooks) F4SE::GetTrampoline().write_branch<5>(image+hook.rva,hook.replacement);
        F4SE::GetTrampoline().write_call<5>(image+0xce9e3e,reinterpret_cast<std::uintptr_t>(&dialogueGunPoseHook));
        for (const auto& call:calls) F4SE::GetTrampoline().write_call<5>(image+call.site,call.replacement);
        spdlog::info("DG guarded dialogue hooks installed");
        return true;
    } catch(...) {return false;}
}
void setPresentationReady(bool ready) noexcept {
    presentationReady.store(ready,std::memory_order_release);
    if (!ready) presentedScene.store(0,std::memory_order_release);
}
void setOwnedPause(std::uint32_t sceneId,bool paused) noexcept {
    if (!sceneId) return;
    for (auto& slot:parkedScenes) if (slot.load()==sceneId) {
        if (!paused) slot=0;
        return;
    }
    if (!paused) return;
    for (auto& slot:parkedScenes) {
        std::uint32_t empty=0;
        if (slot.compare_exchange_strong(empty,sceneId)) {
            return;
        }
    }
}
void resetOwnedPauses() noexcept {
    armed.reset();
    nextDetachLogMilliseconds=0;
    lastServiceMilliseconds=0;
    pendingEntry.store(0,std::memory_order_release);pendingGreetingInfo=0;menuCloseQueued=false;
    presentedScene.store(0,std::memory_order_release);
    for (auto& slot:parkedScenes) {
        slot=0;
    }
    for (auto& queued:stopRequests) queued=0;
}
std::uint32_t takeStopRequest() noexcept {
    for (auto& queued:stopRequests) if (const auto id=queued.exchange(0)) return id;
    return 0;
}
bool suspend(const Identity& identity) {
    if (!matchingCurrent(identity)) return false;
    const auto state=inspect(identity);
    if (!state.snapshot || (state.snapshot->conversation.stage!=Stage::Waiting &&
        state.snapshot->conversation.stage!=Stage::Suspended)) return false;
    setOwnedPause(identity.sceneId,true);
    if (!hasParkedScene(identity.sceneId)) return false;
    auto* pc=player(); auto* menu=manager();
    clearManagerInput(menu);
    function<void(*)(void*,RE::TESObjectREFR*)>(0xceaf40)(menu,nullptr);
    pc->SetCurrentScene(nullptr);
    if (!pc->GetCurrentScene()) {releasePresentation(identity.sceneId);return true;}
    // A failed detach must not leave a live native scene parked indefinitely.
    setOwnedPause(identity.sceneId,false);
    spdlog::error("Dialogue detach failed scene={:08X}",identity.sceneId);
    return false;
}
static bool bindContext(const Identity& identity,bool requireUnpaused) {
    // Repeat the ownership check at dispatch: a native update may have
    // reasserted a parked pointer since the beginning of this input callback.
    (void)detachReassertedPause();
    auto* pc=player(); auto* menu=manager();
    if (!pc || !menu || pc->GetCurrentScene()) return false;
    auto* scene=RE::TESForm::GetFormByID(identity.sceneId);
    std::uint32_t nativeFlags{};
    if (!formType(scene,0x7e) || !read(scene,0x28,nativeFlags) ||
        (requireUnpaused && (nativeFlags&4))) return false;
    auto state=inspect(identity);
    if (!state.snapshot) return false;
    auto* actor=static_cast<RE::Actor*>(RE::TESForm::GetFormByID(identity.actorId));
    if (!formType(actor,0x41)) return false;
    pc->SetCurrentScene(reinterpret_cast<RE::BGSScene*>(scene));
    function<void(*)(void*,RE::TESObjectREFR*)>(0xceaf40)(menu,actor);
    releaseManagerLayer(menu);
    const std::uint8_t yes=1,no=0;
    if (write(menu,0x4c,yes) && write(menu,0x53,yes) && write(menu,0x54,no) && write(menu,0x55,yes) &&
        matchingCurrent(identity)) {
        setOwnedPause(identity.sceneId,false);
        return true;
    }
    // Keep the scene parked until every native ownership check has succeeded.
    clearManagerInput(menu);
    function<void(*)(void*,RE::TESObjectREFR*)>(0xceaf40)(menu,nullptr);
    if (formId(pc->GetCurrentScene())==identity.sceneId) pc->SetCurrentScene(nullptr);
    spdlog::error("Dialogue resume failed scene={:08X}; retained suspended session",identity.sceneId);
    return false;
}
bool resume(const Identity& identity) {
    if (entryPending()) return false;
    if (!bindContext(identity,true)) return false;
    presentedScene.store(identity.sceneId,std::memory_order_release);return true;
}
bool leave(const Identity& identity) {
    if (!matchingCurrent(identity)) {
        // A radius exit must also work for a retained scene paused by a script.
        // Bind its own native context without clearing that script's pause bit.
        if (!hasParkedScene(identity.sceneId) || !bindContext(identity,false)) return false;
    }
    auto* pc=player(); auto* menu=manager();
    auto actor=target(menu); auto* scene=pc->GetCurrentScene();
    if (!actor || !scene) return false;
    setOwnedPause(identity.sceneId,false);
    retireExtended(identity.sceneId);
    function<void(*)(void*,RE::TESObjectREFR*,RE::BGSScene*,bool)>(0xceb250)(menu,actor.get(),scene,true);
    if (formId(pc->GetCurrentScene())==identity.sceneId) pc->SetCurrentScene(nullptr);
    releasePresentation(identity.sceneId);
    const auto pending=pendingEntry.load(std::memory_order_acquire);
    if (static_cast<std::uint32_t>(pending)==identity.sceneId &&
        static_cast<std::uint32_t>(pending>>32)==identity.actorId) {
        pendingEntry.store(0,std::memory_order_release);pendingGreetingInfo=0;
    }
    return true;
}
bool completeStop(const Identity& identity) {
    auto* pc=player();
    auto* scene=RE::TESForm::GetFormByID(identity.sceneId);
    if (!pc || !originalSceneActive) return false;
    retireExtended(identity.sceneId);
    if (!scene) {setOwnedPause(identity.sceneId,false);releasePresentation(identity.sceneId);return true;}
    if (!formType(scene,0x7e)) return false;
    if (pc->GetCurrentScene() && formId(pc->GetCurrentScene())!=identity.sceneId) return false;
    std::uint32_t flags{};
    if (!read(scene,0x28,flags)) return false;
    if (!(flags&1)) {setOwnedPause(identity.sceneId,false);releasePresentation(identity.sceneId);return true;}
    if (!pc->GetCurrentScene()) pc->SetCurrentScene(reinterpret_cast<RE::BGSScene*>(scene));
    // Action cleanup consults the shared speaker as well as the player scene.
    // Bind the stopped scene's own actor before running its native cleanup.
    auto* menu=manager();auto* actor=RE::TESForm::GetFormByID(identity.actorId);
    if (menu && formType(actor,0x41)) {
        function<void(*)(void*,RE::TESObjectREFR*)>(0xceaf40)(menu,static_cast<RE::TESObjectREFR*>(actor));
        releaseManagerLayer(menu);
    }
    setOwnedPause(identity.sceneId,false);
    originalSceneActive(scene,false);
    if (formId(pc->GetCurrentScene())==identity.sceneId) pc->SetCurrentScene(nullptr);
    if (menu) {
        clearManagerInput(menu);
        function<void(*)(void*,RE::TESObjectREFR*)>(0xceaf40)(menu,nullptr);
    }
    releasePresentation(identity.sceneId);
    return true;
}
void setXdiForms(XdiForms forms) {
    xdiForms=std::move(forms);
}
SceneLink sceneLink(void* info) noexcept {
    if (!initialized || !formType(info,0x4f)) return {};
    // TESTopicInfo::GetScene (60CF70) and its phase reader (60D020) take the
    // engine's INFO -> scene table read lock (5A3CB90).
    SceneLink link;
    link.scene=function<void*(*)(void*)>(0x60cf70)(info);
    if (link.scene) link.phase=function<std::uint32_t(*)(void*)>(0x60d020)(info);
    return link;
}
bool setSceneLink(void* info,void* scene,std::uint32_t phase) noexcept {
    if (!initialized || !formType(info,0x4f) || (scene && !formType(scene,0x7e))) return false;
    // Both writers take that table's write lock: 60D2C0 stores scene and phase,
    // 60D0D0 with no scene removes the INFO's entry.
    if (scene) function<void(*)(void*,void*,void*,std::uint32_t)>(0x60d2c0)(info,scene,nullptr,phase);
    else function<void(*)(void*,void*)>(0x60d0d0)(info,nullptr);
    return true;
}
bool resetSaid(void* info) noexcept {
    if (!initialized || !formType(info,0x4f)) return false;
    // TESTopicInfo::ResetSaidOnceFlags: said-once byte +43 and its change flag.
    function<void(*)(void*)>(0x60dfb0)(info);
    return true;
}
}
