#include "PanelSettings.h"
#include <Windows.h>
#include <charconv>
#include <cmath>
#include <fstream>
#include <spdlog/spdlog.h>
#include <stdexcept>
#include <string_view>

namespace dg {
PanelSettings loadPanelSettings(const std::filesystem::path& path) {
    if (!std::filesystem::exists(path)) {
        std::filesystem::create_directories(path.parent_path());
        std::ofstream out(path);
        out << "; DG Dialogue settings. Restart the game after editing.\n"
               "[Dialogue]\n"
               "; Full leave beyond this NPC distance. Looking or pointing away inside only pauses.\n"
               "; Range: 0.5 to 50 meters. Activation never exceeds this radius.\n"
               "LeaveDistanceMeters=3.0\n"
               "; One conversation at a time: the closest NPC within this many degrees\n"
               "; of where you look. Range: 5 to 60 degrees.\n"
               "GazeAngleDegrees=20.0\n\n"
               "; Set once per conversation; the panel follows NPC movement, not your view.\n"
               "; Offsets and width are in game-world meters. Angles are in degrees.\n"
               "[Panel]\n"
               "; Positive side is right of the NPC as seen when the conversation opens.\n"
               "SideOffsetMeters=1.0\n"
               "; Positive forward brings the panel toward your initial position.\n"
               "ForwardOffsetMeters=0.0\n"
               "HeightOffsetMeters=1.57\n"
               "WidthMeters=1.14\n"
               "; Added to the initial facing from the panel center toward you.\n"
               "; Positive yaw turns the front toward the panel's right.\n"
               "YawOffsetDegrees=0.0\n"
               "; Positive pitch tilts the top away, aiming the front upward.\n"
               "PitchDegrees=10.0\n";
        if (!out) throw std::runtime_error("Could not create DG dialogue INI");
    }
    PanelSettings settings;
    const auto read=[&](const wchar_t* section,const wchar_t* key,const char* label,float& value,float low,float high) {
        wchar_t raw[128]{};
        const auto count=GetPrivateProfileStringW(section,key,L"",raw,128,path.c_str());
        if (!count) return;
        std::string text;text.reserve(count);
        for (unsigned i=0;i<count;++i) text.push_back(raw[i]<=127?static_cast<char>(raw[i]):'?');
        std::string_view clean=text;
        const auto first=clean.find_first_not_of(" \t");
        if (first!=std::string_view::npos) clean.remove_prefix(first);
        const auto last=clean.find_last_not_of(" \t");
        if (last!=std::string_view::npos) clean=clean.substr(0,last+1);
        if (clean.starts_with('+')) clean.remove_prefix(1);
        float parsed{};
        const auto result=std::from_chars(clean.data(),clean.data()+clean.size(),parsed);
        if (count==127 || result.ec!=std::errc{} || result.ptr!=clean.data()+clean.size() ||
            !std::isfinite(parsed) || parsed<low || parsed>high) {
            spdlog::warn("Invalid {}='{}'; using {} (range {} to {})",label,text,value,low,high);return;
        }
        value=parsed;
    };
    read(L"Panel",L"SideOffsetMeters","Panel/SideOffsetMeters",settings.sideOffsetMeters,-3.f,3.f);
    read(L"Panel",L"ForwardOffsetMeters","Panel/ForwardOffsetMeters",settings.forwardOffsetMeters,-3.f,3.f);
    read(L"Panel",L"HeightOffsetMeters","Panel/HeightOffsetMeters",settings.heightOffsetMeters,0.f,3.f);
    read(L"Panel",L"WidthMeters","Panel/WidthMeters",settings.widthMeters,.3f,3.f);
    read(L"Panel",L"YawOffsetDegrees","Panel/YawOffsetDegrees",settings.yawOffsetDegrees,-180.f,180.f);
    read(L"Panel",L"PitchDegrees","Panel/PitchDegrees",settings.pitchDegrees,-80.f,80.f);
    read(L"Dialogue",L"LeaveDistanceMeters","Dialogue/LeaveDistanceMeters",settings.leaveDistanceMeters,.5f,50.f);
    read(L"Dialogue",L"GazeAngleDegrees","Dialogue/GazeAngleDegrees",settings.gazeAngleDegrees,5.f,60.f);
    return settings;
}
}
