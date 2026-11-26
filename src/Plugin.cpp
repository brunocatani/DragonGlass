#include "PCH.h"
#include "Runtime.h"
#include "NativeDialogue.h"
#include "DialogueStyle.h"
#include "ModsConfigClient.h"
#include "PanelSettings.h"
#include "XdiFramework.h"
#include <ShlObj.h>
#include <spdlog/async.h>
#include <spdlog/sinks/rotating_file_sink.h>

namespace {
// Logging has one bounded worker owned by this plugin's process-lifetime
// logger. Game/input/render callbacks enqueue only; they never perform file I/O.
std::shared_ptr<spdlog::details::thread_pool> loggingPool;
bool initializeLog() {
    PWSTR known{};
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents,0,nullptr,&known))) return false;
    const auto directory=std::filesystem::path(known)/"My Games"/"Fallout4VR"/"F4SE";
    CoTaskMemFree(known);
    std::filesystem::create_directories(directory);
    auto sink=std::make_shared<spdlog::sinks::rotating_file_sink_mt>((directory/"DragonGlass.log").string(),4*1024*1024,2,true);
    loggingPool=std::make_shared<spdlog::details::thread_pool>(2048,1);
    auto logger=std::make_shared<spdlog::async_logger>("DragonGlass",std::move(sink),loggingPool,
        spdlog::async_overflow_policy::overrun_oldest);
    logger->set_pattern("%Y-%m-%d %H:%M:%S.%e [%l] [%t] %v");
    logger->set_level(spdlog::level::info);logger->flush_on(spdlog::level::info);
    spdlog::set_default_logger(std::move(logger));
    return true;
}
void F4SEAPI save(const F4SE::SerializationInterface* stream) noexcept {
    try {dg::save(stream);} catch(...) {spdlog::error("Dialogue session serialization failed");}
}
void F4SEAPI load(const F4SE::SerializationInterface* stream) noexcept {
    try {dg::load(stream);} catch(...) {spdlog::error("Dialogue session restoration failed");}
}
void F4SEAPI revert(const F4SE::SerializationInterface*) noexcept {dg::beginLoad();}
void onMessage(F4SE::MessagingInterface::Message* message) noexcept {
    try {
        if (!message) return;
        switch (message->type) {
        case F4SE::MessagingInterface::kPostLoad: dg::mods_config_client::connect(); break;
        case F4SE::MessagingInterface::kPreLoadGame: dg::beginLoad(); break;
        case F4SE::MessagingInterface::kPostLoadGame: dg::finishLoad(message->data!=nullptr); break;
        case F4SE::MessagingInterface::kNewGame: dg::beginLoad();dg::finishLoad(true);break;
        case F4SE::MessagingInterface::kPreSaveGame: dg::beforeSave();break;
        case F4SE::MessagingInterface::kPostSaveGame: dg::afterSave();break;
        case F4SE::MessagingInterface::kGameDataReady:
            try {
                PWSTR known{};
                if (FAILED(SHGetKnownFolderPath(FOLDERID_Documents,0,nullptr,&known)))
                    throw std::runtime_error("Documents known folder unavailable");
                const std::unique_ptr<wchar_t,decltype(&CoTaskMemFree)> owned(known,&CoTaskMemFree);
                const auto directory=std::filesystem::path(owned.get())/"My Games"/"Fallout4VR"/"Mods_Config"/"DragonGlass";
                const auto path=directory/"DragonGlass.toml";
                const auto settings=dg::loadPanelSettings(path);
                dg::configurePanel(settings);
                spdlog::info("Dialogue settings loaded from {}; leave radius={}m",path.string(),settings.leaveDistanceMeters);
            } catch (const std::exception& error) {
                spdlog::error("Panel settings unavailable; using defaults: {}",error.what());
            }
            dg::xdi::loadForms();
            if (dg::startRuntime()) spdlog::info("Dialogue UI registered; waiting for the loaded gameplay session");
            else spdlog::error("Dialogue requires RPS UI Framework with FocusedPanel API 1.0");
            break;
        default:break;
        }
    } catch(const std::exception& error) {spdlog::error("Dialogue messaging failed: {}",error.what());}
    catch(...) {spdlog::error("Dialogue messaging failed");}
}
}
extern "C" __declspec(dllexport) bool F4SEAPI F4SEPlugin_Query(
    const F4SE::QueryInterface* f4se,F4SE::PluginInfo* info) noexcept {
    try {
        if (!f4se || !info || f4se->IsEditor() || !REL::Module::IsVR() ||
            REL::Module::get().version()!=F4SE::RUNTIME_VR_1_2_72 || !initializeLog()) return false;
        info->infoVersion=F4SE::PluginInfo::kVersion;info->name="DragonGlass";info->version=1;
        spdlog::info("Query complete: Fallout4VR.exe 1.2.72; DragonGlass 0.1.0; pid={}",GetCurrentProcessId());
        return true;
    } catch(...) {return false;}
}
extern "C" __declspec(dllexport) bool F4SEAPI F4SEPlugin_Load(const F4SE::LoadInterface* f4se) noexcept {
    try {
        if (!f4se) return false;
        F4SE::Init(f4se,false);
        if (!REL::Module::IsVR() || REL::Module::get().version()!=F4SE::RUNTIME_VR_1_2_72) return false;
        F4SE::AllocTrampoline(4096);
        const auto* messaging=F4SE::GetMessagingInterface();
        const auto* serialization=F4SE::GetSerializationInterface();
        if (!messaging || !serialization || !dg::native::initialize()) return false;
        if (!messaging->RegisterListener(onMessage)) return false;
        serialization->SetUniqueID(0x4c444744);
        serialization->SetSaveCallback(save);serialization->SetLoadCallback(load);serialization->SetRevertCallback(revert);
        if (!dg::native::installHooks()) return false;
        const auto* papyrus=F4SE::GetPapyrusInterface();
        if (!papyrus || !papyrus->Register(dg::xdi::bindPapyrus))
            spdlog::error("Papyrus registration failed; scripts calling XDI functions get no result");
        spdlog::info("Load complete: native boundaries guarded; configured radius full-exit; focused conversation ownership");
        return true;
    } catch(const std::exception& error) {spdlog::error("Dialogue load failed: {}",error.what());return false;}
    catch(...) {return false;}
}
