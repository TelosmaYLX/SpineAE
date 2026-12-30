#include "panel/view.h"
#include "panel/popup.h"
#include "model/params.h"
#include <uxtheme.h>
#include <imm.h>
#include <shellapi.h>
#include "shared/text.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <objidl.h>
#include <gdiplus.h>

namespace sae::ae::panel {
namespace {
constexpr int levels[]={80,90,100,110,125,150};
template<class T>
void toggle(std::vector<T>& v,const T& t) {
    auto it=std::find(v.begin(),v.end(),t);
    if (it==v.end()) v.push_back(t); else v.erase(it);
}
}

LRESULT CALLBACK View::buttonProc(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data) {
    auto& view=*reinterpret_cast<View*>(data);
    if (msg==WM_MOUSEMOVE && view.hoveredButton!=w) {
        HWND previous=view.hoveredButton;
        view.hoveredButton=w;
        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,w,0};
        TrackMouseEvent(&track);
        if (previous) InvalidateRect(previous,nullptr,false);
        InvalidateRect(w,nullptr,false);
    } else if (view.hoveredButton==w && (msg==WM_MOUSELEAVE || msg==WM_CANCELMODE || msg==WM_NCDESTROY ||
               ((msg==WM_ENABLE || msg==WM_SHOWWINDOW) && !wp))) {
        view.hoveredButton=nullptr;
        if (msg!=WM_NCDESTROY) InvalidateRect(w,nullptr,false);
    }
    if (msg==WM_KEYDOWN && (wp==VK_ESCAPE || wp==VK_SPACE || (wp=='Z' && GetKeyState(VK_CONTROL)<0))) {
        auto list=GetDlgItem(GetParent(w),List);
        if (wp==VK_SPACE) {
            if (!(lp&(1L<<30)) && GetKeyState(VK_CONTROL)>=0 && GetKeyState(VK_SHIFT)>=0)
                SendMessageW(GetParent(w),previewButton,0,0);
        } else SendMessageW(list,msg,wp,lp);
        return 0;
    }
    if ((msg==WM_CHAR || msg==WM_KEYUP) && wp==VK_SPACE) return 0;
    // drawControl fills the entire button. The native erase would expose COLOR_BTNFACE first.
    if (msg==WM_ERASEBKGND) return TRUE;
    return DefSubclassProc(w,msg,wp,lp);
}

