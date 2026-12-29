#include "check.h"
#include "panel/view.h"
#include "panel/update.h"
#include <windowsx.h>
#include <algorithm>
#include <chrono>
#include <iostream>

using namespace sae;
using namespace sae::ae;
using namespace sae::ae::panel;

#include "capture.h"
#include "drop.h"
#include "shared/text.h"
static std::wstring tipAt(HWND root,LPARAM point) {
    struct Query {
        TTHITTESTINFOW hit{};
        wchar_t name[1024]{};
    } query;
    query.hit.hwnd=root;
    query.hit.pt={SHORT(LOWORD(point)),SHORT(HIWORD(point))};
    query.hit.ti.cbSize=TTTOOLINFOW_V2_SIZE;
    EnumThreadWindows(GetCurrentThreadId(),[](HWND window,LPARAM data)->BOOL {
        auto& q=*reinterpret_cast<Query*>(data);
        wchar_t cls[64]{};
        GetClassNameW(window,cls,64);
        if (wcscmp(cls,TOOLTIPS_CLASSW)!=0 || !SendMessageW(window,TTM_HITTESTW,0,LPARAM(&q.hit))) return TRUE;
        auto& tool=q.hit.ti;
        tool.lpszText=q.name;
        SendMessageW(window,TTM_GETTEXTW,std::size(q.name),LPARAM(&tool));
        return FALSE;
    },LPARAM(&query));
    return query.name;
}
static std::wstring controlTip(HWND root,HWND control) {
    struct Query {
        TOOLINFOW tool{TTTOOLINFOW_V2_SIZE};
        wchar_t text[1024]{};
    } query;
    query.tool.hwnd=root;
    query.tool.uId=UINT_PTR(control);
    query.tool.lpszText=query.text;
    EnumThreadWindows(GetCurrentThreadId(),[](HWND window,LPARAM data)->BOOL {
        auto& q=*reinterpret_cast<Query*>(data);
        wchar_t cls[64]{};
        GetClassNameW(window,cls,64);
        if (wcscmp(cls,TOOLTIPS_CLASSW)!=0) return TRUE;
        return !SendMessageW(window,TTM_GETTOOLINFOW,0,LPARAM(&q.tool));
    },LPARAM(&query));
    return query.text;
}
static void exercise(int width,int height,const fs::path& output) {
    // Only this test thread should supply modifiers to the synthetic key messages.
    BYTE plain[256]{};
    CHECK(SetKeyboardState(plain));
    HWND host=CreateWindowW(L"STATIC",L"Spine QA",WS_POPUP,0,0,width,height,nullptr,nullptr,
                            GetModuleHandleW(nullptr),nullptr);
    CHECK(host);
    auto px=[&](int n){return MulDiv(n,GetDpiForWindow(host),96);};
    MoveWindow(host,0,0,px(width),px(height),false);
    std::vector<Request> requests;
    View view(host,[&](auto r){requests.push_back(std::move(r));},100);
    HWND root=view.window();
    auto get=[&](Id id){return GetDlgItem(root,id);};
    auto list=get(List);
    auto count=[&](){return int(SendMessageW(list,LB_GETCOUNT,0,0));};
    auto key=[&](int code,bool ctrl=false,bool shift=false,bool alt=false) {
        BYTE keys[256]{};
        if (ctrl) keys[VK_CONTROL]=0x80;
        if (shift) keys[VK_SHIFT]=0x80;
        if (alt) keys[VK_MENU]=0x80;
        CHECK(SetKeyboardState(keys));
        SendMessageW(list,alt?WM_SYSKEYDOWN:WM_KEYDOWN,code,alt?1L<<29:0);
        CHECK(SetKeyboardState(plain));
    };
    auto snap=[&](std::string page) {
        if (!output.empty()) capture(root,output/("panel-"+std::to_string(width)+"-"+page+".png"));
    };
    auto shown=[&](Id id){return (GetWindowLongW(get(id),GWL_STYLE)&WS_VISIBLE)!=0;};
    auto box=[&](Id id) {
        RECT r{};GetWindowRect(get(id),&r);
        MapWindowPoints(nullptr,root,reinterpret_cast<POINT*>(&r),2);
        return r;
    };
    auto button=[&](Id id){
        auto ctrl=get(id);
        CHECK(ctrl && (GetWindowLongW(ctrl,GWL_STYLE)&WS_VISIBLE) && IsWindowEnabled(ctrl));
        SendMessageW(ctrl,BM_CLICK,0,0);
    };
    auto checkButtonHover=[&](Id id,const char* tag=nullptr) {
        auto ctrl=get(id);
        CHECK(ctrl && shown(id) && IsWindowEnabled(ctrl));
        auto base=capture(root);
        SendMessageW(ctrl,WM_MOUSEMOVE,0,MAKELPARAM(px(6),px(6)));
        auto hovered=capture(root);
        CHECK(hovered!=base);
        if (tag) snap(tag);
        SendMessageW(ctrl,WM_MOUSELEAVE,0,0);
        CHECK(capture(root)==base);
    };
    auto rowPoint=[&](const wchar_t* name,int x) {
        int line=int(SendMessageW(list,LB_FINDSTRINGEXACT,-1,LPARAM(name)));
        CHECK(line!=LB_ERR);
        RECT r{},client{};
        GetClientRect(list,&client);
        SendMessageW(list,LB_GETITEMRECT,line,LPARAM(&r));
        if (r.bottom>client.bottom || r.top<0) {
            SendMessageW(list,LB_SETTOPINDEX,line,0);
            SendMessageW(list,LB_GETITEMRECT,line,LPARAM(&r));
        }
        return MAKELPARAM(px(x),(r.bottom+r.top)/2);
    };
    auto row=[&](const wchar_t* name,int x,WPARAM mods=0) {
        auto pos=rowPoint(name,x);
        SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON|mods,pos);
        SendMessageW(list,WM_LBUTTONUP,0,pos);
    };
    auto chooseMenu=[&](int index) {
        static int choice;
        choice=index;
        auto timer=SetTimer(nullptr,0,15,[](HWND,UINT,UINT_PTR id,DWORD){
            if (auto menu=GetCapture()) {
                KillTimer(nullptr,id);
                SendMessageW(menu,WM_KEYDOWN,choice<0?VK_END:VK_HOME,0);
                for (int i=1;i<choice;++i) SendMessageW(menu,WM_KEYDOWN,VK_DOWN,0);
                SendMessageW(menu,WM_KEYDOWN,VK_RETURN,0);
            }
        });
        CHECK(timer);
    };
    auto contextAction=[&](int index) {
        chooseMenu(index);
        SendMessageW(list,WM_CONTEXTMENU,WPARAM(list),-1);
    };
    snap("import");button(Import);
    CHECK(requests.size()==1 && requests.back().command==Command::importFile);
    ConsoleState s;
    s.layer=27;s.compId=42;s.version="4.2";
    s.binding.file=L"Character_A.json";
    s.binding.links.push_back({{"Char",""},42});
    s.binding.skins={"default"};
    auto rig=std::make_shared<Rig>();
    rig->bones={{"root",-1},{"Bone",0},{"Background",1},{"Char",1,0,0xff5858ff},{"hand_r",3,12,0x75a8fdff},{"Wolf",1}};
    rig->slots={{"weapon",3,0}};
    rig->points={{"fx_sword_tip",0}};
    rig->actions={{"Idle",2.4},{"Interact",1.6},{"Special",1.8}};
    rig->skins={"default","夏日","冬季","武器 / 长剑","发型 / 短发"};
    rig->ik={{"HHR_Foot_IK",0,1,{3,4}}};rig->transform={{"hip_follow",0,-1,{3}}};
    rig->path={{"sword_path",0,-1,{3,4}}};rig->physics={{"hair",1.f/60,-1,{5}}};rig->events={"footstep"};
    s.lanes[0].action="Idle";s.rig=rig;
    auto path=rows(s,Scope::bones,"HAND");
    CHECK(path.size()==5 && path.back().rigIndex==4 && path.back().parent==3);
    CHECK(path[3].target.name=="Char" && rows(s,Scope::points).size()==1);
    CHECK(rows(s,Scope::linked).at(0).target.name=="Char");
    CHECK(rows(s,Scope::bones,"weapon").back().target.slot=="weapon");
    view.update(s);
    CHECK(shown(BoneAxes) && view.localAxes);
    auto axesTitle=[&] {
        wchar_t title[24]{};
        GetWindowTextW(get(BoneAxes),title,24);
        return std::wstring(title);
    };
    CHECK(axesTitle()==tr(L"本地",L"Local"));
    RECT filter{},axes{};
    GetWindowRect(get(Linked),&filter);GetWindowRect(get(BoneAxes),&axes);
    CHECK(filter.right<=axes.left && axes.right-axes.left>=px(48));
    auto localPixels=capture(root);
    snap("local-axes");
    auto beforeToggle=requests.size();
    button(BoneAxes);
    CHECK(!view.localAxes && axesTitle()==tr(L"世界",L"World"));
    // Only the label changes. Compare the icon inside the button's focus border.
    auto worldPixels=capture(root);
    MapWindowPoints(nullptr,root,reinterpret_cast<POINT*>(&axes),2);
    RECT panelRect{};
    GetClientRect(root,&panelRect);
    for (int y=axes.top+px(2);y<axes.bottom-px(2);++y) {
        int start=4*(y*panelRect.right+axes.left+px(3));
        CHECK(std::equal(worldPixels.begin()+start,worldPixels.begin()+start+4*px(17),localPixels.begin()+start));
    }
    button(Constraints);CHECK(!shown(BoneAxes));
    // A layout erase must leave the previous frame intact until WM_DRAWITEM.
    {
        auto screen=GetDC(root);
        auto dc=CreateCompatibleDC(screen);
        auto bitmap=CreateCompatibleBitmap(screen,1,1);
        auto old=SelectObject(dc,bitmap);
        for (auto id:{Bones,Constraints,Settings,Expand,BindControl,UnbindControl}) {
            constexpr auto previous=RGB(47,47,47);
            SetPixelV(dc,0,0,previous);
            SendMessageW(get(id),WM_ERASEBKGND,WPARAM(dc),0);
            CHECK(GetPixel(dc,0,0)==previous);
        }
        SelectObject(dc,old);DeleteObject(bitmap);DeleteDC(dc);ReleaseDC(root,screen);
    }
    button(Bones);CHECK(shown(BoneAxes) && !view.localAxes);
    button(BoneAxes);
    CHECK(view.localAxes && requests.size()==beforeToggle);
    auto checkSpeedLabels=[&] {
        RECT client{};GetClientRect(root,&client);
        auto mix=box(MixEdit),rate=box(RateEdit),fade=box(FadeEdit);
        CHECK(rate.left-box(InEdit).right>=px(width<269?24:50) && fade.right<=client.right-px(6));
        CHECK(controlTip(root,get(RateEdit)).find(tr(L"动画速度",L"Clip speed"))!=std::wstring::npos);
        auto track=MAKELPARAM(client.right-px(12),(mix.top+mix.bottom)/2);
        SendMessageW(root,WM_MOUSEMOVE,0,track);
        CHECK(tipAt(root,track).find(tr(L"轨道速度",L"track speed"))!=std::wstring::npos);
        SendMessageW(root,WM_MOUSELEAVE,0,0);
    };
    CHECK(FindWindowExW(root,nullptr,L"BUTTON",tr(L"导入",L"Import"))==get(Import));
    if (language==Language::english) {
        CHECK(FindWindowExW(root,nullptr,L"BUTTON",L"Bones")==get(Bones));
        CHECK(controlTip(root,get(LockTarget))==L"Lock or unlock the target layer");
        snap("english-bones");
        button(Constraints);
        CHECK(SendMessageW(list,LB_FINDSTRINGEXACT,-1,LPARAM(L"IK constraints"))!=LB_ERR);
        snap("english-constraints");
        button(Order);
        CHECK(shown(LayeredSlots) && shown(ReplacedSlots) && !shown(Expand));
        CHECK(FindWindowExW(root,nullptr,L"BUTTON",L"Restore texture")==get(ClearTexture));
        snap("english-order");
        button(Actions);
        s.lanes[0].end=3;s.lanes[0].frame=1./30;
        s.lanes[0].clips={{0,"Idle"}};
        view.update(s);
        checkSpeedLabels();
        snap("english-animation");
        button(Skins);
        CHECK(SendMessageW(list,LB_FINDSTRINGEXACT,-1,LPARAM(L"夏日"))!=LB_ERR);
        snap("english-skins");
        DestroyWindow(host);
        return;
    }
    button(LockTarget);CHECK(view.locked());
    CHECK(FindWindowExW(root,nullptr,L"BUTTON",L"解除控制层")==get(UnbindBone));
    CHECK(FindWindowExW(root,nullptr,L"BUTTON",L"重定位")==get(Relink));
    CHECK(controlTip(root,get(WideTimeline))==L"浮动时间轴");
    view.update(s);CHECK(view.locked());
    CHECK(GetWindowLongW(root,GWL_EXSTYLE)&WS_EX_ACCEPTFILES);
    dropFiles(root,{L"贴图.png"});
    CHECK(requests.size()==1);
    dropFiles(root,{L"素材/角色.JSON",L"角色.atlas",L"角色.skel",L"other.bytes",L"素材/工程.SPINE"});
    CHECK(requests.size()==5 && view.locked());
    CHECK(requests[1].importPath==L"素材/角色.JSON" && requests[2].importPath==L"角色.skel" && requests[3].importPath==L"other.bytes");
    CHECK(requests[4].importPath==L"素材/工程.SPINE");
    for (size_t i=1;i<requests.size();++i) CHECK(requests[i].command==Command::importFile && !requests[i].layer);
    requests.resize(1);
    chooseMenu(3);
    button(Settings);
    CHECK(requests.back().command==Command::collectFiles);
    requests.pop_back();
    auto collected=s;collected.binding.media="SpineAE/collected";
    view.update(collected);
    CHECK(view.current().binding.media=="SpineAE/collected");
    view.update(s);
    auto switched=s;switched.compId++;
    view.update(switched);CHECK(!view.locked());
    view.update(s);
    button(Replace);
    CHECK(requests.back().command==Command::replace && requests.back().layer==27 && requests.back().compId==42);
    ConsoleState cleared;cleared.layer=27;
    view.update(cleared);button(Import);
    CHECK(requests.back().command==Command::replace && requests.back().layer==27);
    view.update(s);
    int initial=int(rows(s).size());
    CHECK(count()==initial && initial==8);
    CHECK(!shown(ClearSearch) && !IsWindowEnabled(get(ClearSearch)));
    CHECK(shown(UndoAction) && shown(RedoAction));
    CHECK(box(UndoAction).top==box(Reload).top && box(UndoAction).right<=box(RedoAction).left && box(RedoAction).right<=box(Reload).left);
    int emptySearchWidth=box(Search).right-box(Search).left;
    CHECK(box(Search).right<box(UndoAction).left);
    SetWindowTextW(get(Search),L"hand");CHECK(count()==5);
    CHECK(shown(ClearSearch) && IsWindowEnabled(get(ClearSearch)));
    CHECK(box(Search).right<box(ClearSearch).left && box(ClearSearch).right<box(UndoAction).left);
    CHECK(box(ClearSearch).top>=box(UndoAction).top && box(ClearSearch).bottom<=box(UndoAction).bottom);
    CHECK(box(Search).right-box(Search).left<emptySearchWidth);
    checkButtonHover(ClearSearch,"hover-clear");
    button(ClearSearch);CHECK(!GetWindowTextLengthW(get(Search)) && count()==initial);
    CHECK(!shown(ClearSearch) && !IsWindowEnabled(get(ClearSearch)));
    CHECK(box(Search).right-box(Search).left==emptySearchWidth);
    // Verify hover highlight and clean mouse-leave restore across top-bar, toolbar, tab, footer checkbox, and fold arrow.
    checkButtonHover(UndoAction,"hover-undo");
    checkButtonHover(RedoAction);
    checkButtonHover(Reload);
    checkButtonHover(Replace);
    checkButtonHover(Settings,"hover-settings");
    checkButtonHover(LockTarget,"hover-lock");
    checkButtonHover(Actions,"hover-tab");
    checkButtonHover(Expand,"hover-expand");
    checkButtonHover(Collapse);
    checkButtonHover(Points,"hover-filter");
    checkButtonHover(Controlled);
    checkButtonHover(Linked);
    checkButtonHover(BoneAxes,"hover-axes");
    checkButtonHover(Rotate,"hover-checkbox");
    {
        int h=int(SendMessageW(list,LB_GETITEMHEIGHT,0,0));
        auto base=capture(root);
        auto p=rowPoint(L"root",80);
        SendMessageW(list,WM_MOUSEMOVE,0,p);
        auto rowOnly=capture(root);
        SendMessageW(list,WM_MOUSEMOVE,0,MAKELPARAM(MulDiv(40,h,22),HIWORD(p)));
        auto arrowHover=capture(root);
        CHECK(arrowHover!=rowOnly && arrowHover!=base);
        snap("hover-arrow");
        SendMessageW(list,WM_MOUSELEAVE,0,0);
        CHECK(capture(root)==base);
    }
    // Debounced input while Search has focus should reveal ClearSearch immediately and hide it on Esc.
    SetFocus(get(Search));
    SetWindowTextW(get(Search),L"h");
    CHECK(shown(ClearSearch) && IsWindowEnabled(get(ClearSearch)) && box(Search).right<box(ClearSearch).left);
    SendMessageW(get(Search),WM_KEYDOWN,VK_ESCAPE,0);
    CHECK(!GetWindowTextLengthW(get(Search)) && !shown(ClearSearch) && !IsWindowEnabled(get(ClearSearch)));
    CHECK(box(Search).right-box(Search).left==emptySearchWidth);
    button(UndoAction);CHECK(requests.back().command==Command::historyUndo);
    button(RedoAction);CHECK(requests.back().command==Command::historyRedo);
    requests.resize(requests.size()-2);
    key('Z',true);CHECK(requests.back().command==Command::historyUndo);
    key('Z',true,true);CHECK(requests.back().command==Command::historyRedo);
    requests.resize(requests.size()-2);
    SetFocus(list);
    row(L"Char",64);CHECK(count()==initial-2);
    SendMessageW(list,WM_KEYDOWN,VK_RIGHT,0);
    CHECK(count()==initial && !IsWindowEnabled(get(Create)));
    row(L"Bone",9);
    CHECK(count()==initial && IsWindowEnabled(get(Create)));
    CHECK(!shown(ClearSearch) && !IsWindowEnabled(get(ClearSearch)));
    SetWindowTextW(get(Search),L"Bone");
    button(ClearSearch);
    CHECK(!shown(ClearSearch) && !IsWindowEnabled(get(ClearSearch)) && IsWindowEnabled(get(Create)));
    CHECK(view.pickedTargets().size()==1 && view.pickedTargets().front().name=="Bone");
    SetFocus(list);
    key(VK_F2);CHECK(!IsWindowEnabled(get(Create)));
    row(L"Bone",9);
    row(L"Bone",9);
    CHECK(IsWindowEnabled(get(Create)));
    row(L"Bone",9,MK_CONTROL);
    CHECK(count()==initial && !IsWindowEnabled(get(Create)));
    row(L"Bone",9);
    key('D',true);CHECK(IsWindowEnabled(get(Create)));
    key('A',true,true);CHECK(!IsWindowEnabled(get(Create)));
    key('A',true);CHECK(IsWindowEnabled(get(Create)));
    key(VK_F2);CHECK(!IsWindowEnabled(get(Create)));
    row(L"Bone",9);row(L"hand_r",9);button(Create);
    CHECK(requests.back().targets.size()==1 && requests.back().targets.front().name=="hand_r");
    row(L"fx_sword_tip",150,MK_SHIFT);
    button(ControlBone);
    CHECK(requests.back().command==Command::bindBone && requests.back().names==std::vector<std::string>{"hand_r"});
    auto checkBlue=[&](Id id) {
        CHECK(IsWindowEnabled(get(id)));
        auto pixels=capture(root);
        RECT client{};GetClientRect(root,&client);
        auto r=box(id);
        auto p=&pixels[4*((r.top+px(3))*client.right+(r.left+r.right)/2)];
        CHECK(p[0]==50 && p[1]==126 && p[2]==194);
    };
    auto checkRail=[&] {
        auto pixels=capture(root);
        RECT client{};
        GetClientRect(root,&client);
        auto r=box(List);
        int rail=MulDiv(19,int(SendMessageW(list,LB_GETITEMHEIGHT,0,0)),22);
        for (int y=r.top+1;y<r.bottom-1;++y)
            for (int x=r.left+1;x<r.left+rail-2;++x) {
                auto p=&pixels[(y*client.right+x)*4];
                CHECK(p[0]==39 && p[1]==39 && p[2]==39);
            }
    };
    checkRail();
    snap("bones");
    for (int z:{80,125,150,100}) {
        view.setZoom(z);
        int item=int(SendMessageW(list,LB_GETITEMHEIGHT,0,0));
        RECT area{};GetClientRect(list,&area);
        CHECK(area.bottom>=2*item);
        if (height>=420) CHECK(std::abs(item-MulDiv(px(22),z,100))<=1);
        if (z==150) snap("zoom");
    }
    button(ThreeD);button(Create);
    CHECK(requests.back().command==Command::create && requests.back().targets.size()==2);
    CHECK(requests.back().targets.back().slot=="weapon" && requests.back().inherit.threeD);
    s.binding.links.push_back({{"hand_r",""},43});
    view.update(s);
    wchar_t caption[64]{};
    GetWindowTextW(get(Create),caption,64);
    CHECK(wcscmp(caption,L"烘焙所选 (1)")==0 && IsWindowEnabled(get(Refresh)));
    auto boundsOf=[&](Id id) {RECT r{};GetWindowRect(get(id),&r);return r;};
    CHECK(boundsOf(Rotate).left-boundsOf(Create).left>=px(48));
    auto createBox=boundsOf(Create),controlBox=boundsOf(ControlBone);
    auto refreshBox=boundsOf(Refresh);
    auto unbindBox=boundsOf(UnbindBone);
    checkBlue(Create);checkBlue(ControlBone);
    CHECK(createBox.top==refreshBox.top && createBox.right<refreshBox.left);
    CHECK(controlBox.top==unbindBox.top && controlBox.right<unbindBox.left);
    if (width>=316) CHECK(refreshBox.top==controlBox.top && refreshBox.right<controlBox.left);
    else CHECK(refreshBox.bottom<controlBox.top && createBox.left==controlBox.left);
    SetWindowTextW(get(Search),L"hand");
    CHECK(count()==5);
    CHECK(view.pickedTargets()==std::vector<Target>({{"hand_r"}}));
    CHECK(!IsWindowEnabled(get(Create)) && IsWindowEnabled(get(Refresh)));
    snap("filter");
    SendMessageW(get(Search),WM_KEYDOWN,VK_ESCAPE,0);
    CHECK(count()==initial);
    button(Refresh);CHECK(requests.back().targets==std::vector<Target>({{"hand_r"}}));
    button(Collapse);CHECK(count()==1);
    button(Actions);
    view.picked({{"hand_r"}},false);
    CHECK(view.pickedTargets().size()==1 && count()>1 && IsWindowEnabled(get(ControlBone)));
    auto charPos=rowPoint(L"Char",65);
    auto plainRows=capture(list);
    SendMessageW(list,WM_MOUSEMOVE,0,charPos);
    CHECK(capture(list)!=plainRows);
    snap("bone-hover");
    CHECK(view.hoveredGuide().pin.name=="Char" && view.pickedTargets().front().name=="hand_r");
    SendMessageW(list,WM_MOUSELEAVE,0,0);
    CHECK(view.hoveredGuide().empty() && capture(list)==plainRows);
    auto selectedPos=rowPoint(L"hand_r",65);
    auto selectedRows=capture(list);
    SendMessageW(list,WM_MOUSEMOVE,0,selectedPos);
    CHECK(capture(list)==selectedRows);
    SendMessageW(list,WM_MOUSELEAVE,0,0);
    view.picked({{"fx_sword_tip","weapon"}},true);
    CHECK(view.pickedTargets().size()==2);snap("pick");
    view.picked({{"hand_r"}},true);
    CHECK(view.pickedTargets().size()==1 && !IsWindowEnabled(get(ControlBone)));
    view.picked({{"hand_r"},{"fx_sword_tip","weapon"}},false);
    key(VK_ESCAPE);CHECK(view.pickedTargets().empty());
    view.picked({{"hand_r"},{"fx_sword_tip","weapon"}},false);
    button(Expand);CHECK(count()==int(rows(s).size()));
    button(Points);CHECK(count()==1);
    CHECK(view.pickedTargets()==std::vector<Target>({{"fx_sword_tip","weapon"}}));
    CHECK(!IsWindowEnabled(get(ControlBone)));
    button(Linked);CHECK(count()==2);
    CHECK(view.pickedTargets().empty() && !IsWindowEnabled(get(Create)));
    row(L"hand_r",9);
    {
        RECT last{};
        SendMessageW(list,LB_GETITEMRECT,count()-1,LPARAM(&last));
        POINT blank{px(10),last.bottom+1};
        ClientToScreen(list,&blank);
        SendMessageW(list,WM_CONTEXTMENU,WPARAM(list),MAKELPARAM(blank.x,blank.y));
        CHECK(view.pickedTargets().size()==1 && view.pickedTargets().front().name=="hand_r");
    }
    contextAction(-1);
    CHECK(requests.back().command==Command::selectBaked && requests.back().targets.front().name=="hand_r");
    view.picked({{"hand_r"},{"fx_sword_tip","weapon"}},false);
    button(Linked);
    row(L"Char",9,MK_CONTROL);button(Refresh);
    CHECK(requests.back().command==Command::refresh && requests.back().targets==std::vector<Target>({{"hand_r"},{"Char"}}));
    key(VK_F2);button(Refresh);
    CHECK(requests.back().targets.empty());
    button(Linked);
    // Arbitrary bone control button & filter integration on the Bones page.
    row(L"Wolf",9);
    GetWindowTextW(get(ControlBone),caption,64);
    CHECK(wcscmp(caption,L"创建控制层")==0);
    CHECK(IsWindowEnabled(get(ControlBone)) && !IsWindowEnabled(get(Refresh)));
    snap("create-control");
    button(ControlBone);
    CHECK(requests.back().command==Command::bindBone && requests.back().names.at(0)=="Wolf" &&
          requests.back().boneMode==SA_BONE_ADDITIVE);
    row(L"Char",9,MK_CONTROL);
    button(ControlBone);
    std::vector<std::string> pair={"Wolf","Char"};
    CHECK(requests.back().command==Command::bindBone && requests.back().names==pair);
    contextAction(2);
    CHECK(requests.back().command==Command::bindBone && requests.back().names==pair &&
          requests.back().boneMode==SA_BONE_TAKEOVER);
    CHECK(!IsWindowEnabled(get(UnbindBone)));
    s.binding.boneDrivers={{"Wolf",91,0}};
    view.update(s);
    button(ControlBone);
    CHECK(requests.back().command==Command::bindBone && requests.back().names==std::vector<std::string>{"Char"});
    button(UnbindBone);
    CHECK(requests.back().command==Command::unbindBone && requests.back().names==std::vector<std::string>{"Wolf"});
    s.binding.boneDrivers.push_back({"Char",92,1});
    view.update(s);
    GetWindowTextW(get(ControlBone),caption,64);
    CHECK(!IsWindowEnabled(get(ControlBone)) && wcscmp(caption,L"创建控制层")==0);
    contextAction(1);
    CHECK(requests.back().command==Command::selectBoneControl && requests.back().names==pair);
    CHECK(!view.takeFocusRequest());
    contextAction(2);
    CHECK(requests.back().command==Command::revealDriver && requests.back().constraints.at(0).first==Node::bone);
    contextAction(3);
    CHECK(requests.back().command==Command::unbindBone && requests.back().names==pair);
    button(UnbindBone);
    CHECK(requests.back().command==Command::unbindBone && requests.back().names==pair);
    s.binding.boneDrivers.pop_back();
    row(L"Wolf",9);
    view.update(s);
    GetWindowTextW(get(ControlBone),caption,64);
    CHECK(!IsWindowEnabled(get(ControlBone)) && wcscmp(caption,L"创建控制层")==0);
    contextAction(1);
    CHECK(requests.back().command==Command::selectBoneControl && requests.back().names.at(0)=="Wolf");
    {
        auto pos=rowPoint(L"Wolf",65);
        auto iconPt=MAKELPARAM(box(List).right-box(List).left-px(16),HIWORD(pos));
        SendMessageW(list,WM_MOUSEMOVE,0,iconPt);
        CHECK(tipAt(list,iconPt)==L"控制层（点击选中）");
        snap("bones-controlled");
        auto before=requests.size();
        for (int i=0;i<3;++i) {
            for (auto msg:{WM_LBUTTONDOWN,WM_LBUTTONUP,WM_LBUTTONDBLCLK,WM_LBUTTONUP})
                SendMessageW(list,msg,msg==WM_LBUTTONUP?0:MK_LBUTTON,iconPt);
            ++before;
            CHECK(requests.size()==before && !view.takeFocusRequest());
            CHECK(requests.back().command==Command::selectBoneControl && requests.back().names==std::vector<std::string>{"Wolf"});
        }
        // Losing search focus synchronously rebuilds the list during a badge click.
        SetFocus(get(Search));
        SetWindowTextW(get(Search),L"no such bone");
        CHECK(count()>0);
        SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,iconPt);
        SendMessageW(list,WM_LBUTTONUP,0,iconPt);
        CHECK(requests.size()==before);
        SetWindowTextW(get(Search),L"");
        auto bakedPos=rowPoint(L"Char",65);
        auto bakedPt=MAKELPARAM(box(List).right-box(List).left-px(16),HIWORD(bakedPos));
        SendMessageW(list,WM_MOUSEMOVE,0,bakedPt);
        CHECK(tipAt(list,bakedPt)==L"已烘焙（点击选中空对象）");
        SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,bakedPt);
        SendMessageW(list,WM_LBUTTONUP,0,bakedPt);
        CHECK(requests.back().command==Command::selectBaked && requests.back().targets.size()==1 && requests.back().targets.front().name=="Char");
        row(L"Wolf",9);
    }
    view.editBone({Grip::move,91,.5,{0,0},{8,9}});
    CHECK(requests.back().command==Command::editBone && requests.back().targets.front().name=="Wolf" &&
          requests.back().boneEdit->change.control==91 && requests.back().boneEdit->change.to.y==9);
    CHECK(view.selectedControl()==91 && BonePreview::current(s.binding,.5));
    requests.pop_back();
    CHECK(!BonePreview::current(s.binding,.5));
    s.binding.boneDrivers[0].layer=0;
    view.update(s);
    CHECK(!view.selectedControl());
    s.binding.boneDrivers[0].layer=91;
    s.dirty=true;
    view.update(s);
    GetWindowTextW(get(Refresh),caption,64);
    CHECK(wcscmp(caption,L"重新烘焙 *")==0);
    auto footerPixels=capture(root);
    RECT footerClient{};GetClientRect(root,&footerClient);
    for (auto id:{Create,ControlBone,Refresh,UnbindBone}) {
        if ((id==Create || id==ControlBone) && IsWindowEnabled(get(id))) {
            checkBlue(id);continue;
        }
        auto r=boundsOf(id);
        MapWindowPoints(nullptr,root,reinterpret_cast<POINT*>(&r),2);
        auto pixel=4*((r.top+px(3))*footerClient.right+(r.left+r.right)/2);
        CHECK(footerPixels[pixel]==footerPixels[pixel+1] && footerPixels[pixel]==footerPixels[pixel+2]);
    }
    s.dirty=false;
    view.update(s);
    button(Controlled);CHECK(count()==1);
    s.layerName=std::wstring(150,L'W');
    view.update(s);
    auto unlocked=capture(root);
    button(LockTarget);snap("locked-long");
    auto locked=capture(root);
    RECT lockRow{};
    GetWindowRect(get(LockTarget),&lockRow);
    MapWindowPoints(nullptr,root,reinterpret_cast<POINT*>(&lockRow),2);
    RECT client{};GetClientRect(root,&client);
    int lockX=lockRow.right-px(31)-px(24)+px(15),lockY=(lockRow.top+lockRow.bottom)/2;
    bool changedIcon=false;
    for (int y=lockRow.top;y<lockRow.bottom;++y) {
        auto start=4*(y*client.right+lockRow.left);
        auto icon=4*(y*client.right+lockX-px(10));
        auto end=4*(y*client.right+lockRow.right);
        CHECK(std::equal(locked.begin()+start,locked.begin()+icon,unlocked.begin()+start));
        changedIcon|=!std::equal(locked.begin()+icon,locked.begin()+end,unlocked.begin()+icon);
    }
    CHECK(changedIcon);
    // Changing just the version must repaint the right end of the name row.
    s.version="3.8";
    view.update(s);
    auto revised=capture(root);
    bool changedVersion=false;
    for (int y=lockRow.top;y<lockRow.bottom;++y) {
        auto start=4*(y*client.right+lockRow.left);
        auto version=4*(y*client.right+lockRow.right-px(28));
        auto end=4*(y*client.right+lockRow.right);
        CHECK(std::equal(locked.begin()+start,locked.begin()+version,revised.begin()+start));
        changedVersion|=!std::equal(locked.begin()+version,locked.begin()+end,revised.begin()+version);
    }
    CHECK(changedVersion);
    s.version="4.2";
    view.update(s);
    // The open shackle must not rise above the closed one.
    CHECK(unlocked[4*((lockY-px(8))*client.right+lockX)]<90);
    auto gap=4*((lockY-px(2))*client.right+lockX+px(3));
    CHECK(unlocked[gap]<90 && locked[gap]>100);
    CHECK(unlocked[4*((lockY-px(2))*client.right+lockX+px(8))]<90);
    auto bg=4*(lockY*client.right+lockX+px(8));
    CHECK(locked[bg]>unlocked[bg] && locked[bg]-unlocked[bg]<30);
    // Compare the lock body after normalizing the two foreground/background colors.
    auto contrast=[&](const auto& pixels) {
        int peak=0;
        for (int k=-px(6);k<=px(6);++k)
            peak=std::max(peak,int(pixels[4*((lockY+px(3))*client.right+lockX+k)]));
        return float(peak-pixels[bg]);
    };
    float openInk=contrast(unlocked),closedInk=contrast(locked);
    for (int y=lockY-px(2);y<=lockY+px(7);++y) {
        for (int x=lockX-px(6);x<=lockX+px(6);++x) {
            if (y<lockY+px(1) && std::abs(x-lockX)>=px(1) && std::abs(x-lockX)<px(4)) continue;
            int i=4*(y*client.right+x);
            CHECK(std::abs((unlocked[i]-unlocked[bg])/openInk-(locked[i]-locked[bg])/closedInk)<.05f);
        }
    }
    auto keyhole=4*((lockY+px(3))*client.right+lockX);
    CHECK(unlocked[keyhole]>100 && locked[keyhole]>100);
    button(LockTarget);
    s.layerName=L"角色";
    view.update(s);
    unlocked=capture(root);
    snap("unlocked-controls");
    button(LockTarget);snap("locked-controls");
    locked=capture(root);
    auto rowStart=4*(lockY*client.right+lockRow.left);
    auto middle=4*(lockY*client.right+(lockRow.left+lockRow.right)/2);
    auto rowEnd=4*(lockY*client.right+lockRow.right);
    CHECK(!std::equal(locked.begin()+rowStart,locked.begin()+middle,unlocked.begin()+rowStart));
    CHECK(std::equal(locked.begin()+middle,locked.begin()+rowEnd,unlocked.begin()+middle));
    button(LockTarget);
    s.layerName.clear();
    s.binding.boneDrivers.push_back({"Char",92,9});
    view.update(s);CHECK(count()==2);
    // Right-side status badges render icon-only regardless of slot index and highlight subtly on hover.
    auto slotTen=capture(root);
    s.binding.boneDrivers.back().slot=23;
    view.update(s);
    CHECK(capture(root)==slotTen);
    {
        auto pt=MAKELPARAM(box(List).right-box(List).left-px(16),HIWORD(rowPoint(L"Char",65)));
        SendMessageW(list,WM_MOUSEMOVE,0,pt);
        CHECK(capture(root)!=slotTen);
        SendMessageW(list,WM_MOUSELEAVE,0,0);
    }
    s.binding.boneDrivers.front().slot=9;
    view.update(s);
    // The panel retains all four corner handles independently of the comp overlay.
    {
        auto pixels=capture(root);
        RECT item{};
        auto wolf=SendMessageW(list,LB_FINDSTRINGEXACT,-1,LPARAM(L"Wolf"));
        CHECK(wolf!=LB_ERR);
        SendMessageW(list,LB_GETITEMRECT,wolf,LPARAM(&item));
        MapWindowPoints(list,root,reinterpret_cast<POINT*>(&item),2);
        for (int dx:{-1,1}) for (int dy:{-1,1}) {
            int x=item.right-px(10)-px(6)+dx*px(4);
            int y=(item.top+item.bottom)/2+dy*px(4);
            CHECK(pixels[4*(y*client.right+x)]>150);
        }
    }
    snap("control-numbers");
    button(Controlled);
    snap("bone-icons");
    button(Linked);CHECK(count()==2);
    s.binding.links.push_back({{"fx_sword_tip","weapon"},44});
    view.update(s);CHECK(count()==3);
    SetWindowTextW(get(Search),L"weapon");CHECK(count()==1);
    button(Actions);CHECK(!GetWindowTextLengthW(get(Search)) && count()==3);
    SetFocus(get(Search));SetWindowTextW(get(Search),L"Interact");
    button(Bones);
    GetWindowTextW(get(Search),caption,64);
    CHECK(!wcscmp(caption,L"weapon") && shown(ClearSearch) && count()==1);
    view.picked({{"fx_sword_tip","weapon"}},false);
    CHECK(count()==1 && GetWindowTextLengthW(get(Search)));
    button(Actions);
    GetWindowTextW(get(Search),caption,64);
    CHECK(!wcscmp(caption,L"Interact") && count()==1);
    button(ClearSearch);SetFocus(list);CHECK(count()==3);
    button(Bones);CHECK(count()==1);
    SetWindowTextW(get(Search),L"");CHECK(count()==3);
    s.binding.links.pop_back();
    view.update(s);CHECK(count()==2);
    button(Linked);CHECK(count()==initial);
    s.binding.boneDrivers.clear();
    view.update(s);
    s.layer+=1;s.dirty=true;
    view.update(s);
    CHECK(!IsWindowEnabled(get(Create)));
    rig->slider={{"slider_demo",1,0,{1}}};
    button(Constraints);CHECK(count()==5);snap("constraints");
    RECT bindRect{},unbindRect{};
    GetWindowRect(get(BindControl),&bindRect);
    GetWindowRect(get(UnbindControl),&unbindRect);
    CHECK(bindRect.right<unbindRect.left && bindRect.top==unbindRect.top && bindRect.bottom==unbindRect.bottom);
    auto checkConstraintButtons=[&](bool bind,bool unbind) {
        auto check=[&](Id id,const RECT& expected,const wchar_t* title,bool enabled) {
            RECT actual{};
            wchar_t text[32]{};
            GetWindowRect(get(id),&actual);
            GetWindowTextW(get(id),text,32);
            CHECK(shown(id) && EqualRect(&expected,&actual) && !wcscmp(text,title));
            CHECK(bool(IsWindowEnabled(get(id)))==enabled);
        };
        check(BindControl,bindRect,L"绑定",bind);
        check(UnbindControl,unbindRect,L"解除绑定",unbind);
    };
    checkConstraintButtons(false,false);
    row(L"IK 约束",80);CHECK(count()==6);
    row(L"HHR_Foot_IK",80);checkConstraintButtons(true,false);checkBlue(BindControl);button(BindControl);
    CHECK(requests.back().command==Command::bindConstraints && requests.back().constraints==std::vector<ConstraintKey>({{Node::ik,"HHR_Foot_IK"}}) &&
          requests.back().boneMode==SA_BONE_ADDITIVE);
    s.binding.ikDrivers={{"HHR_Foot_IK",77,0}};view.update(s);
    checkConstraintButtons(false,true);checkRail();snap("constraints-ik");
    auto beforeLocate=requests.size();
    SendMessageW(list,WM_LBUTTONDBLCLK,MK_LBUTTON,rowPoint(L"HHR_Foot_IK",80));
    CHECK(requests.size()==beforeLocate+1 && requests.back().command==Command::selectControl && requests.back().names.at(0)=="HHR_Foot_IK");
    contextAction(1);
    CHECK(requests.size()==beforeLocate+2 && requests.back().command==Command::selectControl && requests.back().names.at(0)=="HHR_Foot_IK");
    contextAction(2);
    CHECK(requests.back().command==Command::revealDriver && requests.back().constraints==std::vector<ConstraintKey>({{Node::ik,"HHR_Foot_IK"}}));
    {
        auto ikPt=MAKELPARAM(box(List).right-box(List).left-px(16),HIWORD(rowPoint(L"HHR_Foot_IK",80)));
        SendMessageW(list,WM_MOUSEMOVE,0,ikPt);
        CHECK(tipAt(list,ikPt)==L"IK 控制层（点击选中）");
        SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,ikPt);
        SendMessageW(list,WM_LBUTTONUP,0,ikPt);
        CHECK(requests.back().command==Command::selectControl && requests.back().names==std::vector<std::string>{"HHR_Foot_IK"});
        SendMessageW(list,WM_MOUSEMOVE,0,ikPt);
        CHECK(!view.takeFocusRequest());
    }
    button(UnbindControl);CHECK(requests.back().command==Command::unbindConstraints && requests.back().constraints==std::vector<ConstraintKey>({{Node::ik,"HHR_Foot_IK"}}));
    s.binding.ikDrivers.clear();view.update(s);
    row(L"滑块约束",80);CHECK(count()==7);
    row(L"slider_demo",80);button(BindControl);
    CHECK(requests.back().command==Command::bindConstraints && requests.back().constraints==std::vector<ConstraintKey>({{Node::slider,"slider_demo"}}));
    s.binding.sliderDrivers={{"slider_demo",0}};view.update(s);
    {
        auto slPt=MAKELPARAM(box(List).right-box(List).left-px(16),HIWORD(rowPoint(L"slider_demo",80)));
        SendMessageW(list,WM_MOUSEMOVE,0,slPt);
        CHECK(tipAt(list,slPt)==L"已绑定（点击定位效果参数）");
        SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,slPt);
        SendMessageW(list,WM_LBUTTONUP,0,slPt);
        CHECK(requests.back().command==Command::revealDriver && requests.back().constraints==std::vector<ConstraintKey>({{Node::slider,"slider_demo"}}));
    }
    SendMessageW(list,WM_LBUTTONDBLCLK,MK_LBUTTON,rowPoint(L"slider_demo",80));
    CHECK(requests.back().command==Command::revealDriver && requests.back().constraints==std::vector<ConstraintKey>({{Node::slider,"slider_demo"}}));
    CHECK(!view.takeFocusRequest());
    button(UnbindControl);CHECK(requests.back().command==Command::unbindConstraints && requests.back().constraints==std::vector<ConstraintKey>({{Node::slider,"slider_demo"}}));
    s.binding.sliderDrivers.clear();view.update(s);
    row(L"IK 约束",80);row(L"滑块约束",80);CHECK(count()==5);
    row(L"路径约束",80);CHECK(count()==6);
    row(L"sword_path",80);button(BindControl);
    CHECK(requests.back().command==Command::bindConstraints && requests.back().constraints==std::vector<ConstraintKey>({{Node::path,"sword_path"}}));
    s.binding.pathDrivers={{"sword_path",7}};view.update(s);
    button(UnbindControl);CHECK(requests.back().command==Command::unbindConstraints && requests.back().constraints==std::vector<ConstraintKey>({{Node::path,"sword_path"}}));
    s.binding.pathDrivers.clear();view.update(s);
    row(L"变换约束",80);row(L"hip_follow",80);button(BindControl);
    CHECK(requests.back().command==Command::bindConstraints && requests.back().constraints==std::vector<ConstraintKey>({{Node::transform,"hip_follow"}}));
    s.binding.transformDrivers={{"hip_follow",7}};view.update(s);
    button(UnbindControl);CHECK(requests.back().command==Command::unbindConstraints && requests.back().constraints==std::vector<ConstraintKey>({{Node::transform,"hip_follow"}}));
    CHECK(shown(BoundConstraints) && !shown(Controlled));
    button(BoundConstraints);CHECK(count()==2 && view.constraintPage());
    s.binding.ikDrivers={{"HHR_Foot_IK",77,0}};
    s.binding.sliderDrivers={{"slider_demo",0}};
    s.binding.pathDrivers={{"sword_path",7}};
    view.update(s);CHECK(count()==8);
    SetWindowTextW(get(Search),L"SWORD");CHECK(count()==2);
    s.binding.pathDrivers.clear();view.update(s);CHECK(count()==0);
    SetWindowTextW(get(Search),L"");CHECK(count()==6);
    s.binding.ikDrivers.clear();s.binding.sliderDrivers.clear();
    s.binding.transformDrivers.clear();view.update(s);CHECK(count()==0);
    checkConstraintButtons(false,false);
    button(BoundConstraints);CHECK(count()==7);
    SetWindowTextW(get(Search),L"SWORD");CHECK(count()==2);
    SetWindowTextW(get(Search),L"物理约束");CHECK(count()==2);
    SetWindowTextW(get(Search),L"");CHECK(count()==7);
    row(L"物理约束",80);CHECK(count()==8);
    button(Bones);button(Constraints);CHECK(count()==8);
    s.layer+=1;view.update(s);CHECK(count()==5);
    row(L"IK 约束",80);CHECK(count()==6);
    s.layer-=1;view.update(s);CHECK(count()==8);
    button(Collapse);CHECK(count()==5);
    button(Expand);CHECK(count()==10);
    row(L"HHR_Foot_IK",80);key(VK_DOWN);CHECK(count()==10);
    row(L"sword_path",80);
    CHECK(view.constraintPage() && view.guidePage() && view.takeFocusRequest());
    CHECK(view.pickedTargets()==std::vector<Target>({{"Char"},{"hand_r"}}));
    SendMessageW(list,WM_MOUSEMOVE,0,rowPoint(L"hair",80));
    CHECK(view.hoveredGuide().bones==std::vector<Target>({{"Wolf"}}) && view.pickedTargets().size()==2);
    SendMessageW(list,WM_MOUSELEAVE,0,0);CHECK(view.hoveredGuide().empty());
    row(L"hip_follow",80,MK_CONTROL);CHECK(view.pickedTargets().size()==2);
    button(BindControl);
    CHECK(requests.back().constraints==std::vector<ConstraintKey>({{Node::path,"sword_path"},{Node::transform,"hip_follow"}}));
    s.binding.pathDrivers={{"sword_path",0}};view.update(s);
    checkConstraintButtons(true,true);
    snap("constraints-mixed");
    button(BindControl);CHECK(requests.back().constraints==std::vector<ConstraintKey>({{Node::transform,"hip_follow"}}));
    button(UnbindControl);CHECK(requests.back().constraints==std::vector<ConstraintKey>({{Node::path,"sword_path"}}));
    s.binding.pathDrivers.clear();view.update(s);
    row(L"hip_follow",80,MK_CONTROL);
    button(BindControl);CHECK(requests.back().constraints.size()==1);
    row(L"HHR_Foot_IK",80);
    row(L"hair",80,MK_SHIFT);CHECK(view.pickedTargets().size()==3);
    contextAction(2);
    CHECK(requests.back().constraints.size()==2 && requests.back().boneMode==SA_BONE_TAKEOVER);
    key('A',true);CHECK(view.pickedTargets().size()==4);
    button(BindControl);CHECK(requests.back().constraints.size()==4);
    key(VK_F2);CHECK(view.pickedTargets().empty() && !IsWindowEnabled(get(BindControl)));
    row(L"hair",80);checkConstraintButtons(false,false);
    key(VK_ESCAPE);CHECK(view.pickedTargets().empty());
    CHECK(rows(s,Scope::constraints,"unknown").empty());
    {
        for (auto name:{"torso","arm","head","eye","mouth","hair_back","hair_front"})
            rig->slots.push_back({name,3,0});
        rig->clipping={{2,0},{2,0},{3,-1}};
        rig->slots[2].hasPath=true;
        rig->slots[2].missingImage=true;
        rig->slots[7].hasPath=true;
        button(Order);CHECK(!shown(WriteMarkers) && shown(AddCut) && shown(MergeViews) && shown(ReplaceTexture) && shown(ClearTexture));
        CHECK(FindWindowExW(root,nullptr,L"BUTTON",L"恢复原贴图")==get(ClearTexture));
        CHECK(FindWindowExW(root,nullptr,L"BUTTON",L"添加分层")==get(AddCut));
        CHECK(box(AddCut).right<box(MergeViews).left && box(ClearTexture).left>box(ReplaceTexture).right);
        CHECK(!IsWindowEnabled(get(ReplaceTexture)) && !IsWindowEnabled(get(ClearTexture)));
        CHECK(shown(LayeredSlots) && shown(ReplacedSlots) && !shown(Expand) && !shown(Points) && !shown(BoundConstraints));
        CHECK(box(LayeredSlots).right<=box(ReplacedSlots).left && box(ReplacedSlots).bottom<=box(List).top);
        button(ReplacedSlots);
        CHECK(view.slotPage() && count()==0);
        button(Actions);button(Order);
        CHECK(count()==0 && !GetWindowTextLengthW(get(Search)));
        button(ReplacedSlots);
        CHECK(count()==8 && !IsWindowEnabled(get(AddCut)));
        auto findIcon=[&](const wchar_t* slot,const wchar_t* tip) {
            auto pos=rowPoint(slot,65);
            for (int x=66;x<145;x+=3) {
                auto p=MAKELPARAM(px(x),HIWORD(pos));
                SendMessageW(list,WM_MOUSEMOVE,0,p);
                if (tipAt(list,p)==tip) return p;
            }
            throw std::runtime_error("Missing slot icon tooltip");
        };
        auto badge=rowPoint(L"arm",55);
        SendMessageW(list,WM_MOUSEMOVE,0,badge);
        CHECK(tipAt(list,badge)==L"该插槽有图像缺失");
        findIcon(L"head",L"该插槽包含裁剪");
        auto pathTip=findIcon(L"arm",L"该插槽包含路径");
        {
            auto pixels=capture(root);
            RECT client{};GetClientRect(root,&client);
            auto listBox=box(List);
            int cy=listBox.top+HIWORD(pathTip);
            for (bool path:{false,true}) {
                int top=INT_MAX,bottom=INT_MIN;
                for (int y=cy-px(9);y<=cy+px(9);++y) for (int x=px(66);x<px(120);++x) {
                    auto p=&pixels[4*(y*client.right+listBox.left+x)];
                    if (p[0]-p[2]<65 || (p[1]-p[2]>40)!=path) continue;
                    top=std::min(top,y);
                    bottom=std::max(bottom,y);
                }
                CHECK(top<=bottom && bottom-top<=px(path?9:6));
                CHECK(std::abs((top+bottom)/2-cy-px(1))<=1);
            }
        }
        RECT slotList{};
        GetClientRect(list,&slotList);
        if (slotList.bottom>=3*SendMessageW(list,LB_GETITEMHEIGHT,0,0)) {
            auto weapon=rowPoint(L"weapon",150),torso=rowPoint(L"torso",150);
            auto shade=[&](LPARAM pos) {
                return capture(list)[4*(HIWORD(pos)*slotList.right+LOWORD(pos))];
            };
            SendMessageW(list,WM_MOUSEMOVE,0,weapon);
            auto hover=shade(weapon);
            SendMessageW(list,WM_MOUSELEAVE,0,0);
            auto normal=shade(weapon);
            CHECK(hover!=normal);
            findIcon(L"arm",L"该插槽包含裁剪\n结束插槽  weapon");
            CHECK(shade(weapon)==hover && shade(torso)!=hover && view.pickedSlots().empty());
            findIcon(L"arm",L"该插槽包含路径");
            CHECK(shade(weapon)==normal);
            rig->clipping.push_back({2,1});
            findIcon(L"arm",L"该插槽包含裁剪\n结束插槽  weapon、torso");
            CHECK(shade(weapon)==hover && shade(torso)==hover);
            SendMessageW(list,WM_MOUSELEAVE,0,0);
            CHECK(shade(weapon)==normal && shade(torso)!=hover);
            rig->clipping.pop_back();
        }
        SetWindowTextW(get(Search),L"arm");
        auto scissors=findIcon(L"arm",L"该插槽包含裁剪\n结束插槽  weapon");
        SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,scissors);
        SendMessageW(list,WM_LBUTTONUP,0,scissors);
        CHECK(count()==8 && view.pickedSlots()==std::vector<std::string>{"weapon"});
        CHECK(SendMessageW(list,LB_GETCURSEL,0,0)==7 && tipAt(list,scissors).empty());
        rig->clipping.push_back({2,1});
        scissors=findIcon(L"arm",L"该插槽包含裁剪\n结束插槽  weapon、torso");
        chooseMenu(2);
        SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,scissors);
        SendMessageW(list,WM_LBUTTONUP,0,scissors);
        CHECK(view.pickedSlots()==std::vector<std::string>{"torso"});
        rig->clipping.pop_back();
        key(VK_F2);
        CHECK(!shown(BindControl) && !shown(UnbindControl));
        row(L"weapon",65);
        CHECK(view.pickedSlots()==std::vector<std::string>{"weapon"} && view.takeFocusRequest());
        SendMessageW(list,WM_MOUSEMOVE,0,rowPoint(L"arm",65));
        snap("slot-hover");
        CHECK(view.hoveredGuide().slot=="arm" && view.pickedSlots().front()=="weapon" && !view.takeFocusRequest());
        SendMessageW(list,WM_MOUSELEAVE,0,0);
        CHECK(view.hoveredGuide().empty());
        key(VK_F2);CHECK(view.pickedSlots().empty() && !IsWindowEnabled(get(AddCut)));
        row(L"weapon",65);
        SetWindowTextW(get(Search),L"arm");CHECK(!IsWindowEnabled(get(AddCut)));
        view.pickSlot("arm",false);
        CHECK(count()==1 && view.pickedSlots()==std::vector<std::string>{"arm"});
        button(ClearSearch);
        CHECK(count()==8 && view.pickedSlots()==std::vector<std::string>{"arm"});
        CHECK(!shown(ClearSearch) && !IsWindowEnabled(get(ClearSearch)) && IsWindowEnabled(get(AddCut)));
        SetFocus(list);
        SetWindowTextW(get(Search),L"arm");
        view.pickSlot("arm",false);
        view.pickSlot("weapon",true);
        CHECK(count()==8 && view.pickedSlots()==std::vector<std::string>({"arm","weapon"}));
        CHECK(SendMessageW(list,LB_GETCURSEL,0,0)==7);
        view.pickSlot("arm",true);
        CHECK(view.pickedSlots()==std::vector<std::string>{"weapon"});
        view.pickSlot({},false);
        CHECK(view.pickedSlots().empty());
        SetWindowTextW(get(Search),L"");
        row(L"arm",65);checkBlue(AddCut);button(AddCut);
        auto submitted=[&]()->const Parts& {
            CHECK(requests.back().command==Command::split && requests.back().layers);
            return requests.back().layers->after;
        };
        CHECK(submitted().size()==1 && submitted()[0].slots.front()=="arm");
        s.binding.parts={{{"arm"},false,88,"手臂"}};view.update(s);
        row(L"arm",65);CHECK(!IsWindowEnabled(get(AddCut)));
        key(VK_F2);CHECK(view.pickedSlots().empty());
        row(L"arm",65);
        key(VK_UP,true);
        SendMessageW(list,WM_KEYDOWN,VK_RETURN,0);
        CHECK(submitted().size()==2 && submitted()[1].slots.front()=="head");
        s.binding.parts.push_back({{"head"},false,89,"头部"});view.update(s);
        auto before=requests.size();
        row(L"hair_back",65);key(VK_INSERT);
        CHECK(requests.size()==before+1 && submitted().size()==3 && submitted().back().slots.front()=="hair_back");
        s.binding.parts=submitted();s.binding.parts.back().layer=90;view.update(s);
        row(L"eye",65);row(L"mouth",65,MK_CONTROL);
        CHECK(view.pickedSlots().size()==2 && view.pickedTargets().empty());
        key(VK_INSERT,true);CHECK(view.pickedSlots().size()==2);
        contextAction(2);
        CHECK(view.pickedSlots().empty());
        CHECK(requests.size()==before+2 && requests.back().layers->before==s.binding.parts);
        CHECK(submitted().size()==4 && submitted().back().fixed && submitted().back().slots.size()==2);
        s.binding.parts=submitted();s.binding.parts.back().layer=91;
        view.update(s);snap("order");
        {
            auto filtered=s;
            filtered.slotTextures={{"eye",0,72,3,L"眼睛"},{"weapon",1,73,5,L"武器"},{"hair_front",2,0}};
            view.update(filtered);
            // Compare the actual glyphs on a slot with both badges. Green minus
            // red cancels the different neutral backgrounds of toolbar and row.
            auto listBox=box(List);
            int cy=listBox.top+HIWORD(rowPoint(L"eye",65));
            auto pixels=capture(root);
            auto tint=[&](int x,int y) {
                auto p=&pixels[4*(y*panelRect.right+x)];
                return int(p[1])-int(p[0]);
            };
            auto hasGlyph=[&](Id id) {
                auto b=box(id);
                int x=b.left+px(11),y=(b.top+b.bottom)/2,d=px(7);
                for (int cx=listBox.left+d;cx<listBox.right-d;++cx) {
                    bool same=true;
                    for (int j=-d;j<=d && same;++j) for (int i=-d;i<=d;++i)
                        if (std::abs(tint(x+i,y+j)-tint(cx+i,cy+j))>2) {same=false;break;}
                    if (same) return true;
                }
                return false;
            };
            CHECK(hasGlyph(LayeredSlots) && hasGlyph(ReplacedSlots));
            snap("order-badges");
            row(L"torso",65);
            button(LayeredSlots);
            CHECK(count()==5 && view.pickedSlots().empty() && !IsWindowEnabled(get(AddCut)));
            snap("order-layered");
            key('A',true);
            CHECK(view.pickedSlots()==std::vector<std::string>({"hair_back","mouth","eye","head","arm"}));
            filtered.binding.parts.pop_back();view.update(filtered);
            CHECK(count()==3 && view.pickedSlots().empty());
            filtered.binding.parts=s.binding.parts;view.update(filtered);
            CHECK(count()==5);
            row(L"eye",65);row(L"mouth",65,MK_CONTROL);
            button(ReplacedSlots);
            CHECK(count()==3 && view.pickedSlots()==std::vector<std::string>{"eye"});
            snap("order-replaced");
            key('A',true);
            CHECK(view.pickedSlots()==std::vector<std::string>({"hair_front","eye","weapon"}));
            filtered.slotTextures.pop_back();view.update(filtered);
            CHECK(count()==2 && view.pickedSlots()==std::vector<std::string>({"eye","weapon"}));
            SetWindowTextW(get(Search),L"EYE");
            CHECK(count()==1);
            button(ClearSearch);
            CHECK(count()==2);
            SetWindowTextW(get(Search),L"EYE");
            view.pickSlot("weapon",false);
            CHECK(count()==2 && !GetWindowTextLengthW(get(Search)) && view.pickedSlots()==std::vector<std::string>{"weapon"});
            view.pickSlot("head",true);
            CHECK(count()==8 && view.pickedSlots()==std::vector<std::string>({"weapon","head"}));
            // Verify footer texture buttons (blue ReplaceTexture, ClearTexture) and badge hover/click-to-locate.
            row(L"torso",65);
            CHECK(IsWindowEnabled(get(ReplaceTexture)) && !IsWindowEnabled(get(ClearTexture)));
            checkBlue(ReplaceTexture);
            button(ReplaceTexture);
            CHECK(requests.back().command==Command::replaceSlotTexture && requests.back().names==std::vector<std::string>{"torso"});
            row(L"weapon",65);
            CHECK(IsWindowEnabled(get(ReplaceTexture)) && IsWindowEnabled(get(ClearTexture)));
            button(ClearTexture);
            CHECK(requests.back().command==Command::restoreSlotTexture && requests.back().names==std::vector<std::string>{"weapon"});
            row(L"eye",65,MK_CONTROL);
            CHECK(!IsWindowEnabled(get(ReplaceTexture)) && IsWindowEnabled(get(ClearTexture)));
            button(ClearTexture);
            CHECK(requests.back().command==Command::restoreSlotTexture && requests.back().names==std::vector<std::string>({"weapon","eye"}));
            // Verify simplified slot texture context menus and right-side icon tooltips/click-to-locate.
            filtered.slotTextures={{"eye",0,72,3,L"眼睛",true},{"weapon",1,73,5,L"武器",false},{"hair_front",2,0}};
            view.update(filtered);
            {
                auto findBadge=[&](const wchar_t* slot,const wchar_t* tip) {
                    auto pos=rowPoint(slot,65);
                    auto listW=box(List).right-box(List).left;
                    for (int x=listW-px(10);x>px(60);x-=px(4)) {
                        auto pt=MAKELPARAM(x,HIWORD(pos));
                        SendMessageW(list,WM_MOUSEMOVE,0,pt);
                        if (tipAt(list,pt)==tip) return pt;
                    }
                    throw std::runtime_error("Missing right-side badge tooltip");
                };
                auto clickBadge=[&](LPARAM pt) {
                    SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,pt);
                    SendMessageW(list,WM_LBUTTONUP,0,pt);
                };
                auto weaponPt=findBadge(L"weapon",L"替换图层：5. 武器（点击选中）");
                snap("order-badge-hover");
                clickBadge(weaponPt);
                CHECK(requests.back().command==Command::selectTextureLayer && requests.back().names==std::vector<std::string>{"weapon"});
                clickBadge(findBadge(L"eye",L"替换合成：3. 眼睛（点击打开）"));
                CHECK(requests.back().command==Command::openTextureComp && requests.back().names==std::vector<std::string>{"eye"});
                clickBadge(findBadge(L"hair_front",L"未指定替换图层（点击设置）"));
                CHECK(requests.back().command==Command::replaceSlotTexture && requests.back().names==std::vector<std::string>{"hair_front"});
                clickBadge(findBadge(L"head",L"分层图层：头部（点击选中）"));
                CHECK(requests.back().command==Command::selectSplitLayer && requests.back().names==std::vector<std::string>{"head"});
                findBadge(L"head",L"移除分层");
                findBadge(L"eye",L"取消提取此插槽");
            }
            filtered.slotTextures.pop_back();
            view.update(filtered);
            row(L"torso",65);
            contextAction(3);
            CHECK(requests.back().command==Command::replaceSlotTexture && requests.back().names==std::vector<std::string>{"torso"});
            contextAction(4);
            CHECK(requests.back().command==Command::bakeShapes);
            contextAction(5);
            CHECK(requests.back().command==Command::bakeMasks && requests.back().names==std::vector<std::string>{"torso"});
            row(L"weapon",65);
            contextAction(4);
            CHECK(requests.back().command==Command::selectTextureLayer && requests.back().names==std::vector<std::string>{"weapon"});
            contextAction(6);
            CHECK(requests.back().command==Command::resetSlotTextureTransform && requests.back().names==std::vector<std::string>{"weapon"});
            contextAction(7);
            CHECK(requests.back().command==Command::restoreSlotTexture && requests.back().names==std::vector<std::string>{"weapon"});
            row(L"eye",65);
            contextAction(5);
            CHECK(requests.back().command==Command::openTextureComp && requests.back().names==std::vector<std::string>{"eye"});
            contextAction(7);
            CHECK(requests.back().command==Command::resetSlotTextureTransform && requests.back().names==std::vector<std::string>{"eye"});
            view.update(s);
            view.pickSlot({},false);
        }
        key('Z',true);CHECK(requests.back().command==Command::historyUndo);
        key('Z',true,true);CHECK(requests.back().command==Command::historyRedo);
        row(L"arm",65);
        auto itemRect=[&](const wchar_t* name) {
            RECT r{};
            auto i=SendMessageW(list,LB_FINDSTRINGEXACT,-1,LPARAM(name));
            CHECK(i!=LB_ERR);
            SendMessageW(list,LB_GETITEMRECT,i,LPARAM(&r));
            return r;
        };
        {
            auto filtered=s;
            filtered.slotTextures={{"head",0,74,1,L"头像"},{"weapon",1,73,5,L"武器"}};
            view.update(filtered);
            button(ReplacedSlots);
            CHECK(count()==2);
            auto edge=MAKELPARAM(px(8),itemRect(L"head").bottom-2);
            auto target=rowPoint(L"weapon",65);
            SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,edge);
            SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,target);
            SendMessageW(list,WM_LBUTTONUP,0,target);
            CHECK(submitted()[1].layer==89 && submitted()[1].slots.front()=="weapon");
            button(ReplacedSlots);
            view.update(s);
        }
        auto closeAt=[&](const wchar_t* name) {
            auto r=itemRect(name);
            return MAKELPARAM(r.right-px(16),(r.top+r.bottom)/2);
        };
        auto selectCuts=[&] {
            row(L"arm",65);row(L"hair_back",65,MK_CONTROL);
        };
        selectCuts();
        CHECK(view.pickedSlots().size()==2);
        auto nCuts=requests.size();
        SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,closeAt(L"arm"));
        CHECK(GetCapture()==list);
        SendMessageW(list,WM_LBUTTONUP,0,closeAt(L"arm"));
        CHECK(requests.size()==nCuts+1 && submitted().size()==2 && submitted().front().layer==89 && submitted().back().layer==91);
        selectCuts();key(VK_DELETE);
        CHECK(requests.size()==nCuts+2 && submitted().size()==2 && submitted().front().layer==89);
        for (bool cancel:{true,false}) {
            SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,closeAt(L"hair_back"));
            SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,closeAt(L"arm"));
            CHECK(GetCapture()==list && requests.size()==nCuts+2);
            if (cancel) key(VK_ESCAPE);
            else SendMessageW(list,WM_LBUTTONUP,0,closeAt(L"arm"));
            CHECK(GetCapture()!=list && requests.size()==nCuts+2+!cancel);
        }
        CHECK(submitted().size()==1 && submitted().front()==s.binding.parts.back());
        // Sweep across a divider and two fixed groups, leaving the unswept group member intact.
        s.binding.parts.push_back({{"hair_front","weapon"},true,92});
        view.update(s);
        auto fixedStart=requests.size();
        for (bool cancel:{true,false}) {
            SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,closeAt(L"eye"));
            SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,closeAt(L"hair_front"));
            CHECK(GetCapture()==list && requests.size()==fixedStart);
            if (cancel) key(VK_ESCAPE);
            else SendMessageW(list,WM_LBUTTONUP,0,closeAt(L"hair_front"));
            CHECK(GetCapture()!=list && requests.size()==fixedStart+!cancel);
        }
        CHECK(submitted().size()==4 && submitted().back().layer==92);
        CHECK(submitted().back().slots==std::vector<std::string>{"weapon"});
        CHECK(std::equal(submitted().begin(),submitted().begin()+3,s.binding.parts.begin()));
        s.binding.parts.pop_back();view.update(s);
        row(L"eye",65);row(L"mouth",65,MK_CONTROL);
        SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,closeAt(L"mouth"));
        SendMessageW(list,WM_LBUTTONUP,0,closeAt(L"mouth"));
        CHECK(requests.size()==fixedStart+2 && submitted().size()==3);
        // Removing one fixed member keeps the other slot on its original AE layer.
        row(L"eye",65);
        SendMessageW(list,WM_KEYDOWN,VK_DELETE,0);
        CHECK(submitted().size()==4 && submitted().back().slots==std::vector<std::string>{"mouth"});
        s.binding.parts=submitted();view.update(s);
        auto pending=requests.size();
        row(L"torso",65);
        auto torso=itemRect(L"torso");
        SendMessageW(list,WM_LBUTTONDBLCLK,MK_LBUTTON,MAKELPARAM(px(65),torso.top+px(8)));
        CHECK(requests.size()==pending+1);
        CHECK(submitted().size()==5 && submitted().back().layer==91);
        CHECK(submitted().back().slots==std::vector<std::string>{"mouth"});
        s.binding.parts=submitted();view.update(s);
        row(L"torso",65);key(VK_DELETE);
        CHECK(submitted().size()==4);
        s.binding.parts=submitted();view.update(s);
        row(L"arm",65);
        auto arm=itemRect(L"arm");
        torso=itemRect(L"torso");
        auto nearEdge=MAKELPARAM(px(8),arm.bottom+1);
        SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,nearEdge);
        CHECK(GetCapture()==list);
        SendMessageW(list,WM_KEYDOWN,VK_DELETE,0);
        SendMessageW(list,WM_LBUTTONUP,0,nearEdge);
        CHECK(GetCapture()!=list && !IsWindowEnabled(get(AddCut)));
        SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,nearEdge);
        SendMessageW(list,WM_KEYDOWN,VK_ESCAPE,0);
        CHECK(GetCapture()!=list && !IsWindowEnabled(get(AddCut)));
        SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(px(8),arm.bottom-2));
        CHECK(GetCapture()==list);
        auto drop=MAKELPARAM(px(70),torso.top+px(5));
        SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,drop);
        SendMessageW(list,WM_LBUTTONUP,0,drop);
        CHECK(submitted()[0].layer==88 && submitted()[0].slots.front()=="torso");
        s.binding.parts=submitted();view.update(s);
        button(MergeViews);CHECK(submitted().empty() && requests.back().layers->before==s.binding.parts);
        s.binding.parts.clear();view.update(s);
        CHECK(!IsWindowEnabled(get(AddCut)));
        row(L"head",65);
        auto rHead=itemRect(L"head");
        // Clicking the visibility eye in the left rail toggles hiddenSlots without dragging cuts.
        SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(px(9),(rHead.top+rHead.bottom)/2));
        SendMessageW(list,WM_LBUTTONUP,0,MAKELPARAM(px(9),(rHead.top+rHead.bottom)/2));
        CHECK(requests.back().command==Command::slotVisibility && requests.back().names==std::vector<std::string>{"head"});
        s.binding.hiddenSlots={"head"};view.update(s);
        CHECK(view.current().slotHidden("head"));
        key('H');
        CHECK(requests.back().command==Command::slotVisibility && requests.back().names.empty());
        auto eyeAt=[&](const wchar_t* name) {
            auto r=itemRect(name);
            return MAKELPARAM(px(9),(r.top+r.bottom)/2);
        };
        auto sweep=[&](bool cancel) {
            auto n=requests.size();
            SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,eyeAt(L"head"));
            SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,eyeAt(L"mouth"));
            SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,eyeAt(L"eye"));
            CHECK(requests.size()==n);
            if (cancel) key(VK_ESCAPE);
            else SendMessageW(list,WM_LBUTTONUP,0,eyeAt(L"eye"));
            CHECK(GetCapture()!=list && requests.size()==n+!cancel);
        };
        sweep(true);
        sweep(false);
        CHECK(requests.back().command==Command::slotVisibility && requests.back().names.empty());
        s.binding.hiddenSlots={"eye"};view.update(s);
        sweep(false);
        auto swept=requests.back().names;
        std::sort(swept.begin(),swept.end());
        CHECK(swept==std::vector<std::string>({"eye","head","mouth"}));
        s.binding.hiddenSlots={"head"};view.update(s);
        auto soloClick=[&] {
            auto p=rowPoint(L"head",28);
            SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,p);
            SendMessageW(list,WM_LBUTTONUP,0,p);
        };
        auto beforeSolo=requests.size();
        soloClick();CHECK(requests.size()==beforeSolo);
        s.binding.hiddenSlots.clear();view.update(s);
        snap("solo-off");soloClick();
        CHECK(requests.back().command==Command::soloSlot && requests.back().names==std::vector<std::string>{"head"});
        s.binding.soloSlots={"head"};view.update(s);
        CHECK(view.current().binding.soloSlots==std::vector<std::string>{"head"});
        snap("solo");soloClick();
        CHECK(requests.size()==beforeSolo+2);
        s.visKeyed=true;s.activeHidden={"head"};view.update(s);
        CHECK(!view.current().soloActive());
        s.visKeyed=false;s.activeHidden.clear();
        s.binding.soloSlots.clear();
        s.binding.hiddenSlots.clear();view.update(s);
        CHECK(!view.current().slotHidden("head"));snap("eyes");
        row(L"head",65);row(L"mouth",65,MK_CONTROL);
        auto group=view.pickedSlots();
        CHECK(group.size()==2);
        row(L"head",9);
        CHECK(requests.back().command==Command::slotVisibility && requests.back().names==group);
        s.binding.hiddenSlots={"head","arm"};view.update(s);
        row(L"head",9);
        CHECK(requests.back().names==std::vector<std::string>{"arm"});
        s.binding.hiddenSlots.clear();view.update(s);
        soloClick();
        CHECK(requests.back().command==Command::soloSlot && requests.back().names==group);
        CHECK(view.pickedSlots()==group);
        row(L"eye",28);
        CHECK(requests.back().names==std::vector<std::string>{"eye"});
        // A click changes only the selected rows that differ from the target state.
        s.binding.soloSlots={"arm","mouth"};view.update(s);
        soloClick();
        CHECK(requests.back().names==std::vector<std::string>{"head"});
        row(L"mouth",28);
        CHECK(requests.back().names==std::vector<std::string>{"mouth"});
        auto sweepSolo=[&](const wchar_t* first,const wchar_t* last,bool cancel) {
            auto n=requests.size();
            auto start=rowPoint(first,28),end=rowPoint(last,28);
            SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,start);
            SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,end);
            CHECK(GetCapture()==list && requests.size()==n);
            if (cancel) key(VK_ESCAPE);
            else SendMessageW(list,WM_LBUTTONUP,0,end);
            CHECK(GetCapture()!=list && requests.size()==n+!cancel);
            if (!cancel) CHECK(requests.back().command==Command::soloSlot);
        };
        sweepSolo(L"head",L"mouth",true);
        sweepSolo(L"head",L"mouth",false);
        auto added=requests.back().names;
        std::sort(added.begin(),added.end());
        CHECK(added==std::vector<std::string>({"eye","head"}));
        s.binding.soloSlots={"arm","head","eye","mouth"};view.update(s);
        s.visKeyed=true;s.activeHidden={"eye"};view.update(s);
        sweepSolo(L"mouth",L"head",false);
        auto removed=requests.back().names;
        std::sort(removed.begin(),removed.end());
        CHECK(removed==std::vector<std::string>({"head","mouth"}));
        CHECK(view.pickedSlots()==group);
        s.visKeyed=false;s.activeHidden.clear();s.binding.soloSlots.clear();view.update(s);
        row(L"head",65);
        SendMessageW(list,WM_LBUTTONDBLCLK,MK_LBUTTON,MAKELPARAM(px(65),itemRect(L"head").top+px(8)));
        CHECK(submitted().size()==1 && submitted().front().slots.front()=="head");
        for (int i=0;i<122;++i) rig->slots.push_back({"extra"+std::to_string(i),3,0});
        s.binding.parts={{{"arm"},false,88,"arm"},{{"head","eye"},true,89,"fixed"}};
        s.revision+=1;view.update(s);
        CHECK(count()==130);
        key('A',true);CHECK(IsWindowEnabled(get(AddCut)));
        button(AddCut);
        CHECK(submitted().size()==129 && submitted().front()==s.binding.parts.front());
        CHECK(submitted().back()==s.binding.parts.back());
        validateParts(submitted());
        s.binding.parts=submitted();view.update(s);
        key('A',true);CHECK(!IsWindowEnabled(get(AddCut)));
        s.binding.parts.clear();rig->slots.resize(1);
        s.revision+=1;view.update(s);
    }
    button(Events);CHECK(count()==1 && !shown(ArrangeAudio));
    rig->events={"footstep","jump","land"};
    rig->actions[0].events={{"footstep",.3,{0,0,"","tap.wav",1,0}}};
    ++s.revision;view.update(s);
    CHECK(shown(ArrangeAudio));
    RECT write{},clear{},audio{},neighbor{},overlap{};
    GetWindowRect(get(WriteMarkers),&write);
    GetWindowRect(get(ClearMarkers),&clear);
    CHECK(write.right<=clear.left);
    GetWindowRect(get(ArrangeAudio),&audio);
    for (auto id:{ClearMarkers,WriteMarkers,List}) {
        GetWindowRect(get(id),&neighbor);
        CHECK(!IntersectRect(&overlap,&audio,&neighbor));
    }
    checkRail();
    snap("events");
    CHECK(controlTip(root,get(Reload)).find(tr(L"骨架与贴图",L"from disk"))!=std::wstring::npos);
    CHECK(controlTip(root,get(Replace))==tr(L"替换当前图层的 Spine 骨架文件",L"Replace Spine skeleton file"));
    CHECK(controlTip(root,get(WriteMarkers)).find(tr(L"AE 图层标记",L"AE layer markers"))!=std::wstring::npos);
    CHECK(controlTip(root,get(ArrangeAudio)).find(tr(L"音效图层",L"audio event layers"))!=std::wstring::npos);
    CHECK(controlTip(root,get(ClearMarkers)).find(tr(L"Spine 写入的事件标记",L"Spine event markers"))!=std::wstring::npos);
    s.eventsDirty=true;view.update(s);
    CHECK(GetWindowTextLengthW(get(WriteMarkers))==6);
    CHECK(controlTip(root,get(WriteMarkers)).find(tr(L"动画已变更",L"Animation changed"))!=std::wstring::npos);
    s.eventsDirty=false;view.update(s);
    CHECK(controlTip(root,get(WriteMarkers)).find(tr(L"AE 图层标记",L"AE layer markers"))!=std::wstring::npos);
    auto checkEvents=[&](const std::vector<std::string>& names) {
        GetWindowTextW(get(ArrangeAudio),caption,64);
        CHECK(std::wstring(caption)==(names.empty()?tr(L"排布全部音效",L"All audio"):tr(L"排布所选音效",L"Selected audio")));
        button(WriteMarkers);CHECK(requests.back().command==Command::events && requests.back().names==names);
        button(ArrangeAudio);CHECK(requests.back().command==Command::arrangeAudio && requests.back().names==names);
        button(ClearMarkers);CHECK(requests.back().command==Command::clearMarkers && requests.back().names==names);
    };
    checkEvents({});
    row(L"footstep",72);checkEvents({"footstep"});
    row(L"land",72,MK_CONTROL);checkEvents({"footstep","land"});
    row(L"jump",72,MK_SHIFT);checkEvents({"jump","land"});
    key('A',true);checkEvents(rig->events);
    SetWindowTextW(get(Search),L"jump");checkEvents({"jump"});
    SetWindowTextW(get(Search),L"");checkEvents({"jump"});
    key(VK_ESCAPE);checkEvents({});
    row(L"land",72);row(L"land",72,MK_CONTROL);checkEvents({});
    button(Actions);CHECK(count()==3);
    size_t n=requests.size();
    row(L"Idle",9);
    CHECK(requests.size()==n);
    row(L"Interact",9);
    CHECK(requests.size()==n);
    auto& main=s.lanes[0];
    main={{{0,"Idle"},{2,"Interact"},{4,"Special"}},0,6,2.4,0,1./30,"Interact"};
    s.lanes[1]=s.lanes[2]={{},0,6,2.4,0,1./30,"",100,false};
    view.update(s);
    CHECK(shown(MainLane) && !shown(Overlay1) && !shown(Overlay2) && shown(AddLane));
    CHECK(!shown(Enable1) && !shown(Close1) && !shown(Enable2) && !shown(Close2));
    CHECK(!FindWindowExW(root,nullptr,L"BUTTON",L"循环"));
    CHECK(box(Bones).right==box(Actions).left && box(Bones).top==box(Actions).top);
    CHECK(!shown(Refresh));
    for (auto label:{L"插入关键帧",L"替换动画",L"接到末尾"})
        CHECK(!FindWindowExW(root,nullptr,L"BUTTON",label));
    auto append=[&]{key(VK_RETURN);};
    auto checkFooter=[&](Id last) {
        auto cycles=box(Cycles),mix=box(MixEdit);
        auto gap=mix.top-box(last).bottom;
        CHECK(gap>0 && gap<=px(12) && box(List).bottom<mix.top && mix.bottom<=px(height));
        CHECK(cycles.top==mix.top && cycles.bottom==mix.bottom);
        CHECK(cycles.right-cycles.left<=px(32) && mix.right-mix.left<=px(36));
        auto dc=GetDC(root);
        auto old=SelectObject(dc,HFONT(SendMessageW(get(Cycles),WM_GETFONT,0,0)));
        TEXTMETRICW metrics{};
        GetTextMetricsW(dc,&metrics);
        SelectObject(dc,old);ReleaseDC(root,dc);
        CHECK(cycles.bottom-cycles.top==metrics.tmHeight);
        CHECK(SendMessageW(get(Cycles),WM_GETFONT,0,0)==SendMessageW(get(MixEdit),WM_GETFONT,0,0));
        CHECK(cycles.left>=px(width<269?32:52) && cycles.right+px(26)<=mix.left);
        CHECK(mix.right+px(70)<=box(List).right);
    };
    checkFooter(MainLane);
    checkSpeedLabels();
    // Selection starts after the same dark rail as the other lists.
    checkRail();
    {
        auto pixels=capture(root);
        RECT client{},item{};
        GetClientRect(root,&client);
        SendMessageW(list,LB_GETITEMRECT,1,LPARAM(&item));
        auto y=box(List).top+(item.top+item.bottom)/2;
        // The motion trail stays inset, with its brightest blue dot at the upper right.
        // Short panels cap zoom independently of the host's DPI.
        auto unit=[&](int v){return MulDiv(v,item.bottom-item.top,22);};
        auto channelAt=[&](const std::vector<uint8_t>& img,int x,int dy,int ch){
            return img[((y+unit(dy))*client.right+unit(x))*4+ch];
        };
        CHECK(channelAt(pixels,26,0,2)>channelAt(pixels,26,0,1) &&
              channelAt(pixels,26,0,1)>channelAt(pixels,26,0,0));
        auto bestBlue=[&](const std::vector<uint8_t>& img) {
            int bx=45;
            for (int x:{46,47,48,49}) if (channelAt(img,x,-2,2)>channelAt(img,bx,-2,2)) bx=x;
            return bx;
        };
        int bx=bestBlue(pixels);
        CHECK(channelAt(pixels,bx,-2,2)>240 && channelAt(pixels,bx,-2,2)>channelAt(pixels,bx,-2,1) &&
              channelAt(pixels,bx,-2,1)>channelAt(pixels,bx,-2,0) &&
              channelAt(pixels,bx,-2,2)>channelAt(pixels,26,0,2));
        // Unselected playing action uses the panel blue accent rather than green.
        row(L"Idle",9);
        auto idleSelected=capture(root);
        int ubx=bestBlue(idleSelected);
        CHECK(channelAt(idleSelected,ubx,-2,2)>220 &&
              channelAt(idleSelected,ubx,-2,2)>channelAt(idleSelected,ubx,-2,1)+40 &&
              channelAt(idleSelected,ubx,-2,1)>channelAt(idleSelected,ubx,-2,0)+40);
        row(L"Interact",9);
    }
    auto listEnd=box(List).bottom;
    snap("main-only");
    auto splitter=[&](int offset=0){return MAKELPARAM(px(width/2),listEnd+px(2)-offset);};
    {
        auto initial=box(MainLane);
        int row=int(SendMessageW(list,LB_GETITEMHEIGHT,0,0));
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,splitter());
        CHECK(GetCapture()==root && view.resizingTracks());
        SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,splitter(px(height)));
        auto tall=box(MainLane);
        CHECK(tall.bottom==initial.bottom && tall.top<initial.top);
        CHECK(box(List).bottom-box(List).top==2*row);
        CHECK(listEnd-box(List).bottom==initial.top-tall.top);
        checkFooter(MainLane);
        SendMessageW(list,WM_KEYDOWN,VK_ESCAPE,0);
        CHECK(!GetCapture() && !view.resizingTracks() && box(List).bottom==listEnd && box(MainLane).top==initial.top);
        if (height>=420) {
            SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,splitter());
            SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,splitter(px(25)));
            CHECK(box(List).bottom==listEnd-px(25));
            SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,splitter(px(40)));
            CHECK(box(List).bottom==listEnd-px(25));
            SendMessageW(root,WM_LBUTTONUP,0,splitter(px(60)));
            CHECK(!GetCapture() && !view.resizingTracks() && box(List).bottom==listEnd-px(60));
            CHECK(box(MainLane).top==initial.top-px(60) && box(MainLane).bottom==initial.bottom);
            snap("tall-track");
            view.setZoom(100);
            auto diff=listEnd-box(List).bottom;
            CHECK(std::abs(diff-px(60))<=1);
            SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,splitter(diff));
            SendMessageW(root,WM_LBUTTONUP,0,splitter());
            CHECK(box(List).bottom==listEnd);
        }
        CHECK(requests.size()==n);
    }
    if (width==320 && language==Language::chinese) {
        int unrelated=0;
        SUBCLASSPROC countChanges=[](HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data)->LRESULT {
            if (msg==WM_WINDOWPOSCHANGING || msg==WM_SETTEXT) ++*reinterpret_cast<int*>(data);
            return DefSubclassProc(w,msg,wp,lp);
        };
        for (Id id:{Cycles,UndoAction,Create})
            CHECK(SetWindowSubclass(get(id),countChanges,1,DWORD_PTR(&unrelated)));
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,splitter());
        CHECK(GetCapture()==root);
        auto start=std::chrono::steady_clock::now();
        for (int i=0;i<240;++i) {
            int distance=px(10-std::abs(i%20-10));
            SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,splitter(distance));
            if (i%4==3) {
                SendMessageW(root,WM_TIMER,trackResizeTimer,0);
                CHECK(box(List).bottom==listEnd-distance);
            }
        }
        SendMessageW(root,WM_LBUTTONUP,0,splitter());
        auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start);
        for (Id id:{Cycles,UndoAction,Create}) CHECK(RemoveWindowSubclass(get(id),countChanges,1));
        std::cout<<"240 splitter moves: "<<elapsed.count()<<" ms, unrelated control updates: "<<unrelated<<std::endl;
        CHECK(!GetCapture() && unrelated==0 && box(List).bottom==listEnd);
    }
    if (width>=280) {
        // A fixed hard cut does not shorten an authored duration.
        auto sample=s;
        auto& clips=sample.lanes[0].clips;
        clips[1].mix=0;
        view.update(sample);
        auto untilNext=capture(root);
        clips[0].range.length=2;
        view.update(sample);
        CHECK(capture(root)==untilNext);
        clips[0].range.length=2.5;
        view.update(sample);
        CHECK(capture(root)!=untilNext);
        snap("duration");
        view.update(s);
    }
    button(AddLane);
    CHECK(shown(Overlay1) && shown(Close1) && !shown(Enable1) && !shown(Overlay2));
    CHECK(box(List).bottom<listEnd && requests.size()==n+1);
    CHECK(requests.back().command==Command::addTrack && requests.back().track==1);
    snap("add-track");
    append();
    CHECK(requests.back().command==Command::append && requests.back().track==1);
    button(AddLane);
    CHECK(shown(Overlay2) && shown(Close2) && IsWindowEnabled(get(AddLane)));
    for (int n=0;n<3;++n) button(AddLane);
    CHECK(shown(Overlay5) && shown(Close5) && !IsWindowEnabled(get(AddLane)));
    {
        auto top=box(MainLane).top,bottom=box(Overlay5).bottom;
        auto start=MAKELPARAM(px(width/2),box(List).bottom+px(2));
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,start);
        SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(px(width/2),0));
        CHECK(box(MainLane).top<=top && box(Overlay5).bottom==bottom);
        CHECK(box(Overlay5).bottom-box(Overlay5).top==box(MainLane).bottom-box(MainLane).top);
        if (height>=530) CHECK(top-box(MainLane).top>px(60));
        checkFooter(Overlay5);
        SendMessageW(root,WM_CANCELMODE,0,0);
        CHECK(!GetCapture() && box(MainLane).top==top && box(Overlay5).bottom==bottom);
    }
    button(Close5);button(Close4);button(Close3);
    button(Close1);
    CHECK(!shown(Overlay1) && shown(Overlay2) && box(Overlay2).top-box(MainLane).bottom==px(2));
    button(MainLane);
    auto second=box(Overlay2);
    auto emptyTrack=MAKELPARAM(second.right+px(15),(second.top+second.bottom)/2);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,emptyTrack);
    SendMessageW(root,WM_LBUTTONUP,0,emptyTrack);
    append();CHECK(requests.back().track==2);
    button(Close2);
    CHECK(box(List).bottom==listEnd && !shown(Overlay2) && IsWindowEnabled(get(AddLane)));
    CHECK(requests.back().command==Command::closeTrack && requests.back().track==2);
    append();CHECK(requests.back().track==0);
    button(AddLane);
    auto other=s;
    ++other.layer;
    other.lanes[2].clips={{0,"Idle"}}; // A single muted AE key must still be accessible.
    view.update(other);
    CHECK(!shown(Overlay1) && shown(Overlay2) && shown(Enable2) && !shown(Close2));
    CHECK(box(Overlay2).top-box(MainLane).bottom==px(2));
    view.update(s);
    CHECK(!shown(Overlay1) && !shown(Overlay2));
    s.lanes[1]={{{.2,"Special"},{2,"Idle",.4}},0,6,2.4,0,1./30,"Idle",75,true,true,true};
    view.update(s);
    CHECK(shown(Overlay1) && shown(Enable1) && !shown(Close1) && !shown(Overlay2));
    button(AddLane);button(MainLane);
    n=requests.size();
    row(L"Special",100);
    CHECK(requests.size()==n);
    snap("actions");
    if (!output.empty() && width==188) {
        auto reverse=s;
        reverse.lanes[0].rate=-1000;
        view.update(reverse);snap("reverse-speed");view.update(s);
    }
    checkButtonHover(AddLane,"hover-add-lane");
    checkButtonHover(WideTimeline);
    checkButtonHover(MainSnap);
    checkButtonHover(AutoSnap,"hover-autosnap");
    checkButtonHover(Enable1,"hover-enable");
    checkButtonHover(Close2,"hover-close-track");
    // Undo/redo sit in the top header next to the search box; snap controls stay on the timeline toolbar.
    CHECK(box(UndoAction).top==box(Reload).top && box(UndoAction).right<=box(RedoAction).left && box(RedoAction).right<=box(Reload).left);
    CHECK(box(WideTimeline).right<=box(TimelineRange).left && box(TimelineRange).right<=box(AddLane).left);
    CHECK(box(AddLane).right<=box(MainSnap).left);
    auto mainButton=box(MainSnap),autoButton=box(AutoSnap);
    // The property controls sit immediately below the last track, without a selection row.
    checkFooter(Overlay2);
    CHECK(mainButton.top==box(AddLane).top && mainButton.top==autoButton.top);
    CHECK(mainButton.bottom<=box(MainLane).top);
    CHECK(mainButton.right<=autoButton.left && autoButton.right-autoButton.left<=px(24));
    button(MainLane); // Compare snap state with the timeline already focused.
    auto before=capture(root);
    button(AutoSnap);
    auto after=capture(root);
    CHECK(before!=after);
    RECT area{};GetClientRect(root,&area);
    // Measure the actual marks independently of the buttons' hit areas.
    auto iconExtent=[&](Id id) {
        auto r=box(id);
        LONG extent=0;
        for (int y=r.top;y<r.bottom;++y) for (int x=r.left;x<r.right;++x) {
            if (before[(y*area.right+x)*4+1]<65) continue;
            extent=std::max(extent,std::max(std::abs(x-(r.left+r.right)/2),std::abs(y-(r.top+r.bottom)/2)));
        }
        return extent;
    };
    auto undoExtent=iconExtent(UndoAction);
    CHECK(std::abs(undoExtent-px(6))<=1);
    for (Id id:{RedoAction,Reload,Replace,Settings}) CHECK(std::abs(iconExtent(id)-undoExtent)<=1);
    for (Id id:{AddLane,MainSnap,AutoSnap}) {
        auto extent=iconExtent(id);
        CHECK(extent>=px(5)-1 && extent<=px(7));
    }
    for (int y=autoButton.top;y<autoButton.bottom;++y) {
        auto i=(y*area.right+autoButton.left)*4;
        std::copy_n(before.begin()+i,(autoButton.right-autoButton.left)*4,after.begin()+i);
    }
    CHECK(before==after);
    SendMessageW(list,WM_KEYDOWN,'N',0);
    CHECK(before==capture(root));
    CHECK(controlTip(root,get(MainSnap)).find(tr(L"紧贴前段",L"main-track gaps"))!=std::wstring::npos);
    CHECK(controlTip(root,get(AutoSnap)).find(tr(L"靠近接缝",L"aligns near seams"))!=std::wstring::npos);
    {
        // The playhead crosses every open lane, including the empty overlay and gaps.
        view.syncTime(Playback::sequenceTime(9.4,6));
        auto scrub=capture(root);
        int top=box(MainLane).top,bottom=box(Overlay2).bottom;
        auto playLine=[&](const auto& pixels,int y) {
            int left=-1,width=0;
            for (int x=box(MainLane).right;x<area.right;++x) {
                auto i=(y*area.right+x)*4;
                if (pixels[i]!=124 || pixels[i+1]!=196 || pixels[i+2]!=240) continue;
                if (left<0) left=x;
                CHECK(x==left+width);
                ++width;
            }
            return std::pair{left,width};
        };
        auto first=playLine(before,top-1),next=playLine(scrub,top-1);
        CHECK(first.first>0 && next.first>first.first);
        CHECK(first.second==px(2) && next.second==px(2));
        for (int y=top-px(4);y<bottom;++y) {
            CHECK(playLine(before,y)==first && playLine(scrub,y)==next);
        }
        CHECK(playLine(scrub,bottom).second==0);
        view.syncTime(6);
        CHECK(playLine(capture(root),top).second==0);
        view.syncTime(4.5);
        CHECK(view.current().lanes[0].action=="Special");
        view.syncTime(2.4);
        CHECK(capture(root)==before && requests.size()==n);
        button(UndoAction);CHECK(requests.back().command==Command::historyUndo);
        button(RedoAction);CHECK(requests.back().command==Command::historyRedo);
        BYTE saved[256]{},keys[256]{};
        CHECK(GetKeyboardState(saved));
        keys[VK_CONTROL]=0x80;
        CHECK(SetKeyboardState(keys));
        SendMessageW(list,WM_KEYDOWN,'Z',0);
        keys[VK_SHIFT]=0x80;
        CHECK(SetKeyboardState(keys));
        SendMessageW(list,WM_KEYDOWN,'Z',0);
        CHECK(SetKeyboardState(saved));
        CHECK(requests.size()==n+4 && requests[n+2].command==Command::historyUndo &&
              requests[n+3].command==Command::historyRedo);
    }
    {
        int x=(box(MainLane).right+px(3)+area.right-px(6))/2;
        auto mark=MAKELPARAM(x,box(MainLane).top-px(3));
        auto count=requests.size();
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,mark);
        CHECK(GetCapture()==root && view.scrubbing() && requests.back().command==Command::seek);
        CHECK_NEAR(requests.back().at,3,.05);
        CHECK_NEAR(view.current().lanes[0].now,requests.back().at,1e-6);
        auto scrubbingFrame=capture(root);
        auto outside=MAKELPARAM(area.right+10,box(Overlay2).bottom);
        SendMessageW(root,WM_MOUSEMOVE,0,outside);
        CHECK(requests.size()==count+1);
        SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,outside);
        CHECK_NEAR(view.current().lanes[0].now,6-main.frame,1e-6);
        SendMessageW(root,WM_LBUTTONUP,0,outside);
        CHECK(!GetCapture() && !view.scrubbing() && requests.size()==count+2 && requests.back().command==Command::seek);
        CHECK_NEAR(requests.back().at,6-main.frame,1e-6);
        CHECK(capture(root)!=scrubbingFrame);
    }
    SendMessageW(list,WM_KEYDOWN,VK_INSERT,0);
    CHECK(requests.back().command==Command::insert && requests.back().names.at(0)=="Special");
    {
        RECT source{};
        SendMessageW(list,LB_GETITEMRECT,2,LPARAM(&source));
        auto start=MAKELPARAM(px(45),(source.top+source.bottom)/2);
        auto dest=[&](Id id) {
            auto r=box(id);
            return MAKELPARAM((r.right+px(3)+area.right-px(6))/2,(r.top+r.bottom)/2-box(List).top);
        };
        auto prior=requests.size();
        SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,start);
        SendMessageW(list,WM_SYSKEYDOWN,VK_MENU,0);
        SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,dest(Overlay1));
        SendMessageW(list,WM_SYSKEYDOWN,VK_ESCAPE,0);
        CHECK(!GetCapture() && requests.size()==prior);
        for (auto target:{Overlay2,MainLane}) {
            SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,start);
            SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,dest(target));
            SendMessageW(list,WM_SYSKEYDOWN,VK_MENU,0);
            if (target==MainLane) snap("replace-preview");
            CHECK(requests.size()==prior);
            SendMessageW(list,WM_LBUTTONUP,0,dest(target));
        }
        CHECK(requests.size()==prior+1 && requests.back().track==0);
    }
    CHECK(requests.back().command==Command::replaceClip && requests.back().names.at(1)=="Special" && requests.back().at==2);
    append();
    CHECK(requests.back().command==Command::append && requests.back().names.at(0)=="Special");
    SendMessageW(list,WM_KEYDOWN,VK_ESCAPE,0);
    CHECK(!IsWindowEnabled(get(InEdit)));
    main.now=4.5;view.update(s);
    CHECK(!IsWindowEnabled(get(InEdit)));
    main.now=2.4;view.update(s);
    POINT pos{};MapWindowPoints(list,root,&pos,1);
    auto centerY=[&](Id id) {
        auto r=box(id);
        return (r.top+r.bottom)/2;
    };
    RECT listBox{};GetClientRect(list,&listBox);
    CHECK(centerY(MainLane)>pos.y+listBox.bottom && centerY(Overlay2)>centerY(Overlay1));
    int left=box(MainLane).right+px(3);
    auto hit=[&](int sec){return MAKELPARAM(left+(area.right-left-px(6))*sec/6,centerY(MainLane));};
    {
        auto sample=s;
        auto name="动画 & Attack_Loop_"+std::string(90,'x')+"_End";
        auto withLongName=std::make_shared<Rig>(*s.rig);
        withLongName->actions.push_back({name,.1});
        sample.rig=withLongName;
        sample.lanes[0].clips[0].name=name;
        sample.lanes[0].clips[0].range.length=.1;
        view.update(sample);
        auto narrow=MAKELPARAM(left+1,centerY(MainLane));
        auto hover=[&](LPARAM pos) {
            SendMessageW(root,WM_MOUSEMOVE,0,pos);
            return tipAt(root,pos);
        };
        auto prior=requests.size();
        CHECK(hover(narrow)==L"动画 & Attack_Loop_"+std::wstring(90,L'x')+L"_End");
        CHECK(hover(hit(1)).empty());
        CHECK(hover(hit(3))==L"Interact");
        sample.lanes[0].clips[1].name="Updated";
        view.update(sample);
        CHECK(tipAt(root,hit(3)).empty());
        CHECK(hover(hit(3))==L"Updated  （缺失，Alt 拖入动画替换）");
        snap("missing-clip");
        sample.lanes[0].clips[1].name="Interact";
        view.update(sample);
        auto overlayPoint=MAKELPARAM(LOWORD(hit(3)),centerY(Overlay1));
        CHECK(hover(overlayPoint)==L"Idle");
        SendMessageW(root,WM_MOUSELEAVE,0,0);
        CHECK(tipAt(root,overlayPoint).empty());
        CHECK(hover(hit(3))==L"Interact");
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(3));
        CHECK(tipAt(root,hit(3)).empty());
        SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,hit(5));
        CHECK(tipAt(root,hit(5)).empty());
        SendMessageW(list,WM_KEYDOWN,VK_ESCAPE,0);
        CHECK(requests.size()==prior);
        view.update(s);
    }
    POINT pivot{LOWORD(hit(3)),centerY(MainLane)};ClientToScreen(root,&pivot);
    auto screen=MAKELPARAM(pivot.x,pivot.y);
    SendMessageW(root,WM_MOUSEMOVE,0,hit(3));
    CHECK(tipAt(root,hit(3))==L"Interact");
    SendMessageW(list,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA*2),screen);
    CHECK(tipAt(root,hit(3)).empty());
    snap("zoom");
    {
        // Moving the viewport must never seek, alter a clip, or follow the pointer vertically.
        auto prior=requests.size();
        int y=box(AddLane).bottom+px(8);
        auto bar=[&](int sec){return MAKELPARAM(LOWORD(hit(sec)),y);};
        auto drag=[&](LPARAM from,LPARAM to,bool hand=false) {
            auto key=hand?MK_MBUTTON:MK_LBUTTON;
            SendMessageW(root,hand?WM_MBUTTONDOWN:WM_LBUTTONDOWN,key,from);
            CHECK(GetCapture()==root);
            SendMessageW(root,WM_MOUSEMOVE,key,to);
            SendMessageW(root,hand?WM_MBUTTONUP:WM_LBUTTONUP,0,to);
            CHECK(!GetCapture() && requests.size()==prior);
        };
        auto zoomed=capture(root);
        if (width==320) {
            auto previous=box(MainLane);
            button(WideTimeline);
            auto editor=GetParent(root);
            CHECK(editor!=host && GetWindow(editor,GW_OWNER)==host);
            RECT wide{};
            GetClientRect(root,&wide);
            CHECK(wide.right>area.right && box(List).bottom<box(MainLane).top);
            CHECK(box(Overlay2).bottom<box(Cycles).top && box(AutoSnap).right>area.right);
            CHECK(box(InEdit).top==box(Cycles).top && box(InEdit).left>box(MixEdit).right);
            checkSpeedLabels();
            snap("wide");
            auto splitY=box(List).bottom+px(3);
            auto mainTop=box(MainLane).top;
            SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(px(40),splitY));
            SendMessageW(root,WM_LBUTTONUP,0,MAKELPARAM(px(40),splitY+px(18)));
            auto moved=box(MainLane).top;
            CHECK(moved>mainTop && !GetCapture());
            SetWindowPos(editor,nullptr,0,0,wide.right-px(60),wide.bottom,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
            CHECK(box(AutoSnap).right<wide.right-px(60));
            auto seekWidth=box(AutoSnap).right;
            SendMessageW(host,WM_SIZE,SIZE_RESTORED,MAKELPARAM(area.right,area.bottom));
            CHECK(box(AutoSnap).right==seekWidth);
            SendMessageW(editor,WM_CLOSE,0,0);
            CHECK(!IsWindow(editor) && GetParent(root)==host && box(MainLane).top==previous.top);
            CHECK(capture(root)==zoomed && requests.size()==prior);
            button(WideTimeline);
            CHECK(std::abs(box(MainLane).top-moved)<=3);
            button(WideTimeline);
            CHECK(GetParent(root)==host && capture(root)==zoomed);
            button(WideTimeline);
            auto hint=FindWindowExW(host,nullptr,L"SpineAE.Timeline",nullptr);
            CHECK(hint);
            SendMessageW(hint,WM_LBUTTONDOWN,MK_LBUTTON,0);
            CHECK(GetParent(root)==host && !IsWindow(hint) && capture(root)==zoomed);
        }
        drag(bar(3),hit(0));
        auto start=capture(root);
        CHECK(start!=zoomed);
        drag(hit(1),hit(5),true);
        CHECK(capture(root)==start);
        drag(hit(5),MAKELPARAM(-area.right,0),true);
        auto end=capture(root);
        CHECK(end!=start && end!=zoomed);
        drag(bar(0),bar(0));
        CHECK(capture(root)==start);
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,bar(1));
        SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,hit(5));
        SendMessageW(list,WM_KEYDOWN,VK_ESCAPE,0);
        CHECK(!GetCapture() && capture(root)==start && requests.size()==prior);
        drag(hit(3),hit(3),true);
        auto full=capture(root);
        CHECK(full!=start);
        drag(hit(3),hit(3),true);
        CHECK(capture(root)==start);
        button(TimelineRange);
        CHECK(capture(root)==full && requests.size()==prior);
        button(TimelineRange);
        CHECK(capture(root)==start);
        drag(hit(3),hit(3),true);
        if (height>=420) {
            // The zero label straddles the first tick, including at non-default DPI.
            int top=box(MainLane).top;
            int lo=left+px(10),hi=left-px(10);
            for (int y=top-px(20);y<top-px(8);++y)
                for (int x=left-px(10);x<=left+px(10);++x)
                    if (full[(y*area.right+x)*4+1]>80) {lo=std::min(lo,x);hi=std::max(hi,x);}
            CHECK(lo<left && hi>left && std::abs(lo+hi-2*left)<=px(2));
        }
        drag(bar(0),bar(2));
        auto resized=capture(root);
        CHECK(resized!=full);
        drag(MAKELPARAM(LOWORD(hit(6))-2,y),bar(3));
        CHECK(capture(root)!=resized);
        drag(hit(3),hit(3),true);
        CHECK(capture(root)==full);
        SendMessageW(list,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA*2),screen);
        CHECK(capture(root)==zoomed && requests.size()==prior);
        drag(hit(3),hit(3),true);
        // Alt anchors the wheel under the pointer. Rolling at the left edge
        // must produce the same view as zooming then panning to the start.
        BYTE altKeys[256]{};altKeys[VK_MENU]=0x80;
        CHECK(SetKeyboardState(altKeys));
        // Short docks reduce panel DPI. Derive the gap from the actual row height.
        int listHeight=int(SendMessageW(list,LB_GETITEMHEIGHT,0,0));
        POINT origin{box(MainLane).right+MulDiv(3,listHeight,22),centerY(MainLane)};
        ClientToScreen(root,&origin);
        SendMessageW(list,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA*2),MAKELPARAM(origin.x,origin.y));
        CHECK(SetKeyboardState(plain));
        CHECK(capture(root)==start);
        SendMessageW(list,WM_MOUSEWHEEL,MAKEWPARAM(MK_SHIFT,-WHEEL_DELTA),screen);
        auto shifted=capture(root);
        CHECK(shifted!=start && requests.size()==prior);
        drag(hit(3),hit(3),true);
        button(TimelineRange);
        CHECK(capture(root)==shifted && requests.size()==prior);
        SendMessageW(list,WM_MOUSEWHEEL,MAKEWPARAM(0,-WHEEL_DELTA*3),screen);
        CHECK(capture(root)==full);
        button(TimelineRange);
        CHECK(capture(root)==shifted);
        button(TimelineRange);
        SendMessageW(list,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA*2),screen);
    }
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(1));
    SendMessageW(root,WM_LBUTTONUP,0,hit(1));
    SetWindowTextW(get(Cycles),L"3");SendMessageW(get(Cycles),WM_KEYDOWN,VK_RETURN,0);
    CHECK(requests.back().command==Command::trim && requests.back().at==2);
    SendMessageW(list,WM_MOUSEWHEEL,MAKEWPARAM(MK_SHIFT,WHEEL_DELTA),screen);
    SendMessageW(root,WM_MBUTTONDOWN,MK_MBUTTON,hit(3));
    SendMessageW(root,WM_MBUTTONUP,0,hit(3));
    main.clips[0].range={2,1,1};main.clips[1].range={2,0};main.clips[2].range={2,0};
    auto checkMix=[&](double length,double manual,const wchar_t* expected) {
        main.clips[0].range.length=length;
        main.clips[1].mix=manual;
        view.update(s);
        wchar_t label[32]{};
        GetWindowTextW(get(MixEdit),label,32);
        CHECK(IsWindowEnabled(get(MixEdit)) && std::wstring(label)==expected);
    };
    checkMix(2,-1,L"0");
    checkMix(2.25,-1,L"0.25");
    checkMix(2.25,0,L"0");
    checkMix(2,.4,L"0.4");
    auto beforeNav=requests.size();
    SendMessageW(list,WM_KEYDOWN,VK_LEFT,0);
    CHECK(!IsWindowEnabled(get(MixEdit)));
    SendMessageW(list,WM_KEYDOWN,VK_RIGHT,0);
    checkMix(2,.4,L"0.4");
    CHECK(requests.size()==beforeNav);
    checkMix(1.9,-1,L"0");
    checkMix(2,-1,L"0");
    n=requests.size();
    auto y=centerY(MainLane),step=centerY(Overlay1)-y;
    auto atY=[&](int sec,int rowY){return MAKELPARAM(LOWORD(hit(sec)),rowY);};
    // Horizontal edits tolerate the ruler, gaps, neighboring edges and leaving the window.
    for (auto rowY:{y-step,y+step/2,y+step*2/3,LONG(-5)}) {
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(1));
        SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,atY(2,rowY));
        CHECK(GetCapture()==root);
        SendMessageW(root,WM_LBUTTONUP,0,atY(3,rowY));
        CHECK(requests.size()==++n && requests.back().targetTrack()==0 && requests.back().reorder==1);
    }
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(1));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,atY(3,centerY(Overlay2)));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,hit(3));
    SendMessageW(root,WM_LBUTTONUP,0,atY(3,y-step));
    CHECK(requests.size()==++n && requests.back().targetTrack()==0 && requests.back().reorder==1);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(5));
    SendMessageW(root,WM_LBUTTONUP,0,MAKELPARAM(-10,y-step));
    CHECK(requests.size()==++n && requests.back().targetTrack()==0 && requests.back().reorder==0);
    // A real conflict is still blocked. Keep dragging to a free time without starting over.
    auto conflict=atY(3,centerY(Overlay1));
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(3));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,conflict);
    snap("conflict");
    SendMessageW(root,WM_LBUTTONUP,0,conflict);
    CHECK(requests.size()==n);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(3));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,conflict);
    SendMessageW(root,WM_LBUTTONUP,0,atY(4,y+step*3/2));
    CHECK(requests.size()==++n && requests.back().targetTrack()==1);
    CHECK_NEAR(requests.back().at,3,.05);
    auto edge=atY(1,y+step/2-px(3));
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,edge);
    SendMessageW(root,WM_LBUTTONUP,0,atY(3,y+step*4/5));
    CHECK(requests.size()==++n && requests.back().targetTrack()==0 && requests.back().reorder==1);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(1));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,atY(3,-5));
    SendMessageW(list,WM_KEYDOWN,VK_ESCAPE,0);
    SendMessageW(root,WM_LBUTTONUP,0,hit(3));
    CHECK(!GetCapture() && requests.size()==n);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(1));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,hit(3));
    snap("swap");
    SendMessageW(root,WM_LBUTTONUP,0,hit(3));
    CHECK(requests.size()==++n && requests.back().reorder==1);
    auto& swapped=requests.back().edit->lane(0)->after;
    CHECK(swapped[0].name=="Interact" && swapped[1].name=="Idle" && swapped[1].at==2 && swapped[1].range.flip==1);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(1));
    auto lower=MAKELPARAM(LOWORD(hit(3)),centerY(Overlay2));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,lower);
    snap("transfer");
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,atY(3,y+step*4/3));
    SendMessageW(root,WM_LBUTTONUP,0,atY(3,y+step*3/2));
    CHECK(requests.size()==++n && requests.back().targetTrack()==2 && requests.back().edit->lane(0)->after.size()==2);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(1));
    SendMessageW(root,WM_LBUTTONUP,MK_CONTROL,lower);
    CHECK(requests.size()==++n && !requests.back().copy && requests.back().edit->lane(0));
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(1));
    SendMessageW(root,WM_LBUTTONUP,0,hit(1));
    SendMessageW(list,WM_KEYDOWN,VK_DELETE,0);
    CHECK(requests.size()==++n && requests.back().command==Command::removeSwitch && requests.back().at==0);
    // Main-track snap (P) is enabled by default, pulling gap drops to the previous tail.
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(2));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,hit(3));
    snap("main-snap");
    SendMessageW(root,WM_LBUTTONUP,0,hit(3));
    CHECK(requests.size()==n);
    button(MainSnap);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(2));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,hit(3));
    snap("move");
    SendMessageW(root,WM_LBUTTONUP,0,hit(3));
    CHECK(requests.size()==n+1 && requests.back().command==Command::moveSwitch);
    CHECK(requests.back().at==3 && requests.back().from==2 && requests.back().names.at(0)=="Interact");
    main.uniform=true;view.update(s);
    snap("toolbar");
    int nearX=left+int((area.right-left-px(6))*.4)+px(3);
    auto nearby=MAKELPARAM(nearX,centerY(MainLane));
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(2));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,nearby);
    snap("snap");
    SendMessageW(root,WM_LBUTTONUP,0,nearby);
    CHECK_NEAR(requests.back().at,2.4,1e-5);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(2));
    SendMessageW(root,WM_LBUTTONUP,MK_CONTROL,nearby);
    CHECK(requests.back().at>2.4 && !requests.back().copy);
    n+=3;
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(2));
    SendMessageW(root,WM_LBUTTONUP,0,hit(5));
    CHECK(requests.size()==n+1 && requests.back().reorder==2);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(3));
    SendMessageW(root,WM_KEYDOWN,VK_ESCAPE,0);
    SendMessageW(root,WM_LBUTTONUP,0,hit(3));
    CHECK(requests.size()==n+1);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(3));
    SendMessageW(root,WM_LBUTTONUP,0,hit(3));
    CHECK(requests.size()==n+1);
    main.now=.1;view.update(s);
    SetWindowTextW(get(Cycles),L"17");SendMessageW(get(Cycles),WM_KEYDOWN,VK_RETURN,0);
    CHECK(requests.back().command==Command::trim && requests.back().passes==17 && requests.back().at==2);
    main.now=2.4;view.update(s);
    auto handle=MAKELPARAM(LOWORD(hit(4))-px(3),centerY(MainLane));
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,handle);
    auto below=MAKELPARAM(LOWORD(hit(3)),centerY(Overlay2));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON|MK_SHIFT,below);
    snap("trim");
    SendMessageW(root,WM_LBUTTONUP,MK_SHIFT,below);
    CHECK(requests.back().track==0);
    CHECK(requests.back().command==Command::trim && requests.back().at==2);
    CHECK_NEAR(requests.back().range.length,1,1e-5);
    // Dragging the leading edge left must catch the previous tail before reordering.
    auto original=main;
    main.clips={{0,"Idle",-1,{2,1}},{4,"Interact",-1,{1,1}}};
    view.update(s);
    auto seam=[&](int offset){return MAKELPARAM(LOWORD(hit(2))+px(offset),y);};
    {
        BYTE alt[256]{};alt[VK_MENU]=0x80;
        CHECK(SetKeyboardState(alt));
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(4));
        CHECK(SetKeyboardState(plain));
        view.syncTime(4.5);
        auto point=MAKELPARAM((LOWORD(hit(4))+LOWORD(hit(5)))/2+px(2),y);
        SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON|MK_SHIFT,point);
        wchar_t text[32]{};
        GetWindowTextW(get(InEdit),text,32);
        double shown=std::wcstod(text,nullptr);
        CHECK(shown>0);
        SendMessageW(root,WM_LBUTTONUP,MK_SHIFT,point);
        CHECK(requests.back().command==Command::trimIn);
        CHECK_NEAR(requests.back().at,4.5,.001);
        CHECK_NEAR(requests.back().range.in,shown,.001);
        view.syncTime(main.now);
    }
    auto join=requests.size();
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(4));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,seam(5));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,seam(-11));
    auto previewMix=[&] {
        wchar_t label[32]{};
        GetWindowTextW(get(MixEdit),label,32);
        return std::wcstod(label,nullptr);
    };
    CHECK(previewMix()==0);
    snap("join");
    SendMessageW(root,WM_LBUTTONUP,0,seam(-11));
    CHECK(requests.size()==++join && requests.back().reorder<0 && requests.back().at==2);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(4));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,seam(3));
    SendMessageW(root,WM_LBUTTONUP,0,seam(-18));
    CHECK(requests.size()==++join && requests.back().reorder==0);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(4));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,seam(3));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON|MK_CONTROL,seam(-3));
    CHECK(previewMix()>0);
    SendMessageW(root,WM_LBUTTONUP,MK_CONTROL,seam(-3));
    CHECK(previewMix()==0);
    CHECK(requests.size()==++join && requests.back().reorder<0 && requests.back().at<2);
    // Main-track gap closing (P) and edge alignment (N) are independent.
    button(AutoSnap);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(4));
    SendMessageW(root,WM_LBUTTONUP,0,seam(5));
    CHECK(requests.size()==++join && requests.back().at>2);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(4));
    SendMessageW(root,WM_LBUTTONUP,0,seam(-3));
    CHECK(requests.size()==++join && requests.back().reorder<0 && requests.back().at<2);
    // Shift forces alignment even when Auto Snap is off.
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(4));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,seam(3));
    key(VK_SHIFT);
    SendMessageW(root,WM_LBUTTONUP,MK_SHIFT,seam(3));
    CHECK(requests.size()==++join && requests.back().at==2);
    // With the magnet off a modifier pressed midway through a drag must
    // immediately snap to the current-time tick, and Ctrl must release it.
    view.syncTime(3);
    auto nearNow=MAKELPARAM(LOWORD(hit(3))+px(3),y);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(4));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,nearNow);
    key(VK_SHIFT,false,true);
    SendMessageW(root,WM_LBUTTONUP,MK_SHIFT,nearNow);
    CHECK(requests.size()==++join && requests.back().at==3);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(4));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON|MK_SHIFT,nearNow);
    key(VK_CONTROL,true);
    SendMessageW(root,WM_LBUTTONUP,MK_CONTROL,nearNow);
    CHECK(requests.size()==++join && requests.back().at>3 && !requests.back().copy);
    view.syncTime(main.now);
    auto mark=MAKELPARAM(LOWORD(seam(3)),box(MainLane).top-px(3));
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON|MK_SHIFT,mark);
    SendMessageW(root,WM_LBUTTONUP,MK_SHIFT,mark);
    CHECK(requests.size()==++join && requests.back().command==Command::seek && requests.back().at==2);
    SendMessageW(list,WM_KEYDOWN,'P',0);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(4));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,hit(3));
    SendMessageW(root,WM_LBUTTONUP,0,hit(3));
    CHECK(requests.size()==++join && requests.back().at==2);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(4));
    SendMessageW(root,WM_LBUTTONUP,MK_SHIFT,hit(3));
    CHECK(requests.size()==++join && requests.back().at==3);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(1));
    SendMessageW(root,WM_LBUTTONUP,0,MAKELPARAM((LOWORD(hit(4))+LOWORD(hit(5)))/2,y));
    CHECK(requests.size()==++join && requests.back().reorder==1);
    button(MainSnap);
    SendMessageW(list,WM_KEYDOWN,'N',0);
    auto overlay=s.lanes[1];
    s.lanes[1].clips={{3,"Idle",-1,{.5,1}}};
    view.update(s);
    auto cross=MAKELPARAM(LOWORD(hit(3))+px(3),y);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(4));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,cross);
    snap("cross-snap");
    SendMessageW(root,WM_LBUTTONUP,0,cross);
    CHECK(requests.size()==++join && requests.back().track==0 && requests.back().at==3);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,seam(-3));
    SendMessageW(root,WM_LBUTTONUP,0,cross);
    CHECK(requests.size()==++join && requests.back().command==Command::trim && requests.back().range.length==3);
    s.lanes[1].enabled=false;
    view.update(s);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(4));
    SendMessageW(root,WM_LBUTTONUP,0,cross);
    CHECK(requests.size()==++join && requests.back().at>3);
    s.lanes[1]=overlay;
    view.update(s);
    auto listPick=MAKELPARAM(px(70),px(10));
    auto fromList=[&](int offset){return MAKELPARAM(LOWORD(seam(offset)),y-pos.y);};
    SendMessageW(list,LB_SETTOPINDEX,0,0);
    // Start close to the seam. On narrow docks the time tick at 2.4 s is
    // also inside the snap radius and is the nearer target at +6 pixels.
    SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON|MK_SHIFT,listPick);
    SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON|MK_SHIFT,fromList(2));
    SendMessageW(list,WM_LBUTTONUP,MK_SHIFT,fromList(2));
    CHECK(requests.size()==++join && requests.back().command==Command::drop && requests.back().at==2);
    SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,listPick);
    SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,fromList(6));
    SendMessageW(list,WM_LBUTTONUP,0,fromList(-10));
    CHECK(requests.size()==++join && requests.back().command==Command::drop && requests.back().at==2);
    // The trailing edge can also dock before the next clip.
    main.clips[0].range.length=1;
    view.update(s);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(0));
    SendMessageW(root,WM_LBUTTONUP,0,MAKELPARAM(LOWORD(hit(3))+px(4),y));
    CHECK(requests.size()==++join && requests.back().reorder<0 && requests.back().at==3);
    // At 200% an Idle cycle is 1.2s. Ctrl+Shift locks the trim to whole cycles.
    main.clips={{0,"Idle",-1,{1.2,0,1}}};
    main.rate=200;
    view.update(s);
    auto timePoint=[&](double t,int dx=0) {
        return MAKELPARAM(left+int(std::round((area.right-left-px(6))*t/6))+px(dx),y);
    };
    auto cyclesAre=[&](const wchar_t* value) {
        wchar_t label[32]{};
        GetWindowTextW(get(Cycles),label,32);
        return std::wstring(label)==value;
    };
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON|MK_CONTROL|MK_SHIFT,timePoint(1.2,-3));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON|MK_CONTROL|MK_SHIFT,timePoint(2.85));
    CHECK(cyclesAre(L"2"));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON|MK_CONTROL|MK_SHIFT,timePoint(3.15));
    CHECK(cyclesAre(L"3"));
    snap("step");
    SendMessageW(root,WM_LBUTTONUP,MK_CONTROL|MK_SHIFT,timePoint(3.15));
    CHECK(requests.size()==++join && requests.back().command==Command::trim);
    CHECK(requests.back().range.loop==1 && requests.back().range.flip==1);
    CHECK_NEAR(requests.back().range.length,3.6,1e-5);
    main.clips[0].range=requests.back().range;
    main.clips.push_back({4.6,"Interact"});
    view.update(s);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,timePoint(3.6,-3));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,timePoint(2.85));
    key(VK_CONTROL,true,true);
    CHECK(cyclesAre(L"2"));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON|MK_CONTROL|MK_SHIFT,timePoint(5.8));
    CHECK(cyclesAre(L"3"));
    snap("limit");
    SendMessageW(root,WM_LBUTTONUP,MK_CONTROL|MK_SHIFT,timePoint(.2));
    CHECK(requests.size()==++join);
    CHECK_NEAR(requests.back().range.length,1.2,1e-5);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,timePoint(3.6,-3));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON|MK_CONTROL|MK_SHIFT,timePoint(2.2));
    CHECK(cyclesAre(L"2"));
    SendMessageW(list,WM_KEYDOWN,VK_ESCAPE,0);
    CHECK(cyclesAre(L"3") && requests.size()==join);
    // Rounding happens once at the final boundary, even with reverse playback.
    main.rate=-175;
    main.clips={{1,"Idle",-1,{1.4,1}},{5.1,"Interact"}};
    view.update(s);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,timePoint(2.4,-3));
    SendMessageW(root,WM_LBUTTONUP,MK_CONTROL|MK_SHIFT,timePoint(5.8));
    CHECK(requests.size()==++join && requests.back().at==1);
    CHECK_NEAR(requests.back().range.length,4.1,1e-5);
    main.clips={{0,"Idle",-1,{3.6,1}}};
    main.uniform=false;
    view.update(s);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,timePoint(3.6,-3));
    SendMessageW(root,WM_LBUTTONUP,MK_CONTROL|MK_SHIFT,timePoint(2.85));
    CHECK(requests.size()==join);
    main=original;
    main.clips[1].range={.5,1};
    view.update(s);
    {
        auto from=atY(3,centerY(Overlay2)),to=hit(1);
        auto prior=requests.size();
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,from);
        SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,to);
        CHECK(GetCapture()==root);
        snap("marquee");
        SendMessageW(root,WM_LBUTTONUP,0,to);
        CHECK(!GetCapture() && !IsWindowEnabled(get(Cycles)) && requests.size()==prior);
        auto selected=capture(root);
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON|MK_SHIFT,from);
        SendMessageW(root,WM_LBUTTONUP,MK_SHIFT,to);
        key(VK_DELETE);
        CHECK(requests.size()==prior);
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,from);
        SendMessageW(root,WM_LBUTTONUP,0,to);
        CHECK(capture(root)==selected);
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,from);
        SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,hit(5));
        SendMessageW(list,WM_KEYDOWN,VK_ESCAPE,0);
        CHECK(!GetCapture() && capture(root)==selected);
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,to);
        SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,hit(2));
        SendMessageW(root,WM_LBUTTONUP,0,hit(2));
        CHECK(requests.size()==prior+1 && requests.back().group.size()==4);
        auto edit=requests.back().edit;
        CHECK(edit && edit->changes.size()==2 && edit->selection.size()==4);
        auto moved=s;
        for (auto& change:edit->changes) moved.lanes[change.track].clips=change.after;
        view.update(moved);
        SendMessageW(list,WM_KEYDOWN,VK_DELETE,0);
        CHECK(requests.size()==prior+2 && requests.back().command==Command::removeSwitch);
        CHECK(requests.back().edit->lane(0)->after.size()==1 && requests.back().edit->lane(1)->after.empty());
        view.update(s);
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(1));
        SendMessageW(root,WM_LBUTTONUP,0,hit(1));
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON|MK_CONTROL,hit(5));
        SendMessageW(root,WM_LBUTTONUP,MK_CONTROL,hit(5));
        CHECK(!IsWindowEnabled(get(Cycles)));
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON|MK_CONTROL,hit(5));
        SendMessageW(root,WM_LBUTTONUP,MK_CONTROL,hit(5));
        CHECK(IsWindowEnabled(get(Cycles)));
        BYTE savedKeys[256]{},alt[256]{};
        CHECK(GetKeyboardState(savedKeys));
        alt[VK_MENU]=0x80;
        CHECK(SetKeyboardState(alt));
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(1));
        SendMessageW(root,WM_LBUTTONUP,0,hit(5));
        CHECK(SetKeyboardState(savedKeys));
        CHECK(!IsWindowEnabled(get(Cycles)) && requests.size()==prior+2);
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON|MK_CONTROL,hit(1));
        SendMessageW(root,WM_LBUTTONUP,MK_CONTROL,hit(2));
        CHECK(requests.back().group.size()==3 && !requests.back().copy);
        SendMessageW(list,WM_KEYDOWN,VK_ESCAPE,0);
        CHECK(!IsWindowEnabled(get(Cycles)));
    }
    auto beforeBlank=requests.size();
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,hit(3));
    SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,hit(4));
    SendMessageW(root,WM_LBUTTONUP,0,hit(4));
    CHECK(requests.size()==beforeBlank && !IsWindowEnabled(get(Cycles)));
    main.clips[1].range={};
    view.update(s);
    auto pick=listPick;
    auto drop=MAKELPARAM(LOWORD(hit(3)),centerY(Overlay2)-pos.y);
    SendMessageW(list,LB_SETTOPINDEX,0,0);
    SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,pick);
    SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(px(80),px(55)));
    snap("drag");
    SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,drop);
    snap("drop");
    auto pastDrop=MAKELPARAM(LOWORD(drop),HIWORD(drop)+step/2+px(1));
    SendMessageW(list,WM_LBUTTONUP,0,pastDrop);
    CHECK(requests.back().command==Command::drop && requests.back().names.at(0)=="Idle" && requests.back().at==3);
    CHECK(requests.back().track==2 && !IsWindowEnabled(get(ClearSearch)));
    CHECK_NEAR(requests.back().range.length,2.4,1e-5);
    CHECK(requests.back().range.loop==1);
    auto occupied=MAKELPARAM(LOWORD(hit(2)),centerY(MainLane)-pos.y);
    auto beforeOccupied=requests.size();
    SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,pick);
    SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,drop);
    SendMessageW(list,WM_LBUTTONUP,0,pick);
    CHECK(requests.size()==beforeOccupied);
    SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,pick);
    SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,occupied);
    SendMessageW(list,WM_LBUTTONUP,0,occupied);
    CHECK(requests.size()==beforeOccupied);
    s.lanes[2].clips={{3,"Idle"}};
    s.lanes[2].enabled=s.lanes[2].keyedStart=true;
    view.update(s);
    CHECK(shown(Enable2) && !shown(Close2));
    button(Enable2);CHECK(requests.back().command==Command::enableTrack && requests.back().track==2);
    button(Overlay1);
    append();CHECK(requests.back().command==Command::append && requests.back().track==1);
    CHECK(IsWindowEnabled(get(MixEdit)));
    s.lanes[2]={{{2.2,"Interact",-1,{.85,0}},{4.2,"Interact",-1,{.85,0}}},0,6,2.4,0,1./30,"Interact",100,true,false,true,true};
    main.clips[0].range={2.45,0};
    s.lanes[1].uniform=true;
    s.lanes[1].clips[1].range={3.2,1};
    view.update(s);
    wchar_t countLabel[16]{};
    GetWindowTextW(get(Cycles),countLabel,16);
    CHECK(std::wstring(countLabel)==L"1");
    snap("overlay");
    auto body=MAKELPARAM(LOWORD(hit(3)),centerY(Overlay1));
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,body);
    SendMessageW(root,WM_LBUTTONUP,MK_CONTROL,MAKELPARAM(LOWORD(hit(4)),centerY(Overlay1)));
    CHECK(requests.back().command==Command::moveSwitch && requests.back().from==2);
    CHECK_NEAR(requests.back().at,3,.05);
    SetWindowTextW(get(MixEdit),L"0.24");SendMessageW(get(MixEdit),WM_KEYDOWN,VK_RETURN,0);
    CHECK(requests.back().command==Command::transition && requests.back().track==1 &&
          requests.back().at==2 && requests.back().mix==.24);
    // An overlapping tail is a full-height boundary with a wider trim target.
    auto checkBoundary=[&](double end) {
        int x=LOWORD(timePoint(end)),row=centerY(Overlay1);
        // Inspect the tail without the playhead covering the same column.
        view.syncTime(3.1);
        auto pixels=capture(root);
        view.syncTime(2.4);
        auto lineAt=[&](int col) {
            auto lane=box(Overlay1);
            for (int y=lane.top+1;y<lane.bottom-1;++y) {
                auto k=(y*area.right+col)*4;
                if (pixels[k]!=19 || pixels[k+1]!=19 || pixels[k+2]!=19) return false;
            }
            return true;
        };
        CHECK(lineAt(x-1) || lineAt(x) || lineAt(x+1));
        CHECK(!lineAt(LOWORD(timePoint(2,-3))));
        int mid=LOWORD(timePoint((end+2)/2));
        bool diagonal=false;
        for (int col=mid-px(2);col<=mid+px(2);++col)
            diagonal|=pixels[(row*area.right+col)*4+1]<65;
        CHECK(diagonal);
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(x,row));
        SendMessageW(root,WM_LBUTTONUP,MK_CONTROL,body);
        CHECK(requests.back().command==Command::trim && requests.back().track==1 &&
              requests.back().names.front()=="Special" && requests.back().at==.2);
        CHECK_NEAR(requests.back().range.length,2.8,.05);
    };
    checkBoundary(2.4);
    s.lanes[1].clips[0].range.length=2.5;
    s.lanes[1].clips[1].mix=-1;
    view.update(s);
    checkBoundary(2.7);
    SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(LOWORD(timePoint(2)),centerY(Overlay1)));
    SendMessageW(root,WM_LBUTTONUP,MK_CONTROL,body);
    CHECK(requests.back().command==Command::moveSwitch && requests.back().from==2);
    button(MainLane);
    {
        auto sample=s;
        auto& clips=sample.lanes[0].clips;
        clips={{.3,"Idle",.15,{1.2,1,1}},{1.5,"Special",-1,{.6,0}},{2.7,"Interact",-1,{.8,1}}};
        view.update(sample);
        auto choose=[&](int sec,WPARAM mods=0) {
            SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON|mods,hit(sec));
            SendMessageW(root,WM_LBUTTONUP,mods,hit(sec));
        };
        auto start=requests.size();
        choose(1);
        SendMessageW(get(AutoSnap),WM_KEYDOWN,VK_SPACE,0);
        SendMessageW(get(AutoSnap),WM_KEYUP,VK_SPACE,0);
        CHECK(requests.size()==++start && requests.back().command==Command::preview);
        key(VK_SPACE);
        CHECK(requests.size()==++start && requests.back().command==Command::preview && requests.back().layer==s.layer);
        // Key repeat and modified Space must not double-toggle or hijack list selection.
        SendMessageW(list,WM_KEYDOWN,VK_SPACE,1L<<30);
        CHECK(requests.size()==start);
        key(VK_SPACE,true);
        key(VK_SPACE,false,true);
        CHECK(requests.size()==start);
        key(VK_RIGHT,true);
        CHECK(requests.size()==++start && requests.back().command==Command::seek && requests.back().frameStep==1);
        key(VK_LEFT,true,true);
        CHECK(requests.size()==++start && requests.back().frameStep==-10);
        key(VK_NEXT,false,true);
        CHECK(requests.size()==++start && requests.back().frameStep==10);
        key('D',true);
        CHECK(requests.size()==++start && requests.back().copy && requests.back().group.size()==1);
        auto dup=requests.back().edit->lane(0)->after;
        CHECK(dup.size()==4 && std::equal(clips.begin(),clips.end(),dup.begin()));
        CHECK_NEAR(dup.back().at,3.5,1e-5);
        CHECK(dup.back().range==clips.front().range && dup.back().mix==.15);
        auto copied=sample;
        copied.lanes[0].clips=dup;
        view.update(copied);
        key(VK_NEXT,false,true,true);
        CHECK(requests.size()==++start && requests.back().group.count({0,3}) && !requests.back().copy);
        CHECK_NEAR(requests.back().at,10./30,1e-8);
        view.update(sample);
        choose(1);choose(3,MK_SHIFT);
        key('D',true); // No room for a second copy of the three-clip range.
        CHECK(requests.size()==start);
        key(VK_LEFT,false,false,true);
        CHECK(requests.size()==++start && requests.back().group.size()==3);
        CHECK_NEAR(requests.back().at,-1./30,1e-8);
        key('A',true,true);key(VK_DELETE);
        CHECK(requests.size()==start && !IsWindowEnabled(get(InEdit)));
        key('A',true);key(VK_DELETE);
        CHECK(requests.size()==++start && requests.back().group.size()==7);
        choose(1);key(VK_DOWN,true,true);key(VK_DELETE);
        CHECK(requests.size()==++start && requests.back().group.size()==2 && requests.back().group.count({1,0}));
        choose(1);key(VK_F2);key('D',true);
        CHECK(requests.size()==start && !IsWindowEnabled(get(InEdit)));
        // Deselecting on the timeline must not redirect the next Ctrl+A to the action list.
        sample.lanes[0].clips.resize(1);
        sample.lanes[1].clips={{.3,"Special",-1,{1,1}}};
        view.update(sample);
        choose(1);key(VK_DOWN,true,true);key('D',true);
        CHECK(requests.size()==++start && requests.back().copy && requests.back().group.size()==2);
        CHECK(requests.back().edit->changes.size()==2);
        CHECK_NEAR(requests.back().at,1.2,1e-5);
        key(VK_F2);
        // Range bar and footer property commits keep timeline keyboard focus for Spacebar preview.
        int barY=box(AddLane).bottom+px(8);
        auto barMid=MAKELPARAM(LOWORD(hit(3)),barY);
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,barMid);
        SendMessageW(root,WM_LBUTTONUP,0,barMid);
        key(VK_SPACE);
        CHECK(requests.size()==++start && requests.back().command==Command::preview);
        view.update(s);
    }
    auto beforeDouble=requests.size();
    for (auto msg:{WM_LBUTTONDOWN,WM_LBUTTONUP,WM_LBUTTONDBLCLK,WM_LBUTTONUP})
        SendMessageW(list,msg,msg==WM_LBUTTONUP?0:MK_LBUTTON,pick);
    CHECK(requests.size()==beforeDouble+1 && requests.back().command==Command::append && requests.back().names.at(0)=="Idle");
    // Once focus returns to the action list, Spacebar must not trigger AE preview.
    {
        auto beforeListSpace=requests.size();
        key(VK_SPACE);
        CHECK(requests.size()==beforeListSpace);
    }
    SendMessageW(list,WM_KEYDOWN,VK_END,0);
    SendMessageW(list,WM_KEYDOWN,VK_RETURN,0);
    CHECK(requests.back().command==Command::append && requests.back().names.at(0)=="Special");
    main.action="Special";main.clips[1].name="Special";main.rate=72;view.update(s);
    CHECK(!shown(Refresh));
    button(Bones);button(Refresh);CHECK(requests.back().command==Command::refresh);
    button(Actions);CHECK(count()==3);
    row(L"Idle",80);row(L"Special",80,MK_SHIFT);append();
    CHECK(requests.back().names.size()==3 && requests.back().names[1]=="Interact");
    row(L"Interact",80,MK_CONTROL);append();
    CHECK(requests.back().names.size()==2 && requests.back().names[1]=="Special");
    // Keep the exported path when selecting a search result with a shared leaf name.
    rig->actions.push_back({"sample/Attack",1});
    rig->actions.push_back({"other/melee/Attack",1});
    rig->actions.push_back({"sample/Idle",1});
    ++s.revision;view.update(s);
    CHECK(count()==9);
    auto nested=rows(s,Scope::actions,"other/melee/Attack");
    CHECK(nested.size()==3 && nested[0].folder() && nested[1].parent==0 && nested[1].label()=="melee");
    CHECK(nested[2].parent==1 && nested[2].label()=="Attack");
    auto priorFolder=requests.size();
    row(L"sample",80);
    CHECK(count()==7 && requests.size()==priorFolder);
    snap("folder-closed");
    key(VK_RIGHT);CHECK(count()==9);
    key(VK_RETURN);CHECK(count()==7 && requests.size()==priorFolder);
    SetWindowTextW(get(Search),L"sample/Attack");
    CHECK(count()==2);
    row(L"sample/Attack",80);append();
    CHECK(requests.back().command==Command::append && requests.back().names==std::vector<std::string>{"sample/Attack"});
    SetWindowTextW(get(Search),L"");
    CHECK(count()==7);
    row(L"sample",80);CHECK(count()==9);
    snap("action-paths");
    row(L"other/melee/Attack",80);append();
    CHECK(requests.back().names==std::vector<std::string>{"other/melee/Attack"});
    key('A',true);append();
    CHECK(requests.back().names.size()==6);
    rig->actions.resize(3);
    ++s.revision;view.update(s);
    auto otherLayer=s;
    ++otherLayer.layer;
    view.update(otherLayer);
    CHECK(view.animating() && (GetWindowLongW(get(Cycles),GWL_STYLE)&WS_VISIBLE));
    view.update({});
    view.update(s);
    CHECK(view.animating() && (GetWindowLongW(get(Cycles),GWL_STYLE)&WS_VISIBLE));
    button(Skins);CHECK(count()==7);
    CHECK(!shown(Refresh) && !IsWindowEnabled(get(Refresh)));
    auto beforeRefresh=requests.size();
    SendMessageW(root,WM_COMMAND,MAKEWPARAM(Refresh,BN_CLICKED),LPARAM(get(Refresh)));
    CHECK(requests.size()==beforeRefresh);
    CHECK(FindWindowExW(root,nullptr,L"BUTTON",L"添加关键帧")==get(KeySkin));
    CHECK(FindWindowExW(root,nullptr,L"BUTTON",L"恢复默认皮肤")==get(ResetSkins));
    auto apply=box(Apply),insert=box(KeySkin),reset=box(ResetSkins);
    CHECK(insert.top==reset.top && insert.right<reset.left);
    CHECK(apply.top==insert.top?apply.right<insert.left:
          apply.bottom<insert.top && apply.left==insert.left && apply.right==reset.right);
    CHECK(apply.bottom-apply.top==insert.bottom-insert.top && box(List).bottom<apply.top);
    CHECK(apply.top-box(List).bottom<=px(5));
    auto skinDot=[&](const wchar_t* name) {
        int cy=GET_Y_LPARAM(rowPoint(name,9));
        auto pixels=capture(root);
        auto r=box(List);
        int h=int(SendMessageW(list,LB_GETITEMHEIGHT,0,0));
        int x=r.left+MulDiv(19,h,22)/2;
        auto p=&pixels[4*((r.top+cy)*footerClient.right+x)];
        CHECK(p[0]==p[1] && p[1]==p[2]);
        return p[0];
    };
    s.skinId=s.binding.skinId({"夏日","武器 / 长剑"});
    view.update(s);
    CHECK(skinDot(L"夏日")==180 && skinDot(L"武器 / 长剑")==180 && skinDot(L"default")==66);
    CHECK(skinDot(L"武器 ")==39);
    snap("skins-active");
    key(VK_F2);button(KeySkin);
    CHECK(requests.back().command==Command::skinKey && requests.back().names==s.currentSkins());
    CHECK(requests.back().names.size()==2 && !IsWindowEnabled(get(Apply)));
    s.skinKeyed=true;s.skinId=0;view.update(s);
    CHECK(skinDot(L"default")==180 && skinDot(L"夏日")==66);
    key(VK_F2);key(VK_INSERT);
    CHECK(requests.back().command==Command::skinKey && requests.back().names.empty());
    s.skinId=s.binding.skinId({"冬季"});view.update(s);
    CHECK(skinDot(L"冬季")==180 && skinDot(L"default")==66);
    key(VK_ESCAPE);key(VK_INSERT);
    CHECK(requests.back().command==Command::skinKey && requests.back().names==std::vector<std::string>{"冬季"});
    row(L"夏日",80);key(VK_INSERT);
    CHECK(requests.back().command==Command::skinKey && requests.back().names==std::vector<std::string>{"夏日"});
    auto keyedPixels=capture(root);
    auto keyPixel=4*((insert.top+px(3))*footerClient.right+(insert.left+insert.right)/2);
    CHECK(keyedPixels[keyPixel]==keyedPixels[keyPixel+1] && keyedPixels[keyPixel]==keyedPixels[keyPixel+2]);
    s.skinKeyed=false;s.skinId=0;view.update(s);
    auto priorSkin=requests.size();
    row(L"武器 ",80);CHECK(count()==6);
    key(VK_INSERT);CHECK(requests.size()==priorSkin);
    key(VK_SPACE);CHECK(count()==7 && requests.size()==priorSkin);
    row(L"夏日",80);row(L"冬季",80,MK_CONTROL);
    CHECK(requests.size()==priorSkin && FindWindowExW(root,nullptr,L"BUTTON",L"应用皮肤 (2)")==get(Apply));
    row(L"武器 / 长剑",9);
    CHECK(requests.size()==priorSkin+1 && requests.back().command==Command::skins &&
          requests.back().names==std::vector<std::string>{"武器 / 长剑"});
    SendMessageW(list,WM_LBUTTONDBLCLK,MK_LBUTTON,rowPoint(L"武器 / 长剑",9));
    CHECK(requests.size()==priorSkin+1 && FindWindowExW(root,nullptr,L"BUTTON",L"应用皮肤 (1)")==get(Apply));
    row(L"武器 / 长剑",80);CHECK(requests.size()==priorSkin+1);button(Apply);
    CHECK(requests.back().names==std::vector<std::string>{"武器 / 长剑"});
    row(L"夏日",90);row(L"冬季",9,MK_SHIFT);
    CHECK(requests.size()==priorSkin+2 && FindWindowExW(root,nullptr,L"BUTTON",L"应用皮肤 (2)")==get(Apply));
    button(Apply);
    CHECK(requests.back().command==Command::skins && requests.back().names.size()==2);
    button(KeySkin);
    CHECK(requests.back().command==Command::skinKey && requests.back().names.size()==2);
    key(VK_INSERT);
    CHECK(requests.back().command==Command::skinKey && requests.back().names.size()==2);
    CHECK(skinDot(L"default")==180 && skinDot(L"夏日")==66 && skinDot(L"冬季")==66);
    snap("skins");key(VK_F2);
    {
        int h=int(SendMessageW(list,LB_GETITEMHEIGHT,0,0));
        auto base=capture(root);
        auto p=rowPoint(L"夏日",80);
        SendMessageW(list,WM_MOUSEMOVE,0,p);
        auto rowOnly=capture(root);
        SendMessageW(list,WM_MOUSEMOVE,0,MAKELPARAM(MulDiv(9,h,22),HIWORD(p)));
        auto dotHover=capture(root);
        CHECK(dotHover!=rowOnly && dotHover!=base);
        snap("hover-skin-dot");
        SendMessageW(list,WM_MOUSELEAVE,0,0);
        CHECK(capture(root)==base);
    }
    CHECK(!IsWindowEnabled(get(Apply)) && FindWindowExW(root,nullptr,L"BUTTON",L"应用皮肤 (0)")==get(Apply));
    CHECK(skinDot(L"default")==180);
    CHECK(!IsWindowEnabled(get(ClearSearch)));
    button(ResetSkins);
    CHECK(requests.back().command==Command::skins && requests.back().names.empty());
    row(L"夏日",100);button(Apply);
    CHECK(requests.back().names.size()==1 && requests.back().names.front()=="夏日");
    // Exercise per-clip in-point, speed, fade-out edits, tooltips and frame display unit mode.
    button(Actions);
    for (auto id:{Cycles,MixEdit,InEdit,RateEdit,FadeEdit}) {
        auto tip=controlTip(root,get(id));
        CHECK(!tip.empty());
        auto b=box(id);
        auto label=MAKELPARAM(b.left-px(6),(b.top+b.bottom)/2);
        SendMessageW(root,WM_MOUSEMOVE,0,label);
        CHECK(tipAt(root,label)==tip);
    }
    CHECK(controlTip(root,get(InEdit)).find(L"Alt+拖左边界")!=std::wstring::npos);
    CHECK(controlTip(root,get(FadeEdit)).find(L"姿态权重")!=std::wstring::npos);
    // Updating lane clips while hovering a footer tooltip must stay in bounds.
    {
        auto b=box(FadeEdit);
        auto label=MAKELPARAM(b.left-px(6),(b.top+b.bottom)/2);
        auto updated=s;
        updated.lanes[0].clips[0].range.fadeOut=.2;
        view.update(updated);
        CHECK(tipAt(root,label)==controlTip(root,get(FadeEdit)));
        SendMessageW(root,WM_MOUSELEAVE,0,0);
        CHECK(tipAt(root,label).empty());
        view.update(s);
    }
    SetWindowTextW(get(InEdit),L"0.25");SendMessageW(get(InEdit),WM_KEYDOWN,VK_RETURN,0);
    CHECK(requests.back().command==Command::trim); CHECK_NEAR(requests.back().range.in,.25,1e-6);
    SetWindowTextW(get(RateEdit),L"-150");SendMessageW(get(RateEdit),WM_KEYDOWN,VK_RETURN,0);
    CHECK(requests.back().command==Command::trim); CHECK_NEAR(requests.back().range.rate,-1.5,1e-6);
    SetWindowTextW(get(FadeEdit),L"0.3");SendMessageW(get(FadeEdit),WM_KEYDOWN,VK_RETURN,0);
    CHECK(requests.back().command==Command::trim); CHECK_NEAR(requests.back().range.fadeOut,.3,1e-6);
    SetFocus(get(InEdit));SetWindowTextW(get(InEdit),L"0.4");
    auto beforeBlur=requests.size();
    SetFocus(get(RateEdit));
    CHECK(requests.size()==beforeBlur+1);CHECK_NEAR(requests.back().range.in,.4,1e-6);
    SetWindowTextW(get(RateEdit),L"125");SendMessageW(get(RateEdit),WM_KEYDOWN,VK_ESCAPE,0);
    CHECK(requests.size()==beforeBlur+1);
    SendMessageW(get(RateEdit),WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),0);
    CHECK_NEAR(requests.back().range.rate,1.01,1e-6);SetFocus(list);
    SetFocus(get(InEdit));SetWindowTextW(get(InEdit),L"0.6");
    SendMessageW(get(InEdit),WM_KEYDOWN,VK_TAB,0);
    CHECK(GetFocus()==get(RateEdit));CHECK_NEAR(requests.back().range.in,.6,1e-6);
    SetFocus(list);
    SendMessageW(get(RateEdit),WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(2,2));
    SendMessageW(get(RateEdit),WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(2+px(12),2));
    SendMessageW(get(RateEdit),WM_LBUTTONUP,0,MAKELPARAM(2+px(12),2));
    CHECK(requests.back().range.rate>1);
    view.setShowFrames(true);
    SetWindowTextW(get(MixEdit),L"6");SendMessageW(get(MixEdit),WM_KEYDOWN,VK_RETURN,0);
    CHECK_NEAR(requests.back().mix,.2,1e-6);
    SetWindowTextW(get(InEdit),L"15");SendMessageW(get(InEdit),WM_KEYDOWN,VK_RETURN,0);
    CHECK(requests.back().command==Command::trim); CHECK_NEAR(requests.back().range.in,.5,1e-6);
    view.setShowFrames(false);
    if (width==320) button(WideTimeline);
    button(Bones);
    CHECK(GetParent(root)==host);
    button(Expand);CHECK(count()==int(rig->bones.size())+2);
    for (int i=0;i<220;++i) rig->bones.push_back({"arm_"+std::to_string(i),int(rig->bones.size()-1)});
    s.revision+=1;view.update(s);
    auto top=[&](){return SendMessageW(list,LB_GETTOPINDEX,0,0);};
    SendMessageW(list,WM_MOUSEWHEEL,MAKEWPARAM(0,-WHEEL_DELTA),0);
    CHECK(top()==3);
    button(Actions);button(Bones);CHECK(top()==3);
    SetWindowTextW(get(Search),L"arm_");
    SendMessageW(list,LB_SETTOPINDEX,13,0);
    button(Actions);button(Bones);
    CHECK(top()==13 && count()>=220 && GetWindowTextLengthW(get(Search))==4);
    otherLayer=s;otherLayer.layer+=1000;view.update(otherLayer);
    CHECK(!GetWindowTextLengthW(get(Search)) && top()==0);
    view.update(s);CHECK(top()==13 && GetWindowTextLengthW(get(Search))==4);
    SetWindowTextW(get(Search),L"");CHECK(top()==3);
    RECT bounds{};GetClientRect(list,&bounds);
    SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(bounds.right-px(4),px(9)));
    SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(bounds.right-px(4),bounds.bottom-px(2)));
    SendMessageW(list,WM_LBUTTONUP,0,0);
    CHECK(top()==count()-bounds.bottom/px(22));
    row(L"arm_219",9);
    button(Create);CHECK(requests.back().targets.front().name=="arm_219");
    SetWindowTextW(get(Search),L"no_matches");
    CHECK(!count());snap("empty-search");
    CHECK(view.pickedTargets().empty() && !IsWindowEnabled(get(Create)) && !IsWindowEnabled(get(Refresh)));
    CHECK(!IsWindowEnabled(get(ControlBone)) && !IsWindowEnabled(get(UnbindBone)));
    auto beforeEmptyRefresh=requests.size();
    SendMessageW(root,WM_COMMAND,MAKEWPARAM(Refresh,BN_CLICKED),LPARAM(get(Refresh)));
    CHECK(requests.size()==beforeEmptyRefresh);
    SendMessageW(get(Search),WM_KEYDOWN,VK_ESCAPE,0);
    CHECK(count()==int(rig->bones.size())+2 && view.pickedTargets().empty());
    snap("scroll");
    CHECK(!shown(Relink));
    s.rig.reset();s.binding.file=L"Character_A.json";s.error="找不到骨架文件";view.update(s);
    CHECK(shown(Relink) && shown(LockTarget) && box(LockTarget).right<=box(Reload).left &&
          !shown(UndoAction) && !shown(RedoAction) && !shown(ClearSearch));
    snap("missing-source");
    button(Relink);CHECK(requests.back().command==Command::relink && requests.back().layer==s.layer);
    s.error="无法读取骨架文件，请检查文件是否损坏\nJSON 错误码 101";view.update(s);
    snap("broken-json");
    button(Reload);CHECK(requests.back().command==Command::reload);
    button(Replace);CHECK(requests.back().command==Command::replace);
    DestroyWindow(host);
}
static fs::path dialogImage;
static int replaceButton=0;
static void CALLBACK chooseUpdate(HWND,UINT,UINT_PTR timer,DWORD) {
    HWND dlg=nullptr;
    EnumThreadWindows(GetCurrentThreadId(),[](HWND w,LPARAM p)->BOOL {
        if (!GetDlgItem(w,replaceButton?30:100) || !GetDlgItem(w,IDOK)) return TRUE;
        *reinterpret_cast<HWND*>(p)=w;
        return FALSE;
    },LPARAM(&dlg));
    if (!dlg) return;
    KillTimer(nullptr,timer);
    if (replaceButton) {
        if (!dialogImage.empty() && replaceButton==30) capture(dlg,dialogImage);
        if (replaceButton==IDCANCEL) SendMessageW(dlg,WM_CLOSE,0,0);
        else SendDlgItemMessageW(dlg,replaceButton,BM_CLICK,0,0);
        return;
    }
    SendDlgItemMessageW(dlg,100,CB_SETCURSEL,1,0);
    SendMessageW(dlg,WM_COMMAND,MAKEWPARAM(100,CBN_SELCHANGE),LPARAM(GetDlgItem(dlg,100)));
    CheckDlgButton(dlg,23,BST_CHECKED);
    if (!dialogImage.empty()) capture(dlg,dialogImage);
    SendDlgItemMessageW(dlg,22,CB_SETCURSEL,1,0);
    SendDlgItemMessageW(dlg,21,BM_CLICK,0,0);
    SendDlgItemMessageW(dlg,20,BM_CLICK,0,0);
    if (SendDlgItemMessageW(dlg,100,CB_GETCURSEL,0,0)!=1) EndDialog(dlg,IDCANCEL);
    else SendDlgItemMessageW(dlg,IDOK,BM_CLICK,0,0);
}
static void updateDialog(const fs::path& output) {
    if (!output.empty()) dialogImage=output/"replace.png";
    for (int id:{IDCANCEL,30,IDOK}) {
        replaceButton=id;
        CHECK(SetTimer(nullptr,0,20,chooseUpdate));
        auto result=chooseReplacement(nullptr,L"Character_A.json",L"Character_B.skel");
        CHECK(result==(id==IDCANCEL?ReplaceMode::cancel:id==30?ReplaceMode::restart:ReplaceMode::keep));
    }
    replaceButton=0;
    if (!output.empty()) dialogImage=output/"update.png";
    Binding b;
    b.durations={{"Run",1}};
    b.links={{{"arm_L"}},{{"target","hand_R"}}};
    b.skins={"服装 1","服装 2","服装 3"};
    Lanes lanes;
    lanes[0].clips={{0,"Attack"},{1,"Run"}};
    Rig rig;
    rig.actions={{"Attack_01",1},{"Run",1.5}};
    AssetUpdate update(b,lanes,rig);
    CHECK(update.rows.size()>6);
    auto timer=SetTimer(nullptr,0,20,chooseUpdate);
    CHECK(timer);
    CHECK(reviewUpdate(nullptr,update));
    CHECK(update.refresh && update.cycles && update.rows[0].choice==0);
}
int wmain(int argc,wchar_t** argv) {
    return runTest([&] {
        // Windows headers once turned these checks into comma expressions.
        expectError([]{ CHECK_NEAR(0.,1.,.01); },__FILE__);
        Arrangement lane;
        lane.start=2;lane.end=12;lane.frame=.04;
        Viewport area;
        area.zoom(lane,.5,.25);
        CHECK_NEAR(area.start(lane),3.25,1e-8);
        CHECK_NEAR(area.end(lane),8.25,1e-8);
        CHECK(area.offset(lane,4.5,480)==120);
        CHECK_NEAR(area.timeAt(lane,168,480),5,1e-8);
        area.trimLeft(lane,1);
        CHECK_NEAR(area.end(lane)-area.start(lane),4*lane.frame,1e-8);
        area.moveTo(2);
        CHECK_NEAR(area.timeAt(lane,500,500),lane.end-lane.frame,1e-8);
        area.moveTo(-1);area.trimRight(lane,1);
        CHECK(area.left==0 && area.span==1);
        TimelineGesture trim{Gesture::trim};
        trim.seam=2.6;
        trim.target(1,1,false,false);
        CHECK(trim.valid && trim.seam && !trim.stepping);
        trim.target(1,1,true,true);
        CHECK(!trim.seam && trim.stepping);
        lane.clips.resize(2);
        lane.clips[0].at=2;lane.clips[1].at=3;
        CHECK_NEAR(trim.wholeCycles(lane,0,.33,5,4),3,1e-8);
        CHECK(trim.stepLimited && trim.snapped==3);
        trim.target(-1,1,false,false);
        CHECK(!trim.valid && !trim.stepping && !trim.snapped && !trim.stepLimited);
        SetProcessDPIAware();
        InitCommonControls();
        fs::path output=argc>1?argv[1]:fs::path{};
        if (!output.empty()) fs::create_directories(output);
        CHECK(englishPF(1252) && englishPF(932) && !englishPF(936) && !englishPF(CP_UTF8));
        CHECK(platformText("Missing 角色.json",31,{},1252)=="Missing ??.json");
        char group[32]{};
        label(group,sizeof(group),"Ghost_R_Leg_line");
        CHECK(std::string(group)=="Ghost_R_Leg_line");
        CHECK(platformText("角色.json",31,"Animation File",1252)=="Animation File");
        CHECK(platformText("角色.json",31,"Animation File",936)==std::string("\xbd\xc7\xc9\xab.json"));
        CHECK(platformText("A角色",4,"Animation",CP_UTF8)=="A角");
        CHECK(platformText("A角色",4,"Animation",936)==std::string("A\xbd\xc7"));
        language=Language::english;
        CHECK(englishPF(936) && englishPF(CP_UTF8));
        exercise(320,536,output);
        exercise(220,420,output);
        if (!output.empty()) exercise(420,536,output);
        language=Language::chinese;
        updateDialog(output);
        if (!output.empty()) exercise(540,536,output);
        exercise(320,536,output);
        exercise(375,630,output);
        exercise(280,420,output);
        exercise(220,300,output);
        exercise(188,300,output);
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_UNAWARE);
        exercise(318,534,output);
    });
}
