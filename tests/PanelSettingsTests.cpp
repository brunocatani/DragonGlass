#include "PanelSettings.h"
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
namespace {
void require(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
std::string contents(const std::filesystem::path& path) {std::ifstream in(path);return {std::istreambuf_iterator<char>(in),{}};}
}
int main(int argc,char** argv) try {
    require(argc==2,"Specify an isolated task-local fixture directory");
    const std::filesystem::path directory=argv[1];std::filesystem::create_directories(directory);
    const auto defaults=dg::loadPanelSettings(directory/"created-with-radius.ini");
    require(defaults.pitchDegrees==10.f && defaults.sideOffsetMeters==1.f && defaults.widthMeters==1.14f &&
        defaults.leaveDistanceMeters==3.f,"initial settings incorrect");
    require(contents(directory/"created-with-radius.ini").find("LeaveDistanceMeters=3.0")!=std::string::npos,
        "new INI omitted the configurable default leave radius");
    const auto custom=directory/"custom.ini";
    const std::string text="; Owner comment\n[Panel]\nYawOffsetDegrees=-24.5\nPitchDegrees=+12\nSideOffsetMeters=-0.8\nWidthMeters=1.6\nHeightOffsetMeters=nan\nForwardOffsetMeters=100\nUnknown=preserve\n[Dialogue]\nLeaveDistanceMeters=4.5\n";
    {std::ofstream out(custom);out<<text;}
    const auto settings=dg::loadPanelSettings(custom);
    require(settings.yawOffsetDegrees==-24.5f && settings.pitchDegrees==12.f && settings.sideOffsetMeters==-.8f && settings.widthMeters==1.6f &&
        settings.leaveDistanceMeters==4.5f,"valid INI values not applied");
    require(settings.heightOffsetMeters==1.57f && settings.forwardOffsetMeters==0,"invalid INI geometry did not use bounded defaults");
    require(contents(custom)==text,"existing INI comments/unknown values were rewritten");
    {std::ofstream out(custom);out<<"[Panel]\nWidthMeters=1.0garbage\nPitchDegrees=-81\nYawOffsetDegrees=inf\n[Dialogue]\nLeaveDistanceMeters=0\n";}
    const auto rejected=dg::loadPanelSettings(custom);
    require(rejected.widthMeters==1.14f && rejected.pitchDegrees==10.f && rejected.yawOffsetDegrees==0 &&
        rejected.leaveDistanceMeters==3.f,"malformed numeric settings accepted");
    std::cout<<"INI creation, placement settings, bounds and preservation passed\n";
    return 0;
} catch(const std::exception& error) {std::cerr<<error.what()<<'\n';return 1;}