std::wstring View::windowText(HWND hwnd) {
    std::wstring s(GetWindowTextLengthW(hwnd)+1,L'\0');
    s.resize(GetWindowTextW(hwnd,s.data(),int(s.size())));
    return s;
}
int View::preferredZoom() {
    int value=100;
    DWORD size=sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER,preferences,L"Zoom",RRF_RT_REG_DWORD,nullptr,&value,&size);
    return std::find(std::begin(levels),std::end(levels),value)!=std::end(levels)?value:100;
}
bool View::preferredFrames() {
    DWORD value=0,size=sizeof(value);
    RegGetValueW(HKEY_CURRENT_USER,preferences,L"TimeUnit",RRF_RT_REG_DWORD,nullptr,&value,&size);
    return value==1;
}
void View::setShowFrames(bool frames) {
    if (showFrames==frames) return;
    showFrames=frames;
    showClipProps();showMix();
    if (root) {
        InvalidateRect(get(List),nullptr,false);
        InvalidateRect(root,nullptr,false);
    }
}
std::wstring View::formatTime(double value,bool unit) const {
    auto frame=currentLane().frame;
    if (showFrames && frame>0) {
        long long n=std::llround(value/frame);
        return std::to_wstring(n)+(unit?L" f":L"");
    }
    wchar_t buf[32]{};
    std::swprintf(buf,std::size(buf),unit?L"%.2f s":L"%.4g",value);
    return buf;
}
double View::parseTime(const wchar_t* text,bool& ok) const {
    wchar_t* end=nullptr;
    double value=std::wcstod(text,&end);
    ok=end!=text && !*end && std::isfinite(value);
    if (ok && showFrames && currentLane().frame>0) value*=currentLane().frame;
    return value;
}
RECT View::unitRect() const {
    auto r=strip();
    auto bar=rangeBar();
    return {px(4),bar.track.bottom,r.left-px(6),r.top};
}
View::View(HWND parent,Submit callback,int percent)
    : container(parent),submit([this,send=std::move(callback)](Request r) {
        r.compId=state.compId;
        send(std::move(r));
    }),showFrames(preferredFrames()),zoom(percent) {
    auto child=[](HWND parent,const wchar_t* cls,const wchar_t* title,DWORD style,int id) {
        auto w=CreateWindowExW(0,cls,title,WS_CHILD|style,0,0,1,1,parent,
                               reinterpret_cast<HMENU>(INT_PTR(id)),GetModuleHandleW(nullptr),nullptr);
        if (!w) throw std::runtime_error(tr("无法创建控制台","Cannot create panel"));
        return w;
    };
    root=child(container,L"STATIC",L"",WS_CLIPCHILDREN|WS_CLIPSIBLINGS,0);
    try {
        tips=CreateWindowExW(WS_EX_TOPMOST,TOOLTIPS_CLASS,nullptr,WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,
                                   0,0,0,0,root,nullptr,GetModuleHandleW(nullptr),nullptr);
        SetWindowTheme(tips,L"",L"");
        SendMessageW(tips,TTM_SETTIPBKCOLOR,theme::field,0);
        SendMessageW(tips,TTM_SETTIPTEXTCOLOR,theme::text,0);
        auto addTip=[&](HWND w,const wchar_t* text) {
            TOOLINFOW ti{TTTOOLINFOW_V2_SIZE};
            ti.uFlags=TTF_IDISHWND|TTF_SUBCLASS;
            ti.hwnd=root; ti.uId=UINT_PTR(w); ti.lpszText=const_cast<wchar_t*>(text);
            SendMessageW(tips,TTM_ADDTOOLW,0,LPARAM(&ti));
        };
        auto button=[&](Id id,const wchar_t* label,bool tooltip=false) {
            auto w=controls[id-Import]=child(root,L"BUTTON",label,WS_TABSTOP|BS_OWNERDRAW,id);
            SetWindowSubclass(w,buttonProc,0,DWORD_PTR(this));
            if (tooltip) addTip(w,label);
        };
        button(Import,tr(L"导入",L"Import"));
        button(Relink,labels::relink());
        button(LockTarget,tr(L"锁定或解锁当前编辑图层",L"Lock or unlock the target layer"),true);
        controls[Search-Import]=child(root,L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,Search);
        for (auto& page:tabs) button(page.id,page.label);
        for (auto& tool:tools) button(tool.id,tool.tip,true);
        button(BoneAxes,axesLabel());
        addTip(get(BoneAxes),tr(L"切换世界与本地坐标",L"Switch between world and local axes"));
        controls[List-Import]=child(root,L"LISTBOX",L"",WS_TABSTOP|LBS_OWNERDRAWFIXED|
                                   LBS_NOINTEGRALHEIGHT|LBS_HASSTRINGS|LBS_NOTIFY,List);
        button(Rotate,tr(L"旋转",L"Rot."));button(ScaleInherit,tr(L"缩放",L"Scale"));button(ThreeD,L"3D");
        button(Create,tr(L"烘焙骨骼",L"Bake"));button(ControlBone,labels::createControl());
        button(ClearSearch,tr(L"清空搜索",L"Clear search"),true);
        controls[Cycles-Import]=child(root,L"EDIT",L"",WS_TABSTOP|ES_CENTER|ES_NUMBER|ES_AUTOHSCROLL,Cycles);
        SendMessageW(get(Cycles),EM_SETLIMITTEXT,8,0);
        button(AddLane,tr(L"添加叠加轨",L"Add track"),true);
        button(TimelineRange,tr(L"全览 / 恢复上次缩放范围（单击中键）",L"Fit / restore previous time range (middle click)"),true);
        button(WideTimeline,labels::floatingTimeline(),true);
        button(MainSnap,tr(L"主轨吸附 (P)：拖到主轨空白处自动紧贴前段，消除空隙",L"Main track snap (P): pulls clips in main-track gaps to the previous clip"),true);
        button(AutoSnap,tr(L"自动吸附 (N)：靠近接缝、跨轨边界和整轮时自动对齐",L"Auto snap (N): aligns near seams, other tracks, and whole cycles"),true);
        button(MainLane,tr(L"主轨",L"Main"));
        for (size_t n=1;n<std::size(laneIds);++n) {
            button(laneIds[n],(tr(L"叠加 ",L"T")+std::to_wstring(n)).c_str());
            button(Id(Enable1+n-1),tr(L"启用或关闭叠加轨",L"Toggle track"),true);
            button(Id(Close1+n-1),tr(L"收起空轨道",L"Hide empty track"),true);
        }
        controls[MixEdit-Import]=child(root,L"EDIT",L"",WS_TABSTOP|ES_CENTER|ES_AUTOHSCROLL,MixEdit);
        SendMessageW(get(MixEdit),EM_SETLIMITTEXT,8,0);
        for (auto id:{InEdit,RateEdit,FadeEdit}) {
            controls[id-Import]=child(root,L"EDIT",L"",WS_TABSTOP|ES_CENTER|ES_AUTOHSCROLL,id);
            SendMessageW(get(id),EM_SETLIMITTEXT,8,0);
        }
        for (auto& field:fieldTips) addTip(get(field.id),field.tip);
        button(Apply,L"");button(ResetSkins,labels::resetSkins());
        button(KeySkin,tr(L"添加关键帧",L"Add Keyframe"));
        addTip(get(KeySkin),tr(L"为所选皮肤打帧，未选择时记录当前外观",L"Keyframe the selected skins or the current look if none are selected"));
        button(WriteMarkers,L"");
        addTip(get(WriteMarkers),L"");
        button(ArrangeAudio,L"");
        addTip(get(ArrangeAudio),tr(L"按触发时间排布所选事件的音效图层。未选择时排布全部",L"Place selected audio event layers at their trigger times, or all if none are selected"));
        button(ClearMarkers,L"");
        addTip(get(ClearMarkers),tr(L"清除所选事件的标记。未选择时清除当前图层所有由 Spine 写入的事件标记",L"Remove selected Spine event markers, or all Spine event markers on this layer if none are selected"));
        button(AddCut,labels::addSplit());button(MergeViews,tr(L"合并全部",L"Merge all"));
        button(ReplaceTexture,tr(L"替换贴图",L"Replace"));button(ClearTexture,labels::restoreTexture());
        button(BindControl,tr(L"绑定",L"Bind"));button(UnbindControl,labels::unbindConstraint());
        button(Refresh,tr(L"重新烘焙",L"Rebake"));button(UnbindBone,labels::unbindBone());
    } catch (...) { DestroyWindow(root);throw; }
    Gdiplus::GdiplusStartupInput init;
    Gdiplus::GdiplusStartup(&graphics,&init,nullptr);
    editBrush=CreateSolidBrush(field);
    listBrush=CreateSolidBrush(background);
    for (auto w:{container,root,get(List),get(Search),get(MixEdit),get(Cycles),get(InEdit),get(RateEdit),get(FadeEdit)})
        SetWindowSubclass(w,relay,UINT_PTR(this),DWORD_PTR(this));
    for (auto id:{Cycles,MixEdit,InEdit,RateEdit,FadeEdit}) ImmAssociateContext(get(id),nullptr);
    resize();
    layout();
    DragAcceptFiles(root,TRUE);
    ShowWindow(root,SW_SHOWNA);
}
View::~View() {
    if (container) RemoveWindowSubclass(container,relay,UINT_PTR(this));
    editing=nullptr;
    if (root) DestroyWindow(root);
    if (editor) DestroyWindow(editor);
    if (dockHint) DestroyWindow(dockHint);
    clearSymbols();
    for (auto bitmap:buffers) DeleteObject(bitmap);
    DeleteObject(editBrush);DeleteObject(listBrush);
    DeleteObject(font);DeleteObject(strong);DeleteObject(detailFont);DeleteObject(numberFont);
    Gdiplus::GdiplusShutdown(graphics);
}
void View::settings() {
    Menu menu;
    constexpr int continuous=1,check=2,relink=3,zh=5,en=6,workArea=7,simplify=8,collect=9,autoImport=10,warmup=11;
    menu.add(MF_STRING,check,tr(L"检查工程素材",L"Check project assets"));
    menu.add(MF_STRING,relink,tr(L"批量重定位",L"Relink assets"));
    menu.add(MF_STRING,collect,labels::importAssets());
    menu.add(MF_SEPARATOR,0,nullptr);
    bool autoImportOn=autoImportMedia();
    menu.add(autoImportOn?MF_CHECKED:MF_STRING,autoImport,tr(L"素材自动导入 AE",L"Auto-import assets to AE"));
    auto options=bakeOptions();
    menu.add(options.workArea?MF_CHECKED:MF_STRING,workArea,tr(L"仅烘焙 AE 工作区",L"Bake AE work area only"));
    menu.add(options.simplify?MF_CHECKED:MF_STRING,simplify,tr(L"自动精简烘焙关键帧",L"Simplify baked keyframes"));
    auto cycles=[](int n){return std::to_wstring(n)+tr(L" 个循环",n==1?L" cycle":L" cycles");};
    if (state.rig && !state.rig->physics.empty()) {
        menu.add(state.binding.continuousPhysics?MF_CHECKED:MF_STRING,continuous,tr(L"连续物理（当前图层）",L"Continuous physics (this layer)"));
        int count=state.binding.warmupCycles;
        auto mode=count?cycles(count):tr(L"按秒",L"Seconds");
        menu.add(MF_STRING,warmup,(tr(L"物理预热 · ",L"Physics warm-up · ")+mode+L"…").c_str());
    }
    menu.add(MF_SEPARATOR,0,nullptr);
    auto selected=preferredLanguage();
    menu.add(selected==Language::chinese?MF_CHECKED:MF_STRING,zh,L"简体中文（重启 AE）");
    menu.add(selected==Language::english?MF_CHECKED:MF_STRING,en,L"English (restart AE)");
    menu.add(MF_SEPARATOR,0,nullptr);
    menu.add(MF_DISABLED,0,tr(L"界面缩放",L"UI scale"));
    for (int level:levels) {
        auto label=std::to_wstring(level)+(level==100?tr(L"%（跟随系统）",L"% (system)"):L"%");
        menu.add(level==zoom?MF_CHECKED:MF_STRING,level,label.c_str());
    }
    RECT r{};GetWindowRect(get(Settings),&r);
    int choice=menu.show(root,{r.right,r.bottom},true);
    if (hoveredButton==get(Settings)) {
        POINT p{};GetCursorPos(&p);
        if (!PtInRect(&r,p)) { hoveredButton=nullptr;InvalidateRect(get(Settings),nullptr,false); }
    }
    if (choice==zh || choice==en) {
        DWORD value=choice==en;
        if (RegSetKeyValueW(HKEY_CURRENT_USER,preferences,L"Language",REG_DWORD,&value,sizeof(value))!=ERROR_SUCCESS)
            message(tr("无法保存语言设置","Cannot save language preference"));
        else if (bool(value)!=(language==Language::english))
            message(tr("重启 After Effects 后切换语言","Restart After Effects to change the language"));
        return;
    }
    if (choice==check) {send(Command::checkFiles);return;}
    if (choice==relink) {send(Command::relinkFiles);return;}
    if (choice==collect) {send(Command::collectFiles);return;}
    if (choice==autoImport) {
        DWORD value=!autoImportOn;
        if (RegSetKeyValueW(HKEY_CURRENT_USER,preferences,L"AutoImportMedia",REG_DWORD,&value,sizeof(value))!=ERROR_SUCCESS)
            message(tr("无法保存导入设置","Cannot save import setting"));
        return;
    }
    if (choice==workArea || choice==simplify) {
        DWORD value=choice==workArea?!options.workArea:!options.simplify;
        auto key=choice==workArea?L"BakeWorkArea":L"SimplifyBake";
        if (RegSetKeyValueW(HKEY_CURRENT_USER,preferences,key,REG_DWORD,&value,sizeof(value))!=ERROR_SUCCESS)
            message(tr("无法保存烘焙设置","Cannot save bake settings"));
        return;
    }
    if (choice==continuous) {send(Command::continuousPhysics);return;}
    if (choice==warmup) {
        Menu modes;
        int current=state.binding.warmupCycles;
        modes.add(!current?MF_CHECKED:0,1,tr(L"按秒（效果控件）",L"Seconds (Effect Controls)"));
        modes.add(MF_SEPARATOR,0,nullptr);
        for (int i=1;i<=maxWarmupCycles;++i)
            modes.add(current==i?MF_CHECKED:0,i+1,cycles(i).c_str());
        int count=modes.show(root,{r.right,r.bottom},true)-1;
        if (count>=0 && count!=current) {
            Request request{Command::warmupCycles,state.layer};
            request.passes=count;
            submit(std::move(request));
        }
        return;
    }
    if (!choice || choice==zoom) return;
    setZoom(choice);
    RegSetKeyValueW(HKEY_CURRENT_USER,preferences,L"Zoom",REG_DWORD,&zoom,sizeof(zoom));
}
void View::setZoom(int percent) {
    zoom=percent;
    layout();
}
void View::buttons(bool selection) {
    if (tab()==Order) layerButtons();
    if (tab()==Events) {
        bool all=selectedEvents.empty();
        auto write=all?tr(L"写入全部标记",L"Write all markers"):tr(L"写入所选标记",L"Write selected");
        if (state.eventsDirty) write=all?tr(L"更新全部 *",L"Update all *"):tr(L"更新所选 *",L"Update selected *");
        SetWindowTextW(get(WriteMarkers),write);
        SetWindowTextW(get(ArrangeAudio),all?tr(L"排布全部音效",L"All audio"):tr(L"排布所选音效",L"Selected audio"));
        SetWindowTextW(get(ClearMarkers),all?tr(L"清除全部标记",L"Clear all markers"):tr(L"清除所选标记",L"Clear selected"));
    }
    syncSearch();
    showCycles();
    showClipProps();
    auto n=std::count_if(selected.begin(),selected.end(),[&](auto& t){return !state.bound(t);});
    auto points=std::count_if(selected.begin(),selected.end(),[](auto& t){return !t.slot.empty();});
    auto action=!points?tr(L"烘焙骨骼",L"Bake"):size_t(points)==selected.size()?tr(L"烘焙点附件",L"Bake points"):tr(L"烘焙所选",L"Bake");
    auto title=std::wstring(action)+L" ("+std::to_wstring(n)+L")";
    SetWindowTextW(get(Create),title.c_str());
    EnableWindow(get(Create),n>0);
    // An empty target list means rebake everything. Never broaden a filtered selection to the whole rig.
    bool allBaked=!searching && (scope==Scope::bones || scope==Scope::linked) && !state.binding.links.empty();
    EnableWindow(get(Refresh),bonePage() && (selected.empty()?allBaked:size_t(n)<selected.size()));
    SetWindowTextW(get(Refresh),state.dirty?tr(L"重新烘焙 *",L"Rebake *"):tr(L"重新烘焙",L"Rebake"));
    showMix();
    auto& currentSkins=state.currentSkins();
    if (tab()==Skins) {
        auto label=tr(L"应用皮肤",L"Apply")+std::wstring(L" (")+std::to_wstring(skins.size())+L")";
        SetWindowTextW(get(Apply),label.c_str());
    }
    EnableWindow(get(Apply),!skins.empty() && skins!=currentSkins);
    EnableWindow(get(ResetSkins),!skins.empty() || !currentSkins.empty());
    EnableWindow(get(KeySkin),bool(state.rig));
    uncontrolledBones.clear();
    controlledBones.clear();
    for (auto& target:selected) {
        if (!target.slot.empty()) continue;
        auto& names=state.boneDriverSlot(target.name)<0?uncontrolledBones:controlledBones;
        names.push_back(target.name);
    }
    EnableWindow(get(ControlBone),!uncontrolledBones.empty());
    EnableWindow(get(UnbindBone),!controlledBones.empty());
    constraintButtons();
    if (!selection)
        for (auto w:controls) if (w!=get(Search)) InvalidateRect(w,nullptr,false);
    InvalidateRect(root,nullptr,false);
}

