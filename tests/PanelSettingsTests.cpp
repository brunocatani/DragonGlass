#include "PanelSettings.h"
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
namespace {
void require(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
std::string contents(const std::filesystem::path& path) {std::ifstream in(path);return {std::istreambuf_iterator<char>(in),{}};}
void write(const std::filesystem::path& path,const std::string& text) {std::ofstream out(path);out<<text;}
}
int main(int argc,char** argv) try {
    require(argc==2,"Specify an isolated task-local fixture directory");
    const std::filesystem::path directory=argv[1];
    std::error_code ignored;std::filesystem::remove_all(directory,ignored);std::filesystem::create_directories(directory);
    const auto path=directory/"DG_dialogue.toml";
    const auto defaults=dg::loadPanelSettings(path);
    require(defaults.pitchDegrees==10.f && defaults.sideOffsetMeters==1.f && defaults.widthMeters==1.14f &&
        defaults.leaveDistanceMeters==3.f && defaults.gazeAngleDegrees==20.f && defaults.style==dg::PanelStyle::PipBoy &&
        defaults.anchor==dg::PanelAnchorMode::Npc,"initial settings incorrect");
    require(contents(path).find("LeaveDistanceMeters = 3.0")!=std::string::npos &&
        contents(path).find("GazeAngleDegrees = 20.0")!=std::string::npos,"new file omitted the conversation options");

    write(path,"[Panel]\nStyle = 2\n# my note\nYawOffsetDegrees = -24.5\nPitchDegrees = 12\nSideOffsetMeters = -0.8\nWidthMeters = 1.6\n"
        "HeightOffsetMeters = 'tall'\nForwardOffsetMeters = 100.0\nUnknown = 1\nAnchor = 2\n[Dialogue]\nLeaveDistanceMeters = 4.5\nGazeAngleDegrees = 35.0\n"
        "[Follow]\nDistanceMeters = 0.7\nTurnDeadzoneDegrees = 120\n");
    const auto settings=dg::loadPanelSettings(path);
    require(settings.yawOffsetDegrees==-24.5f && settings.pitchDegrees==12.f && settings.sideOffsetMeters==-.8f && settings.widthMeters==1.6f &&
        settings.leaveDistanceMeters==4.5f && settings.gazeAngleDegrees==35.f && settings.style==dg::PanelStyle::Minimal,"valid values not applied");
    require(settings.anchor==dg::PanelAnchorMode::Player && settings.followDistanceMeters==.7f &&
        settings.followTurnDeadzoneDegrees==25.f && settings.panelWidthMeters()==.6f,"player anchor settings not applied");
    require(settings.heightOffsetMeters==1.57f && settings.forwardOffsetMeters==0,"invalid geometry did not use bounded defaults");
    require(contents(path).find("# my note\nYawOffsetDegrees = -24.5")!=std::string::npos,"a player note was lost");

    // The INI of earlier versions carries over once and is deleted.
    std::filesystem::remove(path);
    write(directory/"DG_dialogue.ini","; DG Dialogue settings. Restart the game after editing.\n[Dialogue]\nLeaveDistanceMeters=6.0\n"
        "GazeAngleDegrees=20.0\n[Panel]\nPitchDegrees=+15\nWidthMeters=1.14\n");
    const auto migrated=dg::loadPanelSettings(path);
    require(!std::filesystem::exists(directory/"DG_dialogue.ini"),"the INI was not deleted");
    require(migrated.leaveDistanceMeters==6.f && migrated.pitchDegrees==15.f && migrated.gazeAngleDegrees==20.f &&
        migrated.widthMeters==1.14f,"INI values were not carried over");
    std::filesystem::remove_all(directory,ignored);
    std::cout<<"TOML creation, placement settings, bounds, notes and INI migration passed\n";
    return 0;
} catch(const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
