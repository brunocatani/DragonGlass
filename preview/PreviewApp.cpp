#include "PreviewApp.h"
#include "DialogueStyle.h"
#include "Gaze.h"
#include <algorithm>
#include <stdexcept>

namespace dg::preview {
void check(HRESULT result,const char* operation){if(FAILED(result))throw std::runtime_error(operation);}
void App::command(unsigned value){
    if(value>=ViewIris && value<=ViewBoth)display(int(value-ViewIris));
    else if(value==ShowControls)toggleControls();
    else if(value==RightHand)left_=false;else if(value==LeftHand)left_=true;
    else if(value==StylePipBoy)style(PanelStyle::PipBoy);else if(value==StyleMinimal)style(PanelStyle::Minimal);
    else if(value==ThemeNewVegas)theme(PanelTheme::NewVegas);else if(value==ThemeObsidian)theme(PanelTheme::Obsidian);
    else if(value==GazeControl)gazeControl(!gaze_);
    else if(value==FinishReply)model_.finishReply();else if(value==Reset)model_.reset();
    constexpr float distances[]{2.f,2.9f,3.f,3.1f};
    if(value>=IrisNear && value<=IrisOutside)model_.distance(0,distances[value-IrisNear]);
    if(value>=RowanNear && value<=RowanOutside)model_.distance(1,distances[value-RowanNear]);
    if(value==LookIris)model_.look(0);else if(value==LookRowan)model_.look(1);else if(value==LookAway)model_.look(-1);
}
App::App(ID3D11Device* device,ID3D11DeviceContext* context):device_(device),context_(context){
    D3D11_TEXTURE2D_DESC desc{};desc.Width=panelPixelWidth;desc.Height=panelPixelHeight;desc.ArraySize=desc.MipLevels=1;
    desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;desc.SampleDesc.Count=1;
    desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
    for(auto& t:targets_){
        check(device_->CreateTexture2D(&desc,nullptr,&t.texture),"Panel texture creation failed");
        check(device_->CreateRenderTargetView(t.texture.Get(),nullptr,&t.target),"Panel render target creation failed");
        check(device_->CreateShaderResourceView(t.texture.Get(),nullptr,&t.resource),"Panel texture view creation failed");
    }
    auto* previous=ImGui::GetCurrentContext();
    for(std::size_t i=0;i<panels_.size();++i){
        rpsui::api::framework::PanelRegistration registration;panels_[i].describe(registration);
        hosts_[i]=std::make_unique<rpsui::imgui_host::LocalPanelHost>(device_.Get(),context_.Get(),registration);
    }
    ImGui::SetCurrentContext(previous);
}
void App::draw(float width,float height){
    auto* host=ImGui::GetCurrentContext();auto& io=ImGui::GetIO();
    const float dt=std::clamp(io.DeltaTime,1.f/240.f,.1f);
    const auto mouse=io.MousePos;const bool down=io.MouseDown[0];const float wheel=io.MouseWheel;
    ImGui::SetNextWindowPos({0,0});ImGui::SetNextWindowSize({width,height});
    ImGui::PushStyleColor(ImGuiCol_WindowBg,ImVec4(.10f,.12f,.14f,1));
    ImGui::Begin("DragonGlass Preview",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings|
        ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoScrollWithMouse|ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleColor();
    constexpr float rail=270;
    if(controls_){
    ImGui::BeginChild("Controls",{rail,0},false);
    ImGui::PushFont(nullptr,30);ImGui::TextUnformatted("DRAGONGLASS");ImGui::PopFont();
    ImGui::TextDisabled("DESKTOP PREVIEW");ImGui::Spacing();ImGui::Separator();ImGui::Spacing();
    ImGui::TextDisabled("DISPLAY");
    if(ImGui::RadioButton("Both NPCs",display_==2))display_=2;
    if(ImGui::RadioButton("Iris only",display_==0))display_=0;
    if(ImGui::RadioButton("Rowan only",display_==1))display_=1;
    ImGui::Dummy({0,20});ImGui::TextDisabled("LOOKING AT");
    if(ImGui::RadioButton("Iris",model_.looked()==0))model_.look(0);
    ImGui::SameLine();if(ImGui::RadioButton("Rowan",model_.looked()==1))model_.look(1);
    ImGui::SameLine();if(ImGui::RadioButton("Away",model_.looked()<0))model_.look(-1);
    ImGui::Dummy({0,20});ImGui::TextDisabled("STYLE");
    if(ImGui::RadioButton("Pip-Boy",style_==PanelStyle::PipBoy))style(PanelStyle::PipBoy);
    ImGui::SameLine();if(ImGui::RadioButton("Minimal",style_==PanelStyle::Minimal))style(PanelStyle::Minimal);
    ImGui::Dummy({0,20});ImGui::TextDisabled("THEME");
    if(ImGui::RadioButton("New Vegas",theme_==PanelTheme::NewVegas))theme(PanelTheme::NewVegas);
    ImGui::SameLine();if(ImGui::RadioButton("Obsidian",theme_==PanelTheme::Obsidian))theme(PanelTheme::Obsidian);
    ImGui::Dummy({0,20});{bool gaze=gaze_;if(ImGui::Checkbox("Gaze control",&gaze))gazeControl(gaze);}
    ImGui::TextDisabled("UP/DOWN stick, ENTER trigger");ImGui::TextDisabled("BACKSPACE grip (end)");
    ImGui::Dummy({0,20});ImGui::TextDisabled("POINTER HAND");
    if(ImGui::RadioButton("Right",!left_))left_=false;
    ImGui::SameLine();if(ImGui::RadioButton("Left",left_))left_=true;
    ImGui::Dummy({0,20});ImGui::TextDisabled("DISTANCE FROM NPC");
    for(int i=0;i<2;++i){
        ImGui::PushID(i);const auto& s=model_.session(i);float distance=s.distance;
        ImGui::Text("%s",s.snapshot->name.c_str());ImGui::SetNextItemWidth(rail-18);
        if(ImGui::SliderFloat("##Distance",&distance,0,14,"%.1f m"))model_.distance(i,distance);
        ImGui::PopID();
    }
    ImGui::TextDisabled("Beyond 3 m: full leave (preview default)");
    ImGui::Dummy({0,20});
    ImGui::BeginDisabled(model_.speaking()<0);
    if(ImGui::Button("Finish spoken reply",{rail-18,42}))model_.finishReply();
    ImGui::EndDisabled();
    if(ImGui::Button("Reset conversation",{rail-18,42}))model_.reset();
    ImGui::Dummy({0,20});ImGui::Separator();ImGui::Spacing();
    ImGui::TextDisabled("MOUSE   Aim / select");ImGui::TextDisabled("WHEEL   Scroll responses");
    ImGui::TextWrapped("Look or point away to hide and pause. Look at the other NPC to switch.");
    ImGui::EndChild();ImGui::SameLine(rail+50);
    }
    ImGui::BeginChild("Panel area",{0,0},false,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    const auto origin=ImGui::GetCursorScreenPos();
    const auto available=ImGui::GetContentRegionAvail();
    const int count=display_==2?2:1;
    const float slotWidth=(available.x-(count-1)*24)/count;
    const float panelWidth=std::min({slotWidth,float(panelLayoutWidth),std::max(100.f,available.y*panelPixelWidth/panelPixelHeight)});
    const float panelHeight=panelWidth*panelPixelHeight/panelPixelWidth;
    const float top=origin.y+std::max(0.f,(available.y-panelHeight)*.4f);
    rects_={};
    for(int slot=0;slot<count;++slot){
        const int i=display_==2?slot:display_;
        const float x=origin.x+slot*(slotWidth+24)+(slotWidth-panelWidth)*.5f;
        rects_[i]={{x,top},{x+panelWidth,top+panelHeight}};
    }
    int hover=-1;
    for(int i=0;i<2;++i)if(model_.session(i).open && !model_.session(i).leaving && opacity_[i]>0 && rects_[i].contains(mouse))hover=i;
    // Carrying a held click across panel boundaries cannot confirm a response.
    if(down && !down_)pressPanel_=hover;
    if(down && hover!=pressPanel_)pressPanel_=-1;
    if(hover!=lastHover_)wheelDebt_=0;
    if(hover>=0)wheelDebt_=std::clamp(wheelDebt_+wheel,-4.f,4.f);
    // Looking at the panel focuses it as the pointer does; the pointer wins while on it.
    const int gazed=gaze_ && hover<0 && model_.looked()>=0 && opacity_[model_.looked()]>=1.f?model_.looked():-1;
    model_.focus(hover>=0?hover:gazed);
    if(gazed<0)navigator_.reset();
    else if(const auto& session=model_.session(gazed);session.open && !session.leaving){
        const auto& snapshot=*session.snapshot;
        if(highlightRevision_[gazed]!=snapshot.conversation.revision){
            highlightRevision_[gazed]=snapshot.conversation.revision;highlight_[gazed]=firstEnabled(snapshot.choices);
        }
        const bool up=ImGui::IsKeyDown(ImGuiKey_UpArrow),downKey=ImGui::IsKeyDown(ImGuiKey_DownArrow);
        const auto command=navigator_.update({up?1.f:downKey?-1.f:0.f,ImGui::IsKeyDown(ImGuiKey_Enter),
            ImGui::IsKeyDown(ImGuiKey_Backspace)},ImGui::GetTime());
        if(command.step)highlight_[gazed]=moveHighlight(snapshot.choices,highlight_[gazed],command.step);
        const auto& conversation=snapshot.conversation;
        if(command.dismiss)model_.dismiss(gazed);
        else if(command.confirm){
            if(conversation.stage==Stage::Speaking)(void)model_.skip(gazed,{conversation.id,conversation.revision,snapshot.speechKey});
            else if(highlight_[gazed]>=0)(void)model_.select(gazed,{conversation.id,conversation.revision,static_cast<std::uint32_t>(highlight_[gazed])});
        }
    }
    for(int i=0;i<2;++i)panels_[i].setHighlight(i==gazed?highlight_[i]:-1);
    const float scroll=std::clamp(wheelDebt_,-7*dt,7*dt);wheelDebt_-=scroll;
    for(int i=0;i<2;++i){
        const auto& s=model_.session(i);
        // Same visibility rule as the game: the looked-at or pointed-at panel shows; others fade out.
        opacity_[i]=fadeToward(opacity_[i],s.open && !s.leaving && (model_.looked()==i || hover==i),dt);
        if(rects_[i].max.x<=rects_[i].min.x || opacity_[i]<=0)continue;
        ImGui::SetCursorScreenPos(rects_[i].min);
        if(published_[i]!=s.snapshot){panels_[i].publish(s.snapshot);published_[i]=s.snapshot;}
        panels_[i].setOpacity(opacity_[i]);
        rpsui::imgui_host::PanelInput frame;frame.deltaSeconds=dt;
        frame.pixelWidth=panelPixelWidth;frame.pixelHeight=panelPixelHeight;
        frame.pointerValid=hover==i;
        frame.pointerX=(mouse.x-rects_[i].min.x)*panelLayoutWidth/panelWidth;
        frame.pointerY=(mouse.y-rects_[i].min.y)*panelLayoutHeight/panelHeight;
        frame.primaryDown=down && pressPanel_==i && hover==i;
        frame.scrollAxisY=hover==i?scroll/(7*dt):0;
        const float clear[4]{};context_->ClearRenderTargetView(targets_[i].target.Get(),clear);
        hosts_[i]->frame(targets_[i].target.Get(),frame,
            left_?rpsui::api::framework::PhysicalHand::Left:rpsui::api::framework::PhysicalHand::Right);
        ImGui::SetCurrentContext(host);
        if(panels_[i].failed())throw std::runtime_error("Shared dialogue panel renderer failed");
        ImGui::Image(reinterpret_cast<ImTextureID>(targets_[i].resource.Get()),{panelWidth,panelHeight});
        if(const auto selection=panels_[i].takeSelection())(void)model_.select(i,*selection);
        if(const auto skip=panels_[i].takeSkip())(void)model_.skip(i,*skip);
    }
    ImGui::EndChild();ImGui::End();down_=down;lastHover_=hover;
}
}