void View::syncTime(double time) {
    if (time==currentLane().now) return;
    auto old=playhead(currentLane().now);
    int before=currentLane().current();
    for (auto& lane:state.lanes) lane.setTime(time);
    if (!root || !animating()) return;
    if (currentLane().current()!=before) {
        showCycles();showClipProps();showMix();
        InvalidateRect(get(List),nullptr,false);
        invalidateTimeline();
    } else {
        auto next=playhead(time);
        if (EqualRect(&old,&next)) return;
        if (!IsRectEmpty(&old)) InvalidateRect(root,&old,false);
        if (!IsRectEmpty(&next)) InvalidateRect(root,&next,false);
    }
}

void View::update(ConsoleState next) {
    if (state.retained!=next.retained) {
        state.retained=next.retained;
        if (root) InvalidateRect(get(Search),nullptr,false);
    }
    bool sameLayer=state.compId==next.compId && state.layer==next.layer;
    bool changed=!sameLayer || state.binding.file.empty()!=next.binding.file.empty();
    bool replace=sameLayer && (state.binding.file!=next.binding.file || state.binding.skeleton!=next.binding.skeleton);
    if (changed) pinned=false;
    if (changed || state.layerName!=next.layerName || state.version!=next.version || replace) {
        state.version=next.version;
        state.layerName=next.layerName;
        InvalidateRect(get(LockTarget),nullptr,false);
    }
    bool source=changed || replace || state.revision!=next.revision || state.binding.generation!=next.binding.generation ||
                bool(state.rig)!=bool(next.rig);
    if (source) {
        hasAudio=next.rig && std::any_of(next.rig->actions.begin(),next.rig->actions.end(),[](const Action& a) {
            return std::any_of(a.events.begin(),a.events.end(),[](const Event& e){return !e.values.audio.empty();});
        });
    }
    auto& links=next.binding.links;
    bool bindings=!std::equal(links.begin(),links.end(),state.binding.links.begin(),state.binding.links.end(),
                              [](auto& a,auto& b){return a.target==b.target;});
    bool splitChanged=state.binding.parts!=next.binding.parts;
    bool skinsChanged=state.currentSkins()!=next.currentSkins() || state.skinKeyed!=next.skinKeyed;
    bool visChanged=state.binding.soloSlots!=next.binding.soloSlots ||
                    state.currentHidden()!=next.currentHidden() || state.visKeyed!=next.visKeyed;
    if (bonePage() && (next.guides&ae::Bones) && state.binding.boneDrivers!=next.binding.boneDrivers && selected.size()==1 &&
        selected.front().slot.empty() && next.boneDriverSlot(selected.front().name)>=0) focusRequested=true;
    bool texturesChanged=state.binding.textureReplaces!=next.binding.textureReplaces || state.slotTextures!=next.slotTextures;
    bool driversChanged=state.binding.ikDrivers!=next.binding.ikDrivers ||
                        state.binding.sliderDrivers!=next.binding.sliderDrivers ||
                        state.binding.pathDrivers!=next.binding.pathDrivers ||
                        state.binding.transformDrivers!=next.binding.transformDrivers ||
                        state.binding.boneDrivers!=next.binding.boneDrivers;
    if (!source && !splitChanged && !bindings && !skinsChanged && !visChanged && !driversChanged && !texturesChanged &&
        state.binding.media==next.binding.media &&
        state.period==next.period &&
        state.binding.continuousPhysics==next.binding.continuousPhysics &&
        state.binding.warmupCycles==next.binding.warmupCycles &&
        state.error==next.error &&
        state.eventsDirty==next.eventsDirty && state.dirty==next.dirty && state.guides==next.guides) {
        if (state.lanes==next.lanes) return;
    }
    if (tipTrack>=0 && (source || (tipTrack<int(state.lanes.size()) && state.lanes[tipTrack].clips!=next.lanes[tipTrack].clips) ||
        currentLane().start!=next.lanes[activeTrack].start || currentLane().end!=next.lanes[activeTrack].end))
        hideClipTip();
    auto& lane=next.lanes[activeTrack];
    bool targetChanged=dragState.replacing && dragState.valid && state.lanes[dropTrack].clips!=next.lanes[dropTrack].clips;
    if (dragState.kind!=Gesture::none && (source || targetChanged || currentLane().clips!=lane.clips ||
        currentLane().start!=lane.start || currentLane().end!=lane.end)) ReleaseCapture();
    bool followEdit=false;
    if (source || currentLane().clips!=lane.clips) clipAnchor.reset();
    if (pendingGroup || !group.empty() || dragState.kind==Gesture::box) {
        for (size_t n=0;n<state.lanes.size();++n) {
            if (source || next.lanes[n].clips!=state.lanes[n].clips) {
                if (dragState.kind==Gesture::box || dragState.kind==Gesture::batch) ReleaseCapture();
                group.clear();clipFocus=false;clipAnchor.reset();
                if (!source && pendingGroup && std::all_of(pendingGroup->changes.begin(),pendingGroup->changes.end(),
                    [&](auto& c){
                        auto& actual=next.lanes[c.track].clips;
                        return std::equal(actual.begin(),actual.end(),c.after.begin(),c.after.end(),
                            [](auto& a,auto& b){return a.name==b.name && std::abs(a.at-b.at)<1e-5;});
                    })) {
                    selectClips(pendingGroup->selection,false);
                    followEdit=selectedClip>=0;
                }
                pendingGroup.reset();
                break;
            }
        }
    }
    if (changed && root && state.rig && !replace) {
        if (searchPending) rebuild();
        rememberPage();
    }
    if (changed) {selectedClip=-2;clipFocus=timelineKeys=false;viewport={};lastDetail={};}
    if (source && (GetFocus()==get(MixEdit) || GetFocus()==get(Cycles) || GetFocus()==get(InEdit) ||
        GetFocus()==get(RateEdit) || GetFocus()==get(FadeEdit))) { editing=nullptr;SetFocus(get(List)); }
    if (source) { focusRequested=false;selected.clear(); constraints.clear(); constraintBones.clear(); }
    if (changed) {
        openTracks={true};
        activeTrack=0;
        status.clear();
    }
    if (source || skinsChanged) skins=next.currentSkins();
    if (source) { actions.clear();selectedEvents.clear(); }
    if ((source || visChanged || splitChanged) && sweepFirst>=0 && GetCapture()==get(List)) ReleaseCapture();
    if (source || splitChanged) {
        if (draggingPart>=0 && GetCapture()==get(List)) ReleaseCapture();
        slots.clear();
    }
    bool relayout=source || (tab()==Events && state.eventsDirty!=next.eventsDirty) || (splitChanged && tab()==Order) || (driversChanged && tab()==Constraints);
    for (size_t n=1;n<openTracks.size();++n) {
        bool empty=next.lanes[n].clips.empty();
        bool wasOpen=openTracks[n];
        if (!empty || next.binding.keyedStart[n]) openTracks[n]=true;
        else if (state.binding.keyedStart[n]) {
            openTracks[n]=false;
            if (activeTrack==n) activeTrack=0;
        }
        if (wasOpen!=openTracks[n] || (openTracks[n] && empty!=state.lanes[n].clips.empty())) relayout=true;
    }
    state=std::move(next);
    if (!root) return;
    if (replace) tree()={};
    if (changed || replace) restorePage(pageScope(scope));
    if (followEdit) revealClip(selectedClip);
    if (source || (bindings && scope==Scope::linked) || (driversChanged && (scope==Scope::controlled || scope==Scope::boundConstraints)) ||
        (splitChanged && scope==Scope::layeredSlots) || (texturesChanged && scope==Scope::replacedSlots))
        rebuild(!changed && !replace);
    if (relayout) layout();
    else buttons();
    if ((changed || replace) && state.rig) scrollTo(scrollPosition());
}
void View::message(std::string text) {
    status=std::move(text);
    if (!root) return;
    if (!status.empty()) SetTimer(root,1,3200,nullptr);
    if (buttonFooter()) layout();
    InvalidateRect(root,nullptr,false);
}
bool View::listsTarget(const Target& target) const {
    return std::any_of(data.begin(),data.end(),[&](const Row& row){return row.pin() && row.target==target;});
}
void View::rebuild(bool preserve) {
    KillTimer(root,2);searchPending=false;
    hideClipTip();
    listMouse.reset();
    auto& page=pageState();
    auto query=windowText(get(Search));
    bool edited=query!=page.query;
    if (edited) {
        if (page.query.empty()) rememberPage();
        page.query=std::move(query);
        page.resultTop=0;
        page.folded.clear();
    }
    data=rows(state,scope,utf8(page.query));
    searching=!page.query.empty() || scope==Scope::boundConstraints;
    if (tab()==Events && searching) {
        selectedEvents.erase(std::remove_if(selectedEvents.begin(),selectedEvents.end(),[&](const auto& name) {
            return std::none_of(data.begin(),data.end(),[&](const Row& row){return row.target.name==name;});
        }),selectedEvents.end());
    }
    if (bonePage() && (searching || scope!=Scope::bones)) {
        selected.erase(std::remove_if(selected.begin(),selected.end(),[&](const Target& target) {
            return !listsTarget(target);
        }),selected.end());
    }
    if (scope==Scope::boundConstraints) {
        constraints.erase(std::remove_if(constraints.begin(),constraints.end(),[&](auto& key) {
            return state.constraintSlot(key.first,key.second)<0;
        }),constraints.end());
        constraintBones=state.drivenBones(constraints);
    }
    if (scope==Scope::constraints && !searching)
        for (auto& row:data) if (row.parent<0 && tree().groups.insert(row.kind).second)
            tree().folded.emplace(row.kind,row.target.name);
    if (slotPage()) {
        if ((sweepFirst>=0 || draggingPart>=0) && GetCapture()==get(List)) ReleaseCapture();
        if (!page.query.empty()) slots.clear();
        else if (scope!=Scope::order)
            slots.erase(std::remove_if(slots.begin(),slots.end(),[&](auto& name){
                return !matchesSlotFilter(state,scope,name);
            }),slots.end());
    }
    flatten(preserve && !edited);
    if (edited && page.query.empty()) scrollTo(scrollPosition());
    buttons();
    InvalidateRect(get(Search),nullptr,true);
}
void View::flatten(bool preserve) {
    anchor=-1;
    auto list=get(List);
    auto top=preserve?SendMessageW(list,LB_GETTOPINDEX,0,0):0;
    SendMessageW(list,WM_SETREDRAW,false,0);
    SendMessageW(list,LB_RESETCONTENT,0,0);
    visible.clear();
    std::vector<std::vector<int>> children(data.size()+1);
    for (size_t i=0;i<data.size();++i) children.at(data[i].parent+1).push_back(int(i));
    bool branches=false;
    auto walk=[&](auto& self,int parent,int depth)->void {
        for (int i:children[parent+1]) {
            auto& row=data[i];
            int branch=int(children[i+1].size());
            branches|=branch!=0;
            visible.push_back({i,depth,branch});
            auto name=wide(row.target.name);
            SendMessageW(list,LB_ADDSTRING,0,LPARAM(name.c_str()));
            if (branch && !folds().count({row.kind,row.target.name})) self(self,i,depth+1);
        }
    };
    walk(walk,-1,0);
    if (top>0 && !visible.empty()) SendMessageW(list,LB_SETTOPINDEX,std::min<int>(int(top),int(visible.size()-1)),0);
    SendMessageW(list,WM_SETREDRAW,true,0);
    EnableWindow(get(Expand),branches);EnableWindow(get(Collapse),branches);
    InvalidateRect(list,nullptr,false);
}
void View::send(Command cmd,std::vector<std::string> names) {
    // Selecting a control must not also refocus the master effect on the next idle.
    if (cmd==Command::selectBoneControl || cmd==Command::selectControl) focusRequested=false;
    submit({cmd,state.layer,selected,inherit,std::move(names),0,0,activeTrack});
}
bool View::constraintPicked(const Row& row) const {
    return constraintPage() && row.parent>=0 &&
        std::find(constraints.begin(),constraints.end(),ConstraintKey{row.kind,row.target.name})!=constraints.end();
}
void View::constraintButtons() {
    if (!constraintPage() || !state.rig) return;
    toBind.clear();toUnbind.clear();ikControls.clear();
    for (auto& key:constraints) {
        auto& [kind,name]=key;
        if (kind!=Node::ik && !effectConstraint(kind)) continue;
        bool bound=state.constraintSlot(kind,name)>=0;
        (bound?toUnbind:toBind).push_back(key);
        if (bound && kind==Node::ik) ikControls.push_back(name);
    }
    EnableWindow(get(BindControl),!toBind.empty());
    EnableWindow(get(UnbindControl),!toUnbind.empty());
}
void View::selectIKControls() {
    if (ikControls.empty()) return;
    send(Command::selectControl,ikControls);
}
void View::requestConstraints(bool bind,SaBoneMode mode) {
    Request request{bind?Command::bindConstraints:Command::unbindConstraints,state.layer};
    request.constraints=bind?toBind:toUnbind;
    request.boneMode=mode;
    if (request.constraints.empty()) return;
    if (bind && std::any_of(toBind.begin(),toBind.end(),[](auto& k){return k.first==Node::ik;}))
        focusRequested=false;
    submit(std::move(request));
}
void View::requestBoneControls(SaBoneMode mode) {
    Request req{Command::bindBone,state.layer};
    req.names=uncontrolledBones;
    req.boneMode=mode;
    submit(std::move(req));
}
void View::appendActions() {
    if (actions.empty() || (!currentLane().enabled && !currentLane().clips.empty())) return;
    group.clear();selectedClip=-2;
    send(Command::append,actions);
}
bool View::canReplace(size_t track,int index) const {
    auto& lane=state.lanes[track];
    return index>=0 && index<int(lane.clips.size()) && lane.contains(lane.clips[index].at) &&
           actions.size()==1 && actions.front()!=lane.clips[index].name;
}
void View::rememberPage() {
    pageState().filter=scope;
    scrollPosition()=int(SendMessageW(get(List),LB_GETTOPINDEX,0,0));
}
void View::restorePage(Scope page) {
    auto& saved=tree().pages[page];
    scope=saved.filter.value_or(page);
    changing=true;SetWindowTextW(get(Search),saved.query.c_str());changing=false;
}
void View::click(Id id) {
    if (searchPending && id!=ClearSearch) rebuild();
    for (size_t n=0;n<std::size(laneIds);++n) if (id==laneIds[n]) { chooseTrack(n);SetFocus(get(List));timelineKeys=true;return; }
    for (auto& page:tabs) if (page.id==id) {
        if (pageScope(scope)==page.scope) return;
        if (editor) dockEditor();
        rememberPage();
        restorePage(page.scope);
        if (id==Order) slots.clear();
        if (id==Order || id==Constraints) focusRequested=true;
        status.clear();rebuild();layout();scrollTo(scrollPosition());return;
    }
    for (auto& tool:tools) if (tool.id==id && tool.filter!=Scope::bones) {
        auto page=pageScope(scope);
        rememberPage();
        scope=scope==tool.filter?page:tool.filter;
        pageState().resultTop=0;
        pageState().folded.clear();
        rebuild();
        scrollTo(scrollPosition());
        return;
    }
    switch (id) {
    case Import: send(state.layer?Command::replace:Command::importFile);break;
    case Replace: send(Command::replace);break;
    case Relink: send(Command::relink);break;
    case BoneAxes:
        localAxes=!localAxes;
        SetWindowTextW(get(BoneAxes),axesLabel());
        InvalidateRect(get(BoneAxes),nullptr,false);
        break;
    case LockTarget:
        pinned=!pinned;
        InvalidateRect(get(LockTarget),nullptr,false);
        break;
    case Reload: send(Command::reload);break;
    case Expand:case Collapse:
        for (auto& row:data) if (!row.folder()) folds().erase({row.kind,row.target.name});
        if (id==Collapse) for (auto& row:data) if (row.parent>=0) {
            auto& parent=data[row.parent];
            folds().emplace(parent.kind,parent.target.name);
        }
        flatten(false);break;
    case Settings: settings();break;
    case ArrangeAudio:
        if (tab()==Events && hasAudio) send(Command::arrangeAudio,selectedEvents);
        break;
    case ClearMarkers:
        if (tab()==Events) send(Command::clearMarkers,selectedEvents);
        break;
    case WriteMarkers:
        if (tab()==Events) send(Command::events,selectedEvents);
        break;
    case AddCut: addParts(false);break;
    case MergeViews:
        if (tab()==Order) editParts({});
        break;
    case ReplaceTexture:
        if (tab()==Order && slots.size()==1) send(Command::replaceSlotTexture,{slots.front()});
        break;
    case ClearTexture:
        if (tab()==Order && std::any_of(slots.begin(),slots.end(),[&](auto& s){return state.slotTexture(s)!=nullptr;}))
            send(Command::restoreSlotTexture,slots);
        break;
    case Rotate: inherit.rotate=!inherit.rotate;buttons();break;
    case ScaleInherit: inherit.scale=!inherit.scale;buttons();break;
    case ThreeD: inherit.threeD=!inherit.threeD;buttons();break;
    case UndoAction:case RedoAction:
        if (dragState.kind==Gesture::none) {
            SetFocus(get(List));
            submit({id==UndoAction?Command::historyUndo:Command::historyRedo,state.layer});
        }
        break;
    case WideTimeline:
        if (editor) dockEditor();
        else openEditor();
        break;
    case TimelineRange:
        toggleRange();
        SetFocus(get(List));timelineKeys=true;
        break;
    case AddLane:
        for (size_t n=1;n<openTracks.size();++n) if (!openTracks[n]) {
            openTracks[n]=true;
            chooseTrack(n);
            send(Command::addTrack);
            layout();SetFocus(get(List));timelineKeys=true;
            break;
        }
        break;
    case Close1:case Close2:case Close3:case Close4:case Close5: {
        size_t n=id-Close1+1;
        if (!state.lanes[n].clips.empty()) break;
        openTracks[n]=false;
        submit({Command::closeTrack,state.layer,{},{},{},0,0,n});
        if (activeTrack==n) chooseTrack(0);
        layout();SetFocus(get(List));timelineKeys=true;
        break;
    }
    case MainSnap:case AutoSnap: {
        bool& on=id==MainSnap?mainSnap:autoSnap;
        on=!on;
        InvalidateRect(get(id),nullptr,false);
        SetFocus(get(List));timelineKeys=true;
        break;
    }
    case Enable1:case Enable2:case Enable3:case Enable4:case Enable5:
        chooseTrack(id-Enable1+1);SetFocus(get(List));timelineKeys=true;send(Command::enableTrack);break;
    case Create: send(Command::create);break;
    case Refresh: if (bonePage() && IsWindowEnabled(get(Refresh))) send(Command::refresh);break;
    case ClearSearch:
        if (GetWindowTextLengthW(get(Search))) {
            SetWindowTextW(get(Search),L"");SetFocus(get(Search));
        }
        break;
    case Apply: if (IsWindowEnabled(get(Apply))) send(Command::skins,skins);break;
    case KeySkin: send(Command::skinKey,skins.empty()?state.currentSkins():skins);break;
    case ResetSkins: skins.clear();send(Command::skins);buttons();break;
    case BindControl: requestConstraints(true);break;
    case UnbindControl: requestConstraints(false);break;
    case UnbindBone:
        if (!controlledBones.empty()) send(Command::unbindBone,controlledBones);
        break;
    case ControlBone:
        if (!uncontrolledBones.empty()) requestBoneControls();
        break;
    default: break;
    }
}
int View::arrow(int depth) const {
    RECT r{};GetClientRect(get(List),&r);
    return px(28)+std::min(depth*px(12),std::max(0,int(r.right)-px(155)));
}
void View::fold(int row) {
    auto& item=data[visible[row].index];
    Key key{item.kind,item.target.name};
    if (!folds().erase(key)) folds().insert(key);
    flatten(true);
    SendMessageW(get(List),LB_SETCURSEL,row,0);
}
int View::selectedControl() const {
    if (!bonePage() || selected.size()!=1 || !selected.front().slot.empty()) return 0;
    for (auto& d:state.binding.boneDrivers) if (d.bone==selected.front().name) return d.layer;
    return 0;
}
std::shared_ptr<const BonePreview> View::previewBone(const BoneEdit& change) {
    if (selected.size()!=1 || !selected.front().slot.empty()) return {};
    return BonePreview::begin(state.binding,state.layer,selected.front().name,change);
}
void View::editBone(const BoneEdit& change) {
    if (selected.size()!=1 || !selected.front().slot.empty()) return;
    Request request{Command::editBone,state.layer,selected};
    request.boneEdit=previewBone(change);
    if (!request.boneEdit) return;
    submit(std::move(request));
}
void View::pickSlot(const std::string& name,bool extend) {
    if (name.empty()) { deselect();return; }
    if (searchPending) rebuild();
    auto find=[&] {
        return std::find_if(visible.begin(),visible.end(),[&](auto& row) {
            return data[row.index].target.name==name;
        });
    };
    auto row=find();
    if (row==visible.end() && (searching || scope!=Scope::order)) {
        changing=true;SetWindowTextW(get(Search),L"");changing=false;
        if (!matchesSlotFilter(state,scope,name)) scope=Scope::order;
        rebuild();
        row=find();
    }
    if (row==visible.end()) return;
    int index=int(row-visible.begin());
    SendMessageW(get(List),LB_SETCURSEL,index,0);
    select(index,0,true,extend?MK_CONTROL:0);
    focusRequested=false;
}

