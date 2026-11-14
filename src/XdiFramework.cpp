#include "PCH.h"
#include "XdiFramework.h"
#include "NativeDialogue.h"

namespace dg::xdi {
namespace {
constexpr std::string_view masterFile{"XDI.esm"};
constexpr std::uint32_t activationKeywordLocal=0x800,resultGlobalLocal=0x801,allowPlayerVoiceLocal=0x802;
// The version code XDI 1.3.5 VR reports (its F4SE plugin version); scripts gate on it.
constexpr std::int32_t versionCode=19;

std::uint32_t lookup(RE::TESDataHandler* data,std::string_view plugin,std::uint32_t local,RE::ENUM_FORM_ID type) {
    auto* form=data->LookupForm(local,plugin);
    return form && form->GetFormType()==type?form->GetFormID():0;
}
void addUnique(std::vector<std::uint32_t>& list,std::uint32_t id) {
    if (id && std::find(list.begin(),list.end(),id)==list.end()) list.push_back(id);
}
std::string iniValue(const std::filesystem::path& file,const char* key) {
    std::array<char,MAX_PATH> buffer{};
    GetPrivateProfileStringA("XDI",key,"",buffer.data(),static_cast<DWORD>(buffer.size()),file.string().c_str());
    return buffer.data();
}
std::optional<std::uint32_t> hexValue(const std::string& text) {
    if (text.empty()) return std::nullopt;
    char* end{};
    const auto value=std::strtoul(text.c_str(),&end,16);
    return end && *end=='\0' && value?std::optional<std::uint32_t>(static_cast<std::uint32_t>(value)):std::nullopt;
}

// Papyrus parameter types for forms CommonLibF4 only declares: the binder needs
// a TESForm-derived type with the form's FORM_ID. Never constructed.
struct TopicInfoForm final : RE::TESForm {
    static constexpr auto FORM_ID{RE::ENUM_FORM_ID::kINFO};
};
struct SceneForm final : RE::TESForm {
    static constexpr auto FORM_ID{RE::ENUM_FORM_ID::kSCEN};
};
using SceneLinkStruct=RE::BSScript::structure_wrapper<"XDI","SceneLink">;

std::int32_t getVersionCode(std::monostate) {
    return versionCode;
}
// Papyrus threads: the native scene-link calls take the engine table's own lock.
std::optional<SceneLinkStruct> getSceneLink(std::monostate,TopicInfoForm* info) {
    const auto link=native::sceneLink(info);
    if (!link.scene) return std::nullopt;
    SceneLinkStruct result;
    result.insert("targetScene",static_cast<SceneForm*>(static_cast<RE::TESForm*>(link.scene)));
    result.insert("phase",static_cast<std::int32_t>(link.phase));
    return result;
}
void setSceneLink(std::monostate,TopicInfoForm* info,SceneForm* scene,std::int32_t phase) {
    if (!native::setSceneLink(info,scene,static_cast<std::uint32_t>(std::max(phase,0))))
        spdlog::warn("XDI.SetSceneLink ignored: INFO {:08X} scene {:08X}",info?info->GetFormID():0,scene?scene->GetFormID():0);
}
// The said-once state is read by dialogue on the game thread: change it there.
void resetSaid(std::monostate,TopicInfoForm* info) {
    if (!info) return;
    const auto id=info->GetFormID();
    F4SE::GetTaskInterface()->AddTask([id]() {
        if (!native::resetSaid(RE::TESForm::GetFormByID(id))) spdlog::warn("XDI.ResetSaid ignored: INFO {:08X}",id);
    });
}
}

void loadForms() {
    native::XdiForms forms;
    auto* data=RE::TESDataHandler::GetSingleton();
    if (!data) {
        spdlog::error("XDI framework unavailable: no data handler");
        native::setXdiForms({});
        return;
    }
    addUnique(forms.activationKeywords,lookup(data,masterFile,activationKeywordLocal,RE::ENUM_FORM_ID::kKYWD));
    addUnique(forms.resultGlobals,lookup(data,masterFile,resultGlobalLocal,RE::ENUM_FORM_ID::kGLOB));
    forms.allowPlayerVoice=lookup(data,masterFile,allowPlayerVoiceLocal,RE::ENUM_FORM_ID::kKYWD);
    const bool master=!forms.activationKeywords.empty();
    // Mods register their own keyword and result global in Data/XDI/<name>.ini:
    // [XDI] Plugin=<file> ActivationKeyword=<local hex ID> ResultGlobal=<local hex ID>.
    std::size_t registrations=0;
    std::error_code error;
    const std::filesystem::path folder{"Data/XDI"};
    if (std::filesystem::is_directory(folder,error)) {
        for (const auto& entry:std::filesystem::directory_iterator(folder,error)) {
            if (!entry.is_regular_file(error) || entry.path().extension()!=".ini") continue;
            const auto file=std::filesystem::absolute(entry.path(),error);
            const auto plugin=iniValue(file,"Plugin");
            if (plugin.empty()) continue;
            const auto keyword=hexValue(iniValue(file,"ActivationKeyword"));
            const auto result=hexValue(iniValue(file,"ResultGlobal"));
            const auto keywordId=keyword?lookup(data,plugin,*keyword,RE::ENUM_FORM_ID::kKYWD):0;
            const auto resultId=result?lookup(data,plugin,*result,RE::ENUM_FORM_ID::kGLOB):0;
            if ((keyword && !keywordId) || (result && !resultId))
                spdlog::warn("XDI registration {} names forms {} does not provide (keyword {:X}, result {:X})",
                    entry.path().filename().string(),plugin,keyword.value_or(0),result.value_or(0));
            addUnique(forms.activationKeywords,keywordId);
            addUnique(forms.resultGlobals,resultId);
            if (keywordId || resultId) ++registrations;
        }
    }
    spdlog::info("XDI framework: {} activation keywords, {} result globals; XDI.esm {}, {} Data/XDI registrations",
        forms.activationKeywords.size(),forms.resultGlobals.size(),master?"loaded":"not loaded",registrations);
    native::setXdiForms(std::move(forms));
}

bool bindPapyrus(RE::BSScript::IVirtualMachine* vm) {
    if (!vm) return false;
    vm->BindNativeMethod("XDI","GetVersionCode",getVersionCode,true);
    vm->BindNativeMethod("XDI","GetSceneLink",getSceneLink,false);
    vm->BindNativeMethod("XDI","SetSceneLink",setSceneLink,false);
    vm->BindNativeMethod("XDI","ResetSaid",resetSaid,false);
    spdlog::info("XDI Papyrus functions bound");
    return true;
}
}
