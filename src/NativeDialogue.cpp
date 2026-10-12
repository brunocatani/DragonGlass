#include "PCH.h"
#include "NativeDialogue.h"
#include "NativeMemory.h"

namespace dg::native {
namespace {
bool initialized{};
std::uintptr_t image{};
std::atomic_bool presentationReady{};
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
bool guard(std::uintptr_t rva,std::initializer_list<std::uint8_t> expected) {
    std::array<std::uint8_t,32> bytes{};
    if (expected.size()>bytes.size() || !copy(reinterpret_cast<void*>(image+rva),bytes.data(),expected.size()) ||
        !std::equal(expected.begin(),expected.end(),bytes.begin())) {
        spdlog::error("DG native boundary rejected at RVA {:X}",rva); return false;
    }
    return true;
}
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
struct Scene {
    void* address{};
    void* quest{};
    std::uint32_t id{},flags{};
    std::int32_t phase{-1};
    std::uintptr_t actions{};
    std::uint32_t count{};
    std::uint32_t phaseCount{};
};
bool readScene(void* address,Scene& scene) noexcept {
    scene.address=address; scene.id=formId(address);
    return scene.id && formType(address,0x7e) && read(address,0x28,scene.flags) &&
        read(address,0xcc,scene.phase) && read(address,0x90,scene.actions) &&
        read(address,0xa0,scene.count) && read(address,0xa8,scene.quest) &&
        read(address,0x40,scene.phaseCount) && scene.phase>=0 &&
        static_cast<std::uint32_t>(scene.phase)<scene.phaseCount && (scene.flags&1) && !(scene.flags&0x100000) &&
        scene.count<=4096 && (scene.count==0 || plausible(scene.actions)) &&
        plausible(reinterpret_cast<std::uintptr_t>(scene.quest));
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
    return actor && readScene(actor->GetCurrentScene(),scene) && containsDialogue(scene) && !hasParkedScene(scene.id);
}
void managerUpdateHook(void* value) noexcept {
    // This singleton's native update follows the crosshair and can skip phases
    // when looking away. The replacement session manager owns that decision.
    if (!managedContext()) originalManagerUpdate(value);
}
void showMenuHook() noexcept {
    if (!managedContext()) originalShowMenu();
}
void faceTargetHook(RE::PlayerCharacter* pc,RE::TESObjectREFR* actor,bool forced) noexcept {
    if (!managedContext()) originalFaceTarget(pc,actor,forced);
}
bool dialogueGunPoseHook(RE::Actor* actor,std::uint32_t requestedPose) noexcept {
    // Only CE9CA0's entry call is intercepted. E561E0 dispatches a gun-pose
    // action; ordinary weapon input and other callers retain that function.
    if (actor==player() && managedContext()) return true;
    return function<bool(*)(RE::Actor*,std::uint32_t)>(0xe561e0)(actor,requestedPose);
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
    std::array<std::uint8_t,32> observed{};
    if (!copy(reinterpret_cast<void*>(image+hook.rva),observed.data(),hook.prefix.size()) ||
        !std::equal(hook.prefix.begin(),hook.prefix.end(),observed.begin())) return nullptr;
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
void clearManagerInput(void* menu) noexcept {
    releaseManagerLayer(menu);
    const std::uint8_t no=0;
    (void)write(menu,0x53,no);(void)write(menu,0x55,no);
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
    if (line.response) {
        const char* spoken{};
        // CE8EF0 copies the original response text into this response's first
        // BSFixedString, preserving live localization/text replacement.
        if (!stringValue(line.response,spoken) || !textCopy(spoken,value.spokenText)) {
            result.stage=ReadStage::Text;return result;
        }
    }
    using GetInfo=void*(*)(void*,void*,RE::TESObjectREFR*,std::uint32_t);
    if (action.address) for (const auto index : {3u,0u,1u,2u}) {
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
            guard(0xce9e3e,{0xe8,0x9d,0xc3,0x16,0x00}) &&
            guard(0xe561e0,{0x48,0x89,0x5c,0x24,0x18,0x48,0x89,0x6c,0x24,0x20}) &&
            guard(0x00ac90,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18}) &&
            guard(0x044c90,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10}) &&
            guard(0xce9b80,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18}) &&
            guard(0xceaf40,{0x48,0x89,0x54,0x24,0x10,0x53,0x48,0x83,0xec,0x60}) &&
            guard(0xceb250,{0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18}) &&
            guard(0xf27020,{0x4c,0x8b,0xdc,0x56,0x48,0x83,0xec,0x30}) &&
            guard(0x1bb8e0,{0x40,0x53,0x48,0x83,0xec,0x20}) &&
            guard(0x60c850,{0x48,0x89,0x5c,0x24,0x18,0x57,0x48,0x83,0xec,0x20}) &&
            guard(0x60c3b0,{0x48,0x89,0x5c,0x24,0x10,0x57,0x48,0x83,0xec,0x20}) &&
            guard(0x60c600,{0x48,0x89,0x5c,0x24,0x10,0x57,0x48,0x83,0xec,0x20}) &&
            guard(0x55ff50,{0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10});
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
    function<void(*)(RE::PlayerCharacter*,std::uint32_t)>(0xf27020)(player(),nativeOption);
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
std::optional<std::uint32_t> nearbyCandidate(std::size_t& cursor) {
    if (!initialized) return std::nullopt;
    auto* pc=player();
    if (!pc || pc->GetCurrentScene() || inCombat(pc)) return std::nullopt;
    void* list{}; std::uintptr_t handles{}; std::uint32_t count{};
    if (!read(image+0x5930968,list) || !read(list,0x40,handles) || !read(list,0x50,count) || count>8192)
        return std::nullopt;
    if (!count) {cursor=0;return std::nullopt;}
    // A fixed amount of discovery per callback; never scan every loaded actor.
    for (unsigned budget=0;budget<4 && budget<count;++budget) {
        cursor%=count;
        std::uint32_t handle{};
        if (!read(handles+(cursor++)*sizeof(handle),handle)) return std::nullopt;
        auto actor=resolve(handle);
        if (!actor || actor.get()==pc || !formType(actor.get(),0x41) || actor->IsDead(false) || !actor->Get3D()) continue;
        if (inCombat(static_cast<RE::Actor*>(actor.get()))) continue;
        const auto delta=actor->GetPosition()-pc->GetPosition();
        // World-space game units; the 70 units/metre conversion is shared with
        // the engine's physics-space convention, not the user's headset scale.
        if (delta.Length()<=210.f) return formId(actor.get());
    }
    return std::nullopt;
}
bool begin(std::uint32_t actorId) {
    if (!initialized) return false;
    auto* pc=player(); auto* actor=static_cast<RE::Actor*>(RE::TESForm::GetFormByID(actorId));
    if (!pc || pc->GetCurrentScene() || !formType(actor,0x41) || actor->IsDead(false) || !actor->Get3D() ||
        inCombat(actor) || inCombat(pc)) return false;
    // Use the dialogue-specific virtual function, not general ActivateRef:
    // proximity must not pickpocket, open a container, or run activation scripts.
    return actor->SetDialoguewithPlayer(true,false,nullptr);
}
bool serviceCurrent(const Identity& identity,bool allowInput) {
    if (!matchingCurrent(identity)) return false;
    auto* menu=manager();
    void* layer{};
    if (!read(menu,0x20,layer)) return false;
    if (layer) releaseManagerLayer(menu);
    const std::uint8_t yes=1,no=0,allow=allowInput?1:0;
    const float zero=0;
    return write(menu,0x4c,yes) && write(menu,0x53,yes) && write(menu,0x54,no) &&
        write(menu,0x55,allow) && write(menu,0x2c,zero);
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
        originalManagerUpdate=reinterpret_cast<ManagerUpdate>(hooks[0].continuation);
        originalShowMenu=reinterpret_cast<ShowMenu>(hooks[1].continuation);
        originalFaceTarget=reinterpret_cast<FaceTarget>(hooks[2].continuation);
        originalSceneActive=reinterpret_cast<SceneActive>(hooks[3].continuation);
        originalSceneUpdate=reinterpret_cast<SceneUpdate>(hooks[4].continuation);
        for (const auto& hook:hooks) F4SE::GetTrampoline().write_branch<5>(image+hook.rva,hook.replacement);
        F4SE::GetTrampoline().write_call<5>(image+0xce9e3e,reinterpret_cast<std::uintptr_t>(&dialogueGunPoseHook));
        spdlog::info("DG guarded dialogue hooks installed");
        return true;
    } catch(...) {return false;}
}
void setPresentationReady(bool ready) noexcept {presentationReady.store(ready,std::memory_order_release);}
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
    if (!pc->GetCurrentScene()) return true;
    // A failed detach must not leave a live native scene parked indefinitely.
    setOwnedPause(identity.sceneId,false);
    spdlog::error("Dialogue detach failed scene={:08X}",identity.sceneId);
    return false;
}
static bool bindContext(const Identity& identity,bool requireUnpaused) {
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
bool resume(const Identity& identity) {return bindContext(identity,true);}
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
    function<void(*)(void*,RE::TESObjectREFR*,RE::BGSScene*,bool)>(0xceb250)(menu,actor.get(),scene,true);
    if (formId(pc->GetCurrentScene())==identity.sceneId) pc->SetCurrentScene(nullptr);
    return true;
}
bool completeStop(const Identity& identity) {
    auto* pc=player();
    auto* scene=RE::TESForm::GetFormByID(identity.sceneId);
    if (!pc || !originalSceneActive) return false;
    if (!scene) {setOwnedPause(identity.sceneId,false);return true;}
    if (!formType(scene,0x7e)) return false;
    if (pc->GetCurrentScene() && formId(pc->GetCurrentScene())!=identity.sceneId) return false;
    std::uint32_t flags{};
    if (!read(scene,0x28,flags)) return false;
    if (!(flags&1)) {setOwnedPause(identity.sceneId,false);return true;}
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
    return true;
}
}