void View::picked(std::vector<Target> targets,bool extend) {
    if (!bonePage()) click(Bones);
    if (searchPending) rebuild();
    if (!extend) selected=std::move(targets);
    else for (auto& target:targets) toggle(selected,target);
    if (selected.empty()) { deselect();return; }
    if ((searching || scope!=Scope::bones) &&
        std::any_of(selected.begin(),selected.end(),[&](const Target& target){return !listsTarget(target);})) {
        scope=Scope::bones;
        changing=true;SetWindowTextW(get(Search),L"");changing=false;
        rebuild();
    }
    int last=-1;
    for (int i=0;i<int(data.size());++i) {
        auto& entry=data[i];
        if (!entry.pin() || std::find(selected.begin(),selected.end(),entry.target)==selected.end()) continue;
        for (int p=entry.parent;p>=0;p=data[p].parent) folds().erase({data[p].kind,data[p].target.name});
        if (entry.target==selected.back()) last=i;
    }
    flatten(true);
    for (int i=0;i<int(visible.size());++i) if (visible[i].index==last) {
        anchor=i;
        SendMessageW(get(List),LB_SETCURSEL,i,0);
        break;
    }
    status.clear();
    buttons();
}
void View::deselect() {
    if (tab()==Bones) selected.clear();
    if (tab()==Order) slots.clear();
    if (tab()==Events) selectedEvents.clear();
    if (tab()==Skins) skins.clear();
    if (tab()==Constraints) { constraints.clear(); constraintBones.clear(); }
    if (animating()) {
        actions.clear();
        group.clear();clipFocus=false;selectedClip=-1;clipAnchor.reset();pendingGroup.reset();
    }
    anchor=-1;status.clear();
    SendMessageW(get(List),LB_SETCURSEL,-1,0);
    buttons();
}
void View::select(int row,int x,bool keyboard,WPARAM modifiers,bool all) {
    if (row<0 || row>=int(visible.size())) return;
    auto& line=visible[row];
    auto& item=data[line.index];
    bool ctrl=modifiers&MK_CONTROL,shift=modifiers&MK_SHIFT;
    if (!all && line.children && (!item.pin() || (!keyboard && !ctrl && !shift && x>=railWidth() && x<arrow(line.depth)+px(7)))) {
        fold(row);return;
    }
    auto choose=[&](auto& values,auto matches,auto value) {
        if (!all && !matches(item)) return;
        if (!shift || anchor<0) anchor=row;
        if (!ctrl || all) values.clear();
        if (ctrl && !shift && !all) { toggle(values,value(item));return; }
        int first=all?0:std::min(anchor,row),last=all?int(visible.size())-1:std::max(anchor,row);
        for (int j=first;j<=last;++j) {
            auto& entry=data[visible[j].index];
            if (!matches(entry)) continue;
            auto v=value(entry);
            if (!ctrl || all || std::find(values.begin(),values.end(),v)==values.end()) values.push_back(v);
        }
    };
    auto name=[](auto& r){return r.target.name;};
    if (guidePage()) focusRequested=true;
    if (tab()==Bones) choose(selected,[](auto& r){return r.pin();},[](auto& r){return r.target;});
    else if (animating()) {
        timelineKeys=clipFocus=false;
        pendingGroup.reset();group.clear();clipAnchor.reset();
        choose(actions,[](auto& r){return r.kind==Node::action;},name);
    } else if (tab()==Skins) choose(skins,[](auto& r){return r.kind==Node::skin;},name);
    else if (tab()==Order) choose(slots,[](auto& r){return r.kind==Node::slot;},name);
    else if (tab()==Events) choose(selectedEvents,[](auto& r){return r.kind==Node::event;},name);
    else if (constraintPage()) {
        choose(constraints,[](auto& r){return r.parent>=0;},[](auto& r){return ConstraintKey{r.kind,r.target.name};});
        constraintBones=state.drivenBones(constraints);
    } else return;
    status.clear();
    InvalidateRect(get(List),nullptr,false);
    buttons(true);
}
}
