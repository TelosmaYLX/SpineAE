#include "console/console.h"
#include "model/labels.h"
#include <algorithm>
#include <cstring>

namespace sae::ae::console {
namespace {
A_Err sizes(AEGP_PanelRefcon ref,A_LPoint* points,A_long* n) {
    auto& app=*reinterpret_cast<Controller*>(ref);
    int dpi=app.main?int(GetDpiForWindow(app.main)):96;
    points[0].x=MulDiv(320,dpi,96); points[0].y=MulDiv(536,dpi,96);
    *n=1;
    return A_Err_NONE;
}
A_Err flyout(AEGP_PanelRefcon ref,AEGP_FlyoutMenuItem* items,A_long* n) {
    auto& state=reinterpret_cast<Controller*>(ref)->view->current();
    A_long count=0;
    auto add=[&](Command command,const char* label) {
        if (count<*n) items[count]={1,AEGP_FlyoutMenuMarkType_NORMAL,true,A_long(command)+1,
                                    reinterpret_cast<const A_u_char*>(label)};
        ++count;
    };
    add(Command::importFile,labels::importAnimation());
    if (state.rig) {
        add(Command::report,labels::textureReport());
        add(Command::guide,state.guides?tr("隐藏全部参考线","Hide all guides"):tr("显示全部参考线","Show all guides"));
    }
    if (!state.binding.file.empty()) add(Command::clear,tr("清除动画","Clear animation"));
    *n=count;
    return A_Err_NONE;
}
A_Err flyCommand(AEGP_PanelRefcon ref,AEGP_FlyoutMenuCmdID id) {
    auto& app=*reinterpret_cast<Controller*>(ref);
    auto& state=app.view->current();
    Request request{Command(id-1),state.layer};
    request.compId=state.compId;
    app.submit(std::move(request));
    return A_Err_NONE;
}
A_Err create(AEGP_GlobalRefcon ref,AEGP_CreatePanelRefcon ctx,AEGP_PlatformViewRef parent,AEGP_PanelH panel,
             AEGP_PanelFunctions1* functions,AEGP_PanelRefcon* context) {
    auto& app=*reinterpret_cast<Controller*>(ctx);
    try {
        Panels panels(app.basic,kAEGPPanelSuite,kAEGPPanelSuiteVersion1);
        SAE_CHECK(panels->AEGP_SetTitle(panel,reinterpret_cast<const A_u_char*>(effectName)));
        app.view=std::make_unique<panel::View>(parent,[&app](Request r){app.submit(std::move(r));});
        app.view->canEditBone=[&app](const BoneEdit& change) {
            try {
                auto& state=app.view->current();
                auto& targets=app.view->pickedTargets();
                project::Session h(app.basic,app.id);
                auto fx=project::Instance::find(h,h.resolve(state.layer,state.compId,false));
                if (!fx || targets.size()!=1) return false;
                project::editBone(*fx,targets.front().name,change,true);
                return true;
            } catch (const std::exception& e) {
                app.view->message(e.what());
                app.next=0;
                return false;
            }
        };
        functions->GetSnapSizes=sizes;
        functions->PopulateFlyout=flyout;
        functions->DoFlyoutCommand=flyCommand;
        *context=reinterpret_cast<AEGP_PanelRefcon>(&app);
        app.next=0;
        return A_Err_NONE;
    } catch (...) { return A_Err_GENERIC; }
}
A_Err command(AEGP_GlobalRefcon ref,AEGP_CommandRefcon ctx,AEGP_Command cmd,AEGP_HookPriority,
              A_Boolean handled,A_Boolean* done) {
    if (handled) return A_Err_NONE;
    auto& app=*reinterpret_cast<Controller*>(ctx);
    try {
        if (cmd==app.window) {
            Panels panels(app.basic,kAEGPPanelSuite,kAEGPPanelSuiteVersion1);
            SAE_CHECK(panels->AEGP_ToggleVisibility(panelId));
        } else if (cmd==app.import) {
            app.execute({Command::importFile});
        } else if (cmd==app.dispatch && !app.queue.empty()) {
            auto op=std::move(app.queue.front());
            app.queue.pop_front();
            bool seek=op.command==Command::seek;
            app.execute(std::move(op));
            if (seek) {
                if (app.view && app.view->animating() && !app.view->scrubbing()) app.updateTime();
                app.nextTime=GetTickCount64()+12;
                *done=true;
                return A_Err_NONE;
            }
        } else return A_Err_NONE;
        app.next=0;
    } catch (const std::exception& e) { app.notify(e.what(),true); }
    *done=true;
    return A_Err_NONE;
}
A_Err menus(AEGP_GlobalRefcon ref,AEGP_UpdateMenuRefcon ctx,AEGP_WindowType) {
    auto& app=*reinterpret_cast<Controller*>(ctx);
    try {
        Commands cmds(app.basic,kAEGPCommandSuite,kAEGPCommandSuiteVersion1);
        Panels panels(app.basic,kAEGPPanelSuite,kAEGPPanelSuiteVersion1);
        cmds->AEGP_EnableCommand(app.window);
        cmds->AEGP_EnableCommand(app.import);
        A_Boolean shown=false,front=false;
        panels->AEGP_IsShown(panelId,&shown,&front);
        cmds->AEGP_CheckMarkMenuCommand(app.window,shown && front);
    } catch (...) { return A_Err_GENERIC; }
    return A_Err_NONE;
}
// Selection, the playhead and files outside AE may change without a
// project edit. Never retain host handles between idle callbacks.
bool needsUpdate(Controller& app,ULONGLONG now) {
    project::Session h(app.basic,app.id);
    auto item=h.activeCompItem();
    A_long comp=0;
    A_Time time{};
    if (item) {
        SAE_CHECK(h.items->AEGP_GetItemID(item,&comp));
        SAE_CHECK(h.items->AEGP_GetItemCurrentTime(item,&time));
    }
    int layer=h.layerId(h.selected());
    bool timeline=app.view->animating(),locked=app.view->locked();
    Suite<AEGP_RenderSuite5> render(app.basic,kAEGPRenderSuite,kAEGPRenderSuiteVersion5);
    AEGP_TimeStamp stamp{};
    bool valid=!render->AEGP_GetCurrentTimestamp(&stamp);
    bool changed=!app.next || now>=app.nextFiles || layer!=app.lastActiveLayer || comp!=app.lastComp ||
        timeline!=app.lastTimeline || locked!=app.lastLock || !valid || !app.panelStamp ||
        std::memcmp(&*app.panelStamp,&stamp,sizeof(stamp)) ||
        (!app.previewing && (time.value!=app.lastTime.value || time.scale!=app.lastTime.scale));
    if (changed) {
        app.lastActiveLayer=layer;app.lastComp=comp;app.lastTime=time;
        app.lastTimeline=timeline;app.lastLock=locked;
        app.panelStamp=stamp;
        app.nextFiles=now+1500;
    }
    return changed;
}

A_Err idle(AEGP_GlobalRefcon ref,AEGP_IdleRefcon ctx,A_long* sleep) {
    auto& app=*reinterpret_cast<Controller*>(ctx);
    app.idleRequested=false;
    if (app.busy) return A_Err_NONE;
    struct Guard { bool& flag; ~Guard() { flag=false; } } guard{app.busy};
    app.busy=true;
    try {
        if (!app.receiver) app.connect();
        auto panel=app.view?app.view->window():nullptr;
        auto host=app.main && IsWindow(app.main)?app.main:mainWindow(app.basic);
        if (modalDialogOpen(host,panel)) return A_Err_NONE;
        if (takeWarmupMigration()) project::migrateWarmups(project::Session(app.basic,app.id));
        if (!app.queue.empty()) {
            Commands cmds(app.basic,kAEGPCommandSuite,kAEGPCommandSuiteVersion1);
            auto cmd=app.queue.front().command;
            if (cmd==Command::historyUndo || cmd==Command::historyRedo || cmd==Command::preview) {
                // Run AE's built-in command outside our own undoable dispatch, in submission order.
                constexpr AEGP_Command undo=16,redo=2035,playStop=10314;
                app.queue.pop_front();
                if (cmd==Command::preview) {
                    app.nextTime=0;
                    project::Session h(app.basic,app.id);
                    if (h.activeCompItem()) cmds->AEGP_DoCommand(playStop);
                } else {
                    app.next=0;
                    project::invalidateCompTags();
                    SAE_CHECK(cmds->AEGP_DoCommand(cmd==Command::historyUndo?undo:redo));
                }
            } else SAE_CHECK(cmds->AEGP_DoCommand(app.dispatch));
        }
        bool scrubbing=app.view && app.view->scrubbing();
        auto now=GetTickCount64();
        if (app.view && app.view->window() && IsWindowVisible(app.view->window())) {
            if (!app.view->animating()) app.previewing=false;
            if (!app.previewing && !scrubbing && app.view->takeFocusRequest() && app.view->guidePage()) {
                project::Session h(app.basic,app.id);
                auto& target=app.view->current();
                if (auto layer=h.resolve(target.layer,target.compId,false))
                    project::Comp(h,layer).selectEffect(layer);
            }
            if (scrubbing) {
                *sleep=0;
            } else {
                // AE may keep reporting preview mode across edits or still-frame
                // exports. Refresh lane data even then, without sampling it at playback FPS.
                bool refreshed=false;
                // Opening the timeline needs its lane data on the very next
                // idle turn, even if an unrelated page just refreshed.
                // A splitter drag only changes layout. Keep the clock live and defer full project reads.
                if (!app.view->resizingTracks() &&
                    (now>=app.next || app.lastTimeline!=app.view->animating() || app.lastLock!=app.view->locked())) {
                    bool light=app.view->animating() && app.view->current().binding.links.empty() &&
                        !app.view->current().binding.markerRevision;
                    if (needsUpdate(app,now)) {
                        app.next=0; // A failed full read must be retried.
                        app.update();refreshed=true;
                        app.nextTime=now+(app.previewing?12:33);
                    }
                    app.next=now+(app.previewing?500:light?100:350);
                }
                if (!refreshed && app.view->animating() && now>=app.nextTime) {
                    bool preview=app.previewing;
                    app.updateTime();
                    if (preview && !app.previewing) app.next=0;
                    app.nextTime=now+(app.previewing?12:33);
                }
                *sleep=std::min<A_long>(*sleep,app.previewing?1:app.view->animating()?2:6);
            }
        }
        if (!app.queue.empty()) *sleep=0;
    } catch (const std::exception& e) {
        if (app.view) app.view->message(e.what());
    }
    return A_Err_NONE;
}
A_Err death(AEGP_GlobalRefcon,AEGP_DeathRefcon ctx) {
    delete reinterpret_cast<Controller*>(ctx);
    return A_Err_NONE;
}
LRESULT CALLBACK receive(HWND wnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR context) {
    auto& app=*reinterpret_cast<Controller*>(context);
    if (msg==pickMessage) {
        if (w) {
            app.submit({Command::pickGuide,int(l),*reinterpret_cast<const std::vector<Target>*>(w)});
            return 0;
        }
        auto view=app.view.get();
        if (!view || !view->window() || !IsWindowVisible(view->window()) || !view->guidePage() || !view->current().rig ||
            view->current().layer!=int(l)) return 0;
        return reinterpret_cast<LRESULT>(static_cast<PickPanel*>(view));
    }
    if (msg==timeMessage) {
        auto view=app.view.get();
        if (!app.busy && !app.previewing && view && view->window() && IsWindowVisible(view->window()) &&
            view->animating() && !view->scrubbing() && view->current().layer==int(l) && view->current().rig) {
            double sec=0;
            std::memcpy(&sec,&w,sizeof(sec));
            view->syncTime(Playback::sequenceTime(sec,view->current().period));
        }
        return 0;
    }
    if (msg==actionMessage) {
        if (w>0 && w<Count && parameters[w-1].kind==Kind::mask) app.submit({Command::syncMasks,int(l)});
        else if (w>0 && w<Count && isTextureControl(Param(w))) app.submit({Command::syncTextures,int(l)});
        else if (guideControl(Param(w))) app.submit({Command::syncGuides,int(l)});
        else switch (w) {
        case FileButton: app.submit({Command::replace,int(l)});break;
        case ConsoleButton: app.submit({Command::show});break;
        case MasterButton: app.submit({Command::selectMaster,int(l)});break;
        }
        return 0;
    }
    return DefSubclassProc(wnd,msg,w,l);
}
}

void Controller::install() {
    loadLanguage();
    registerData(basic,id);
    util.emplace(basic,kAEGPUtilitySuite,kAEGPUtilitySuiteVersion6,true);
    Commands cmds(basic,kAEGPCommandSuite,kAEGPCommandSuiteVersion1);
    Panels panels(basic,kAEGPPanelSuite,kAEGPPanelSuiteVersion1);
    Suite<AEGP_RegisterSuite5> reg(basic,kAEGPRegisterSuite,kAEGPRegisterSuiteVersion5);
    SAE_CHECK(cmds->AEGP_GetUniqueCommand(&window));
    SAE_CHECK(cmds->AEGP_GetUniqueCommand(&import));
    SAE_CHECK(cmds->AEGP_GetUniqueCommand(&dispatch));
    SAE_CHECK(cmds->AEGP_InsertMenuCommand(window,commandText(panelName).c_str(),AEGP_Menu_WINDOW,AEGP_MENU_INSERT_SORTED));
    SAE_CHECK(cmds->AEGP_InsertMenuCommand(import,commandText(labels::importAnimation(),labels::importAnimationEn).c_str(),AEGP_Menu_IMPORT,AEGP_MENU_INSERT_AT_BOTTOM));
    for (auto cmd:{window,import,dispatch})
        SAE_CHECK(reg->AEGP_RegisterCommandHook(id,AEGP_HP_BeforeAE,cmd,command,reinterpret_cast<AEGP_CommandRefcon>(this)));
    SAE_CHECK(reg->AEGP_RegisterUpdateMenuHook(id,menus,reinterpret_cast<AEGP_UpdateMenuRefcon>(this)));
    SAE_CHECK(panels->AEGP_RegisterCreatePanelHook(id,panelId,create,reinterpret_cast<AEGP_CreatePanelRefcon>(this),false));
    SAE_CHECK(reg->AEGP_RegisterIdleHook(id,idle,reinterpret_cast<AEGP_IdleRefcon>(this)));
    SAE_CHECK(reg->AEGP_RegisterDeathHook(id,death,reinterpret_cast<AEGP_DeathRefcon>(this)));
}
void Controller::connect() {
    main=mainWindow(basic);
    if (!main) return;
    receiver=CreateWindowExW(0,L"STATIC",nullptr,0,0,0,0,0,HWND_MESSAGE,nullptr,GetModuleHandleW(nullptr),nullptr);
    SetWindowSubclass(receiver,receive,1,DWORD_PTR(this));
    SetPropW(main,consoleKey,receiver);
}
Controller::~Controller() {
    if (main && GetPropW(main,consoleKey)==receiver) RemovePropW(main,consoleKey);
    if (receiver) DestroyWindow(receiver);
    purgeSources();
}
}

extern "C" DllExport A_Err EntryPointFunc(SPBasicSuite* basic,A_long,A_long,AEGP_PluginID id,AEGP_GlobalRefcon* ref) {
    try {
        auto c=std::make_unique<sae::ae::console::Controller>(basic,id);
        c->install();
        *ref=reinterpret_cast<AEGP_GlobalRefcon>(c.release());
        return A_Err_NONE;
    } catch (...) { return A_Err_GENERIC; }
}
