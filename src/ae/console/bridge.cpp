#include "console/console.h"
#include "shared/console.h"
#ifdef _WIN32
#include <commctrl.h>
#include <cstring>
#endif

namespace sae::ae {
namespace {
using console::Controller;
PickPanel* activePanel(Controller& app,int layer) {
    auto view=app.view.get();
    return view && windowVisible(view->window()) && view->guidePage() && view->current().rig &&
           view->current().layer==layer ? view : nullptr;
}
void syncTime(Controller& app,int layer,double sec) {
    auto view=app.view.get();
    if (!app.busy && !app.previewing && view && windowVisible(view->window()) &&
        view->animating() && !view->scrubbing() && view->current().layer==layer && view->current().rig)
        view->syncTime(Playback::sequenceTime(sec,view->current().period));
}
void action(Controller& app,int layer,Param id) {
    if (id>0 && id<Count && parameters[id-1].kind==Kind::mask) app.submit({Command::syncMasks,layer});
    else if (id>0 && id<Count && isTextureControl(id)) app.submit({Command::syncTextures,layer});
    else if (guideControl(id)) app.submit({Command::syncGuides,layer});
    else switch (id) {
    case FileButton: app.submit({Command::replace,layer});break;
    case ConsoleButton: app.submit({Command::show});break;
    case MasterButton: app.submit({Command::selectMaster,layer});break;
    default: break;
    }
}

#ifdef _WIN32
HWND endpoint(PF_InData& in) {
    return static_cast<HWND>(GetPropW(mainWindow(in.pica_basicP),consoleKey));
}
LRESULT CALLBACK receive(HWND wnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR context) {
    auto& app=*reinterpret_cast<Controller*>(context);
    if (msg==pickMessage) {
        if (!w) return reinterpret_cast<LRESULT>(activePanel(app,int(l)));
        app.submit({Command::pickGuide,int(l),*reinterpret_cast<const std::vector<Target>*>(w)});
        return 0;
    }
    if (msg==timeMessage) {
        double sec=0;
        std::memcpy(&sec,&w,sizeof(sec));
        syncTime(app,int(l),sec);
        return 0;
    }
    if (msg==actionMessage) {
        action(app,int(l),Param(w));
        return 0;
    }
    return DefSubclassProc(wnd,msg,w,l);
}
#else
// Both bundles load the same core. Only the thread running AEGP idle can see the controller.
thread_local Controller* controller=nullptr;
#endif
}

#ifdef _WIN32
void console::Controller::connect() {
    if (receiver && IsWindow(main)) return;
    main=mainWindow(basic);
    if (!main) return;
    if (!receiver) {
        receiver=CreateWindowExW(0,L"STATIC",nullptr,0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
        SetWindowSubclass(receiver,receive,1,DWORD_PTR(this));
    }
    SetPropW(main,consoleKey,receiver);
}
console::Controller::~Controller() {
    if (main && GetPropW(main,consoleKey)==receiver) RemovePropW(main,consoleKey);
    if (receiver) DestroyWindow(receiver);
    purgeSources();
}
PickPanel* consolePanel(PF_InData& in,AEGP_LayerIDVal layer) {
    auto target=endpoint(in);
    return target?reinterpret_cast<PickPanel*>(SendMessageW(target,pickMessage,0,layer)):nullptr;
}
void pickGuide(PF_InData& in,AEGP_LayerIDVal layer,const std::vector<Target>& targets) {
    if (auto target=endpoint(in)) SendMessageW(target,pickMessage,WPARAM(&targets),layer);
}
void requestConsole(PF_InData& in,Param id) {
    auto target=endpoint(in);
    if (!target) throw std::runtime_error(tr("请启用 SpineAE 插件","Enable SpineAE"));
    PostMessageW(target,actionMessage,id,effectLayerId(in));
}
void notifyConsoleTime(PF_InData& in,AEGP_LayerIDVal layer) noexcept {
    if (in.time_scale<=0) return;
    try {
        auto target=endpoint(in);
        if (!target) return;
        double sec=double(in.current_time)/in.time_scale;
        static_assert(sizeof(WPARAM)>=sizeof(double));
        WPARAM bits=0;
        std::memcpy(&bits,&sec,sizeof(sec));
        PostMessageW(target,timeMessage,bits,layer?layer:effectLayerId(in));
    } catch (...) {}
}
#else
void console::Controller::connect() {
    controller=this;
    main=mainWindow(basic);
}
console::Controller::~Controller() {
    if (controller==this) controller=nullptr;
    purgeSources();
}
PickPanel* consolePanel(PF_InData&,AEGP_LayerIDVal layer) {
    return controller?activePanel(*controller,layer):nullptr;
}
void pickGuide(PF_InData&,AEGP_LayerIDVal layer,const std::vector<Target>& targets) {
    if (controller) controller->submit({Command::pickGuide,layer,targets});
}
void requestConsole(PF_InData& in,Param id) {
    if (!controller) throw std::runtime_error(tr("请启用 SpineAE 插件","Enable SpineAE"));
    action(*controller,effectLayerId(in),id);
}
void notifyConsoleTime(PF_InData& in,AEGP_LayerIDVal layer) noexcept {
    if (!controller || in.time_scale<=0) return;
    try { syncTime(*controller,layer?layer:effectLayerId(in),double(in.current_time)/in.time_scale); }
    catch (...) {}
}
#endif
}
