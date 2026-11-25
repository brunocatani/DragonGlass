#include "PreviewApp.h"
#include "DialogueStyle.h"
#include "Capture.h"
#include <Windows.h>
#include <shellapi.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <cfloat>
#include <utility>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND,UINT,WPARAM,LPARAM);
namespace {
using Microsoft::WRL::ComPtr;
using dg::preview::check;
struct Window {
    HINSTANCE instance{};HWND handle{};UINT width{},height{},command{};
    ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain> swap;ComPtr<ID3D11RenderTargetView> target;
    static LRESULT CALLBACK procedure(HWND handle,UINT message,WPARAM wparam,LPARAM lparam){
        if(message==WM_NCCREATE){auto* data=reinterpret_cast<CREATESTRUCTW*>(lparam);SetWindowLongPtrW(handle,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(data->lpCreateParams));}
        auto* self=reinterpret_cast<Window*>(GetWindowLongPtrW(handle,GWLP_USERDATA));
        if(self && message==WM_COMMAND){self->command=LOWORD(wparam);return 0;}
        if(ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(handle,message,wparam,lparam))return true;
        if(self && message==WM_SIZE && wparam!=SIZE_MINIMIZED){self->width=LOWORD(lparam);self->height=HIWORD(lparam);return 0;}
        if(message==WM_GETMINMAXINFO){auto* info=reinterpret_cast<MINMAXINFO*>(lparam);info->ptMinTrackSize={1000,540};return 0;}
        if(message==WM_DESTROY){PostQuitMessage(0);return 0;}
        if(message==WM_ERASEBKGND)return 1;
        if(message==WM_SYSCOMMAND && (wparam&0xfff0)==SC_KEYMENU)return 0;
        return DefWindowProcW(handle,message,wparam,lparam);
    }
    Window(HINSTANCE module,bool verify):instance(module){
        WNDCLASSW wc{};wc.lpfnWndProc=procedure;wc.hInstance=instance;wc.lpszClassName=L"DragonGlassPreview";wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        if(!RegisterClassW(&wc))throw std::runtime_error("Preview window registration failed");
        try {
        RECT rect{0,0,verify?1680:1280,verify?1000:640};AdjustWindowRect(&rect,WS_OVERLAPPEDWINDOW,TRUE);
        handle=CreateWindowW(wc.lpszClassName,L"DragonGlass Preview",WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,
            rect.right-rect.left,rect.bottom-rect.top,nullptr,nullptr,instance,this);
        if(!handle)throw std::runtime_error("Preview window creation failed");
        using namespace dg::preview;
        const auto menu=CreateMenu(),view=CreatePopupMenu(),test=CreatePopupMenu();
        AppendMenuW(view,MF_STRING,ViewIris,L"Iris only");AppendMenuW(view,MF_STRING,ViewRowan,L"Rowan only");AppendMenuW(view,MF_STRING,ViewBoth,L"Both NPCs");
        AppendMenuW(view,MF_SEPARATOR,0,nullptr);AppendMenuW(view,MF_STRING,ShowControls,L"Show / hide preview controls");
        AppendMenuW(view,MF_STRING,RightHand,L"Right pointer hand");AppendMenuW(view,MF_STRING,LeftHand,L"Left pointer hand");
        AppendMenuW(view,MF_SEPARATOR,0,nullptr);AppendMenuW(view,MF_STRING,StylePipBoy,L"Pip-Boy style");AppendMenuW(view,MF_STRING,StyleMinimal,L"Minimal style");
        AppendMenuW(view,MF_SEPARATOR,0,nullptr);AppendMenuW(view,MF_STRING,ThemeNewVegas,L"New Vegas theme");AppendMenuW(view,MF_STRING,ThemeObsidian,L"Obsidian theme");
        const auto look=CreatePopupMenu();
        AppendMenuW(look,MF_STRING,LookIris,L"Iris");AppendMenuW(look,MF_STRING,LookRowan,L"Rowan");AppendMenuW(look,MF_STRING,LookAway,L"Away from both");
        AppendMenuW(test,MF_POPUP,reinterpret_cast<UINT_PTR>(look),L"Look at");
        AppendMenuW(test,MF_STRING,GazeControl,L"Gaze control on / off (Up, Down, Enter, Backspace)");
        AppendMenuW(test,MF_STRING,FinishReply,L"Finish spoken reply");AppendMenuW(test,MF_STRING,Reset,L"Reset conversation");
        for(unsigned i=0;i<2;++i){
            const auto distance=CreatePopupMenu();const unsigned first=i?RowanNear:IrisNear;
            AppendMenuW(distance,MF_STRING,first,L"2 m - near");AppendMenuW(distance,MF_STRING,first+1,L"2.9 m - inside");
            AppendMenuW(distance,MF_STRING,first+2,L"3 m - boundary");AppendMenuW(distance,MF_STRING,first+3,L"3.1 m - full leave");
            AppendMenuW(test,MF_POPUP,reinterpret_cast<UINT_PTR>(distance),i?L"Rowan distance":L"Iris distance");
        }
        AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(view),L"View");AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(test),L"Test");SetMenu(handle,menu);
        RECT client{};GetClientRect(handle,&client);width=client.right;height=client.bottom;
        DXGI_SWAP_CHAIN_DESC desc{};desc.BufferCount=2;desc.BufferDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;desc.OutputWindow=handle;desc.SampleDesc.Count=1;
        desc.Windowed=TRUE;desc.SwapEffect=DXGI_SWAP_EFFECT_DISCARD;
        check(D3D11CreateDeviceAndSwapChain(nullptr,verify?D3D_DRIVER_TYPE_WARP:D3D_DRIVER_TYPE_HARDWARE,nullptr,0,
            nullptr,0,D3D11_SDK_VERSION,&desc,&swap,&device,nullptr,&context),"Preview DX11 device creation failed");
        resize();
        }catch(...){if(handle){DestroyWindow(handle);handle=nullptr;}UnregisterClassW(wc.lpszClassName,instance);throw;}
    }
    ~Window(){if(handle)DestroyWindow(handle);UnregisterClassW(L"DragonGlassPreview",instance);}
    void resize(){
        if(!width || !height)return;
        context->OMSetRenderTargets(0,nullptr,nullptr);target.Reset();
        check(swap->ResizeBuffers(0,width,height,DXGI_FORMAT_UNKNOWN,0),"Preview resize failed");
        ComPtr<ID3D11Texture2D> back;check(swap->GetBuffer(0,IID_PPV_ARGS(&back)),"Preview back buffer failed");
        check(device->CreateRenderTargetView(back.Get(),nullptr,&target),"Preview render target failed");
        width=height=0;
    }
    void output(){
        if(!target)throw std::runtime_error("Preview back buffer has no render target");
        auto* output=target.Get();context->OMSetRenderTargets(1,&output,nullptr);
        const float clear[4]{.012f,.026f,.015f,1};context->ClearRenderTargetView(output,clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    }
};
struct Gui {
    ImGuiContext* context{};bool win32{},dx11{};
    Gui(Window& window){
        try {
        context=ImGui::CreateContext();
        {ImFontConfig font;font.SizePixels=22;ImGui::GetIO().Fonts->AddFontDefaultVector(&font);}
        ImGui::GetIO().IniFilename=nullptr;dg::ui::applyStyle();
        ImGui::GetStyle().WindowBorderSize=0;
        ImGui::GetIO().ConfigInputTrickleEventQueue=false;
        win32=ImGui_ImplWin32_Init(window.handle);dx11=ImGui_ImplDX11_Init(window.device.Get(),window.context.Get());
        if(!win32 || !dx11)throw std::runtime_error("Preview input/render initialization failed");
        }catch(...){if(dx11)ImGui_ImplDX11_Shutdown();if(win32)ImGui_ImplWin32_Shutdown();if(context)ImGui::DestroyContext(context);throw;}
    }
    ~Gui(){ImGui::SetCurrentContext(context);if(dx11)ImGui_ImplDX11_Shutdown();if(win32)ImGui_ImplWin32_Shutdown();ImGui::DestroyContext(context);}
};
void require(bool value,const char* reason){if(!value)throw std::runtime_error(reason);}
void verify(Window& window,Gui& gui,const std::filesystem::path& output){
    check(CoInitializeEx(nullptr,COINIT_MULTITHREADED),"Capture COM initialization failed");
    struct Com {~Com(){CoUninitialize();}} com;
    std::filesystem::create_directories(output);
    dg::preview::App app(window.device.Get(),window.context.Get());
    require(GetMenu(window.handle)!=nullptr,"Native preview controls unavailable");
    ImVec2 mouse{-FLT_MAX,-FLT_MAX};bool down=false;float wheel=0;
    constexpr std::array keys{ImGuiKey_UpArrow,ImGuiKey_DownArrow,ImGuiKey_Enter,ImGuiKey_Backspace};
    std::array<bool,keys.size()> held{};
    const auto frame=[&]{
        ImGui::SetCurrentContext(gui.context);auto& io=ImGui::GetIO();io.DisplaySize={1680,1000};io.DeltaTime=1.f/60;
        io.AddMousePosEvent(mouse.x,mouse.y);io.AddMouseButtonEvent(0,down);io.AddMouseWheelEvent(0,wheel);wheel=0;
        for(std::size_t k=0;k<keys.size();++k)io.AddKeyEvent(keys[k],held[k]);
        ImGui_ImplDX11_NewFrame();ImGui::NewFrame();app.draw(1680,1000);ImGui::Render();window.output();
    };
    const auto settle=[&]{for(int i=0;i<3;++i)frame();};
    const auto point=[&](int i,float x=400,float y=55){const auto r=app.panelRect(i);mouse={r.min.x+x/dg::panelLayoutWidth*(r.max.x-r.min.x),r.min.y+y/dg::panelLayoutHeight*(r.max.y-r.min.y)};settle();};
    const auto click=[&]{down=true;frame();down=false;settle();};
    const auto capture=[&](const wchar_t* name){settle();ComPtr<ID3D11Texture2D> back;check(window.swap->GetBuffer(0,IID_PPV_ARGS(&back)),"Capture back buffer unavailable");dg::preview::savePng(window.device.Get(),window.context.Get(),back.Get(),output/name);};
    const auto fade=[&]{for(int i=0;i<30;++i)frame();};
    const auto& model=app.model();
    const auto away=[&]{mouse={5,995};settle();};
    fade();capture(L"01-single.png");app.command(dg::preview::ViewBoth);fade();
    require(model.session(0).open && !model.session(1).open && app.opacity(0)==1 && app.opacity(1)==0,
        "Preview opened a conversation the player is not looking at");
    capture(L"02-looked-only.png");
    point(0);click();require(model.speaking()==0 && model.selections()==1,"Preview click did not reach the production renderer");
    app.command(dg::preview::LookRowan);settle();
    require(model.session(0).open && !model.session(1).open,"Looking at another NPC interrupted a spoken line");
    point(0,1055,17);click();require(model.speaking()<0,"Preview Skip button did not finish the current reply");
    require(model.session(0).snapshot->conversation.phase==1,"Preview lost progress");
    away();
    require(!model.session(0).open && model.session(1).open && model.session(1).snapshot->conversation.phase==0,
        "Looking at another NPC did not replace the conversation");
    capture(L"03-switching.png");fade();
    require(app.opacity(0)==0 && app.opacity(1)==1,"Replaced conversation did not fade out");
    const auto rowan=model.session(1).snapshot->conversation.id;
    app.command(dg::preview::LookAway);fade();
    require(model.session(1).open && app.opacity(1)==0,"Looking away ended instead of hiding the conversation");
    app.command(dg::preview::LookRowan);fade();point(1);
    require(model.focused()==1 && model.session(1).snapshot->conversation.id==rowan &&
        model.session(1).snapshot->conversation.stage==dg::Stage::Waiting,"Looking back did not resume the same conversation");
    capture(L"04-resumed.png");
    app.model().distance(1,3);settle();require(model.session(1).open,"Preview left at exactly 3 meters");
    app.model().distance(1,3.1f);fade();require(!model.session(1).open && !model.session(0).open,"Preview radius exit failed");
    app.model().distance(1,2);fade();
    require(model.session(1).snapshot->conversation.id!=rowan && model.session(1).snapshot->conversation.phase==0,
        "Preview reused an ended conversation");
    away();down=true;frame();point(1);down=false;settle();
    require(model.selections()==1,"Dragging a held press into a panel selected a response");
    point(1,400,300);wheel=-4;frame();for(int i=0;i<45;++i)frame();capture(L"05-scrolled.png");
    away();require(model.focused()==-1,"Outside-panel input remained captured");
    // Gaze control: looking at the panel, the keys stand in for the right stick, trigger and grip.
    const auto press=[&](std::size_t key){held[key]=true;frame();held[key]=false;settle();};
    app.gazeControl(true);fade();
    require(model.focused()==1 && app.highlight(1)==0,"Looking at the panel did not start gaze control on the first choice");
    press(1);require(app.highlight(1)==1,"Stick down did not move the highlight");
    capture(L"06-gaze-highlight.png");
    app.style(dg::PanelStyle::Minimal);capture(L"07-minimal.png");
    app.theme(dg::PanelTheme::Obsidian);capture(L"07-obsidian-minimal.png");app.style(dg::PanelStyle::PipBoy);
    capture(L"07-obsidian.png");app.theme(dg::PanelTheme::NewVegas);
    press(2);require(model.selections()==2 && model.speaking()==1,"Trigger did not choose the highlighted response");
    capture(L"08-gaze-speaking.png");
    press(2);require(model.speaking()<0,"Trigger did not skip the spoken line");
    press(3);fade();require(!model.session(1).open,"Grip did not end the conversation");
    require(!model.session(1).open,"A dismissed NPC greeted again while still in range");
    std::ofstream(output/L"validation.txt")<<"PASS: native window + DX11 startup; shared panel renderer; gaze-only conversation; selection; spoken line kept on glance; skip; switch with fade; look-away hide and resume; 3 m exit; reentry; held-click gating; scroll; outside-panel release; gaze highlight, choose, skip and dismiss; Minimal style.\n";
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show){
    bool testing=false;std::filesystem::path output;
    try{
        int count{};auto** args=CommandLineToArgvW(GetCommandLineW(),&count);
        if(!args)throw std::runtime_error("Preview arguments unavailable");
        struct Arguments {wchar_t** values;~Arguments(){LocalFree(values);}} arguments{args};
        if(count==3 && std::wstring_view(args[1])==L"--verify"){testing=true;output=args[2];}
        else if(count!=1)throw std::runtime_error("Usage: DragonGlassPreview.exe [--verify <output directory>]");
        ImGui_ImplWin32_EnableDpiAwareness();Window window(instance,testing);Gui gui(window);
        if(testing){verify(window,gui,output);return 0;}
        {
            dg::preview::App app(window.device.Get(),window.context.Get());ShowWindow(window.handle,show);UpdateWindow(window.handle);
            bool done=false;
            while(!done){
                MSG message{};while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)){if(message.message==WM_QUIT)done=true;TranslateMessage(&message);DispatchMessageW(&message);}
                if(done)break;if(IsIconic(window.handle)){WaitMessage();continue;}
                window.resize();if(window.command)app.command(std::exchange(window.command,0));ImGui::SetCurrentContext(gui.context);
                ImGui_ImplDX11_NewFrame();ImGui_ImplWin32_NewFrame();ImGui::NewFrame();
                const auto size=ImGui::GetIO().DisplaySize;app.draw(size.x,size.y);ImGui::Render();window.output();
                if(app.model().focused()>=0)SetCursor(nullptr);
                check(window.swap->Present(1,0),"Preview presentation failed");
            }
        }
        return 0;
    }catch(const std::exception& error){
        if(testing){std::ofstream(output/L"failure.txt")<<error.what();std::cerr<<error.what()<<'\n';}
        else MessageBoxA(nullptr,error.what(),"DragonGlass Preview",MB_OK|MB_ICONERROR);
        return 1;
    }
}
