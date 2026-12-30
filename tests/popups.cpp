#include "check.h"
#include "panel/view.h"
#include "panel/dialog.h"
#include "panel/update.h"
#include <windowsx.h>
#include <iostream>
using namespace sae;
using namespace sae::ae;
using namespace sae::ae::panel;
#include "capture.h"

namespace {
fs::path output;
std::function<void(HWND)> task;
std::exception_ptr failure;

void CALLBACK operate(HWND,UINT,UINT_PTR id,DWORD) {
    HWND win=nullptr;
    EnumThreadWindows(GetCurrentThreadId(),[](HWND w,LPARAM p)->BOOL {
        wchar_t cls[32]{};
        GetClassNameW(w,cls,32);
        if (wcscmp(cls,L"#32770") || !IsWindowVisible(w) || !IsWindowEnabled(w)) return TRUE;
        *reinterpret_cast<HWND*>(p)=w;
        return FALSE;
    },LPARAM(&win));
    if (!win) return;
    KillTimer(nullptr,id);
    auto run=std::move(task);
    task=nullptr;
    try {
        CHECK((GetWindowLongW(win,GWL_STYLE)&(WS_CAPTION|WS_BORDER|WS_DLGFRAME))==0);
        run(win);
    } catch (...) {
        failure=std::current_exception();
        EndDialog(win,IDCANCEL);
    }
}
void schedule(std::function<void(HWND)> action) {
    if (failure) std::rethrow_exception(failure);
    CHECK(!task);
    task=std::move(action);
    CHECK(SetTimer(nullptr,0,35,operate));
}
void snap(HWND win,const std::string& name,HWND drop=nullptr) {
    if (output.empty()) return;
    capture(win,output/(name+".png"),drop);
    std::cout<<name<<std::endl;
}
void closeAfter(const char* name) {
    schedule([=](HWND w){
        snap(w,name);
        SendDlgItemMessageW(w,40,BM_CLICK,0,0);
    });
}
void menuAfter(const char* name,HWND base=nullptr) {
    schedule([=](HWND w){
        CHECK(GetCapture()==w);
        SetCursor(LoadCursorW(nullptr,IDC_WAIT));
        SendMessageW(w,WM_MOUSEMOVE,0,MAKELPARAM(1,1));
        CHECK(GetCursor()==LoadCursorW(nullptr,IDC_ARROW));
        snap(base?base:w,name,base?w:nullptr);
        SendMessageW(w,WM_KEYDOWN,VK_ESCAPE,0);
    });
}
void windows() {
    closeAfter("replace");
    CHECK(chooseReplacement(nullptr,L"Character_A.json",L"Character_B.skel")==ReplaceMode::cancel);
    schedule([](HWND w) {
        wchar_t text[100]{};
        GetDlgItemTextW(w,12,text,100);
        CHECK(std::wstring(text)==L"pair.spine [kite]");
        GetDlgItemTextW(w,13,text,100);
        CHECK(std::wstring(text)==L"pair.spine [星星]");
        SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
    });
    CHECK(chooseReplacement(nullptr,L"pair.spine",L"pair.spine","kite","星星")==ReplaceMode::keep);
    std::wstring name=L"Character_A head";
    schedule([](HWND w) {
        SetDlgItemTextW(w,50,L"  头部  ");
        snap(w,"rename-layer");
        SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
    });
    CHECK(editLayerName(nullptr,name) && name==L"头部");
    closeAfter("clear");CHECK(!confirmClear(nullptr));
    closeAfter("error");showError(nullptr,L"无法读取骨架文件，请检查文件是否损坏\nJSON 错误码 101");
    schedule([](HWND w) {
        wchar_t title[64]{},body[256]{},button[32]{};
        GetWindowTextW(w,title,64);
        GetDlgItemTextW(w,50,body,256);
        GetDlgItemTextW(w,IDOK,button,32);
        CHECK(std::wstring(title)==L"⚠ 导入动画失败" && std::wstring(button)==L"确定");
        CHECK(std::wstring(body)==L"当前 JSON 文件中未找到有效的 Spine 动画数据，可能选择了错误的文件。\r\n\r\n"
                                  L"请检查并重新选择 Spine 导出的骨架文件，或直接导入 .spine 工程文件。");
        snap(w,"wrong-json");
        SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
    });
    wrongJson(nullptr);
    closeAfter("import-missing");
    textureReport(nullptr,L"以下图片缺失，请进行检查\n\nCharacter_A_2.png\nweapon/sword");
    schedule([](HWND w) {
        wchar_t title[64]{};
        GetWindowTextW(w,title,64);
        CHECK(!wcsstr(title,L"SpineAE"));
        CHECK(!(GetWindowLongW(GetDlgItem(w,50),GWL_STYLE)&WS_VSCROLL));
        snap(w,"report");
        SendDlgItemMessageW(w,50,EM_SETSEL,0,5);
        menuAfter("read-menu");
        SendDlgItemMessageW(w,50,WM_CONTEXTMENU,0,MAKELPARAM(150,150));
        SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
    });
    textureReport(nullptr,L"Character_A.json   4.2.43\n62 根骨骼   14 个动画   3 个皮肤\n\nCharacter_A.atlas\nCharacter_A.png   2048 × 2048   预乘\nCharacter_A_2.png   1024 × 1024   预乘\n\n贴图完整");
    std::wstring report;
    for (int i=0;i<80;++i) report+=L"Character_"+std::to_wstring(i)+L".json\n";
    schedule([](HWND w) {
        auto edit=GetDlgItem(w,50);
        CHECK(!(GetWindowLongW(edit,GWL_STYLE)&WS_VSCROLL));
        RECT r{};GetWindowRect(edit,&r);
        MapWindowPoints(nullptr,w,reinterpret_cast<POINT*>(&r),2);
        auto point=MAKELPARAM(r.right+5,r.top+3);
        SendMessageW(w,WM_LBUTTONDOWN,MK_LBUTTON,point);
        CHECK(GetCapture()==w);
        auto end=MAKELPARAM(r.right+5,r.bottom);
        SendMessageW(w,WM_MOUSEMOVE,MK_LBUTTON,end);
        SendMessageW(w,WM_LBUTTONUP,0,end);
        int bottom=Edit_GetFirstVisibleLine(edit);
        CHECK(bottom>40 && GetCapture()!=w);
        SendMessageW(edit,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),0);
        CHECK(Edit_GetFirstVisibleLine(edit)==bottom-1);
        snap(w,"report-scroll");
        SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
    });
    CHECK(fileReport(nullptr,report));
    closeAfter("asset-review");
    CHECK(!fileReport(nullptr,L"角色/shape.json\n→ 新目录/shape.json",L"重定位"));
    closeAfter("missing-textures");
    textureReport(nullptr,L"Character_A.json   4.2.43\n62 根骨骼   14 个动画   3 个皮肤\n\nCharacter_A.atlas\nCharacter_A.png   2048 × 2048   预乘\n\n缺失 2 项\nCharacter_A_2.png\nweapon/sword");
    Binding b;
    b.durations={{"Run",1},{"Idle",1},{"Attack",.8}};
    b.links={{{"Weapon_R"},22},{{"Muzzle","gun_R"},23}};
    b.skins={"夏日_蓝"};b.parts={{{"front_fx"}}};
    Rig rig;
    rig.actions={{"Attack_01",.8},{"Idle",1},{"Run",1.5}};
    rig.bones={{"Weapon_Right",-1},{"hand_R",0},{"forearm_R",0},{"root",-1}};
    rig.slots={{"weapon_R",0,0},{"body",0,0}};
    rig.points={{"BarrelTip",0},{"tip",1}};
    rig.skins={"夏日_浅蓝","夏日_白","default"};
    Lanes lanes;
    lanes[0].clips={{0,"Attack"},{.8,"Run"}};
    AssetUpdate update(b,lanes,rig);
    schedule([](HWND w){
        snap(w,"update");
        for (auto [id,name]:{std::pair{100,"action-list"},{102,"bone-list"},{103,"point-list"},
                              {104,"skin-list"},{105,"split-list"},{22,"time-list"}}) {
            menuAfter(name,w);
            SendDlgItemMessageW(w,id,CB_SHOWDROPDOWN,TRUE,0);
            if (failure) std::rethrow_exception(failure);
        }
        closeAfter("split-warning");
        SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
        for (int id:{100,102,103,104,105,22}) {
            schedule([](HWND menu) {
                SendMessageW(menu,WM_KEYDOWN,VK_HOME,0);
                SendMessageW(menu,WM_KEYDOWN,VK_DOWN,0);
                SendMessageW(menu,WM_KEYDOWN,VK_RETURN,0);
            });
            SendDlgItemMessageW(w,id,CB_SHOWDROPDOWN,TRUE,0);
            CHECK(SendDlgItemMessageW(w,id,CB_GETCURSEL,0,0)==1);
        }
        SendDlgItemMessageW(w,23,BM_CLICK,0,0);
        snap(w,"resolved");
        SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
    });
    auto accepted=reviewUpdate(nullptr,update);
    if (failure) std::rethrow_exception(failure);
    CHECK(accepted);
    CHECK(update.cycles && update.refresh && update.rows.back().choice==0);
    {
        Binding controls;
        controls.ikDrivers={{"hand",12,0}};
        controls.sliderDrivers={{"face",1}};
        Rig target;
        target.ik={{"hand_v2"}};
        target.slider={{"face_v2"}};
        AssetUpdate conflicts(controls,{},target);
        schedule([](HWND w) {
            snap(w,"constraint-update");
            wchar_t text[32]{};
            GetDlgItemTextW(w,200,text,32);
            CHECK(std::wstring(text)==L"缺失 IK");
            GetDlgItemTextW(w,201,text,32);
            CHECK(std::wstring(text)==L"缺失滑块");
            SendDlgItemMessageW(w,100,CB_SETCURSEL,1,0);
            SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
        });
        CHECK(reviewUpdate(nullptr,conflicts));
        CHECK(conflicts.rows[0].choice==0 && conflicts.rows[1].choice==-1);
    }
    b.skins.push_back("长剑_银");
    b.skins.push_back("夏日_红");
    b.skins.push_back("春季");
    AssetUpdate scrolling(b,lanes,rig);
    schedule([](HWND w){
        CHECK(!GetDlgItem(w,20) && !GetDlgItem(w,21));
        SendDlgItemMessageW(w,100,CB_SETCURSEL,1,0);
        snap(w,"scroll-top");
        SendDlgItemMessageW(w,100,WM_MOUSEWHEEL,MAKEWPARAM(0,-WHEEL_DELTA),0);
        CHECK(!IsWindowVisible(GetDlgItem(w,100)));
        SendMessageW(w,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),0);
        CHECK(SendDlgItemMessageW(w,100,CB_GETCURSEL,0,0)==1);
        RECT area{};
        GetClientRect(w,&area);
        int x=area.right*590/600;
        SendMessageW(w,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(x,area.bottom/4));
        CHECK(GetCapture()==w);
        SendMessageW(w,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(x,area.bottom));
        SendMessageW(w,WM_LBUTTONUP,0,MAKELPARAM(x,area.bottom));
        CHECK(GetCapture()!=w);
        snap(w,"scroll-bottom");
        SendMessageW(w,WM_MOUSEWHEEL,MAKEWPARAM(0,10*WHEEL_DELTA),0);
        closeAfter("split-warning");
        SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
        SendDlgItemMessageW(w,105,CB_SETCURSEL,1,0);
        SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
    });
    CHECK(reviewUpdate(nullptr,scrolling));
    CHECK(scrolling.rows.front().choice==0 && scrolling.rows.back().choice==0);
}
void menus() {
    POINT p{120,120};
    menuAfter("actions");
    CHECK(Menu::choices({"Idle","Run","Attack_01","Skill_03","Skill_04"},1).show(nullptr,p)==0);
    menuAfter("skins");
    Menu::choices({"默认","夏日_浅蓝","夏日_白","冬季","武器 / 长剑"},0).show(nullptr,p);
    menuAfter("slots");
    Menu::choices({"完整角色","body","weapon_R","front_fx","hand_R"},2).show(nullptr,p);
    menuAfter("files");
    Menu::choices({"Character_A.json","Character_B.skel","Weapon.json"},-1).show(nullptr,p);
    const std::vector<std::string> skeletons={"Hero","武器／剑","Effects"};
    CHECK(chooseSkeletons(nullptr,{},true).empty());
    CHECK(chooseSkeletons(nullptr,{"Hero"},false)==std::vector<std::string>{"Hero"});
    menuAfter("skeletons");
    CHECK(chooseSkeletons(nullptr,skeletons,true).empty());
    schedule([](HWND w){
        SendMessageW(w,WM_CHAR,L'武',0);
        SendMessageW(w,WM_KEYDOWN,VK_RETURN,0);
    });
    CHECK(chooseSkeletons(nullptr,skeletons,true)==std::vector<std::string>{"武器／剑"});
    auto last=[](HWND w){
        SendMessageW(w,WM_KEYDOWN,VK_END,0);
        SendMessageW(w,WM_KEYDOWN,VK_RETURN,0);
    };
    schedule(last);
    CHECK(chooseSkeletons(nullptr,skeletons,true)==skeletons);
    schedule(last);
    CHECK(chooseSkeletons(nullptr,skeletons,false)==std::vector<std::string>{"Effects"});
    std::vector<std::string> names(160,"Action");
    names[142]="Target";
    schedule([](HWND w){
        SendMessageW(w,WM_CHAR,'T',0);
        SendMessageW(w,WM_KEYDOWN,VK_RETURN,0);
    });
    CHECK(Menu::choices(names,-1).show(nullptr,p)==143);
    schedule([](HWND w){
        auto pt=MAKELPARAM(5,GetDpiForWindow(w)*18/96);
        SendMessageW(w,WM_LBUTTONDOWN,MK_LBUTTON,pt);
        SendMessageW(w,WM_LBUTTONUP,0,pt);
    });
    CHECK(Menu::choices(names,-1).show(nullptr,p)==1);
    schedule([](HWND w){SendMessageW(w,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(-10,-10));});
    CHECK(Menu::choices(names,-1).show(nullptr,p)==0);
}
void context() {
    HWND host=CreateWindowW(L"STATIC",L"QA",WS_POPUP,0,0,900,620,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    {
        Request last{};
        View view(host,[&](Request r){last=std::move(r);},100);
        auto root=view.window();
        ConsoleState state;
        state.layer=1;state.binding.file="Character_A.json";
        auto rig=std::make_shared<Rig>();
        rig->actions={{"Idle",1},{"Attack",1},{"Run",1}};
        rig->physics={{"hair"}};
        rig->slots={{"hand"},{"head"},{"eyes"}};
        state.rig=rig;
        state.lanes[0]={{{0,"Idle",-1,{1}},{1,"Attack",-1,{1}},{2,"Run",-1,{1}}},0,3,0,0,1./30,"Idle"};
        view.update(state);
        auto search=GetDlgItem(root,Search);
        SetWindowTextW(search,L"Attack");
        SendMessageW(search,EM_SETSEL,0,6);
        menuAfter("edit-menu");
        SendMessageW(search,WM_CONTEXTMENU,WPARAM(search),MAKELPARAM(90,90));
        SetWindowTextW(search,L"");
        menuAfter("settings");
        SendDlgItemMessageW(root,Settings,BM_CLICK,0,0);
        auto warmup=[&](int key,int expected) {
            schedule([key](HWND w){
                SendMessageW(w,WM_CHAR,tr(L"物",L"P")[0],0);
                SendMessageW(w,WM_KEYDOWN,VK_RETURN,0);
                schedule([key](HWND modes){
                    SendMessageW(modes,WM_KEYDOWN,key,0);
                    SendMessageW(modes,WM_KEYDOWN,VK_RETURN,0);
                });
            });
            SendDlgItemMessageW(root,Settings,BM_CLICK,0,0);
            CHECK(last.command==Command::warmupCycles && last.passes==expected && last.layer==state.layer);
            state.binding.warmupCycles=expected;
            view.update(state);
        };
        warmup(VK_END,maxWarmupCycles);
        warmup(VK_HOME,0);
        SendDlgItemMessageW(root,Order,BM_CLICK,0,0);
        auto list=GetDlgItem(root,List);
        SendMessageW(list,LB_SETCURSEL,0,0);
        SendMessageW(list,WM_KEYDOWN,VK_SPACE,0);
        menuAfter("slot-menu");
        SendMessageW(list,WM_CONTEXTMENU,WPARAM(list),-1);
        state.binding.parts={{{"eyes"},false,42,"眼睛"}};
        view.update(state);
        SendMessageW(list,LB_SETCURSEL,0,0);
        SendMessageW(list,WM_KEYDOWN,VK_SPACE,0);
        schedule([](HWND w){
            CHECK(GetDlgItem(w,50));
            SetDlgItemTextW(w,50,L"眼部");
            SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
        });
        SendMessageW(list,WM_KEYDOWN,VK_RETURN,0);
        CHECK(!task && last.layers && last.layers->after.at(0).name=="眼部");
        SendDlgItemMessageW(root,Actions,BM_CLICK,0,0);
        RECT lane{},client{};
        GetClientRect(root,&client);
        GetWindowRect(GetDlgItem(root,MainLane),&lane);
        MapWindowPoints(nullptr,root,reinterpret_cast<POINT*>(&lane),2);
        auto pt=MAKELPARAM((client.right+lane.right)/2,(lane.top+lane.bottom)/2);
        if (!output.empty()) {
            HWND tips=nullptr;
            EnumThreadWindows(GetCurrentThreadId(),[](HWND w,LPARAM param)->BOOL {
                wchar_t cls[64]{};
                GetClassNameW(w,cls,64);
                if (wcscmp(cls,TOOLTIPS_CLASSW)) return TRUE;
                *reinterpret_cast<HWND*>(param)=w;
                return FALSE;
            },LPARAM(&tips));
            CHECK(tips);
            TOOLINFOW tool{TTTOOLINFOW_V2_SIZE};
            tool.hwnd=root;tool.uId=UINT_PTR(GetDlgItem(root,UndoAction));
            wchar_t title[512]{};
            tool.lpszText=title;
            CHECK(SendMessageW(tips,TTM_GETTOOLINFOW,0,LPARAM(&tool)));
            auto showTip=[&](const char* name) {
                tool.uFlags=TTF_TRACK|TTF_ABSOLUTE;tool.uId=909;
                CHECK(SendMessageW(tips,TTM_ADDTOOLW,0,LPARAM(&tool)));
                SendMessageW(tips,TTM_TRACKPOSITION,0,MAKELPARAM(180,180));
                SendMessageW(tips,TTM_TRACKACTIVATE,TRUE,LPARAM(&tool));
                snap(tips,name);
                SendMessageW(tips,TTM_TRACKACTIVATE,FALSE,LPARAM(&tool));
                SendMessageW(tips,TTM_DELTOOLW,0,LPARAM(&tool));
            };
            showTip("toolbar-tip");
            tool.lpszText=const_cast<wchar_t*>(L"Skill_03_Attack_Loop");
            showTip("clip-tip");
        }
        menuAfter("clip");
        SendMessageW(root,WM_RBUTTONUP,0,pt);
        // The first loop choices follow "Go to clip start" directly.
        schedule([](HWND w){
            for (int key:{VK_HOME,VK_DOWN,VK_DOWN,VK_RETURN}) SendMessageW(w,WM_KEYDOWN,key,0);
        });
        SendMessageW(root,WM_RBUTTONUP,0,pt);
        CHECK(last.command==Command::trim && last.names.at(0)=="Attack" && last.range.loop==0);
        auto& range=state.lanes[0].clips[1].range;
        range.in=.1;range.rate=.5;range.fadeOut=.2;
        view.update(state);
        last={};
        // Reset follows reverse even when all three editable values are customized.
        schedule([](HWND w){
            for (wchar_t c:std::wstring_view(L"倒放动画")) SendMessageW(w,WM_CHAR,c,0);
            SendMessageW(w,WM_KEYDOWN,VK_DOWN,0);
            SendMessageW(w,WM_KEYDOWN,VK_RETURN,0);
        });
        SendMessageW(root,WM_RBUTTONUP,0,pt);
        CHECK(last.command==Command::trim && last.range.in==0 && last.range.rate==1 && last.range.fadeOut==0);
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,pt);
        SendMessageW(root,WM_LBUTTONUP,0,pt);
        BYTE keys[256]{};keys[VK_CONTROL]=0x80;
        CHECK(SetKeyboardState(keys));
        SendDlgItemMessageW(root,List,WM_KEYDOWN,'A',0);
        keys[VK_CONTROL]=0;
        CHECK(SetKeyboardState(keys));
        menuAfter("multi");
        SendMessageW(root,WM_RBUTTONUP,0,pt);
    }
    {
        SlotTextureInfo info;
        info.slotName="eye_L"; info.origWidth=256; info.origHeight=128; info.regionName="eye_L";
        info.candidates={{10,2,L"logo.png",false,256,128,true},{11,12,L"logo.png",false,120,64,true},{12,15,L"eye_comp",true,64,64,true}};
        // New replacement: smart default matches candidate dimensions (same size -> inherit, different -> free).
        schedule([](HWND w){
            CHECK(!GetDlgItem(w,10));
            CHECK(GetDlgItem(w,70) && GetDlgItem(w,71) && GetDlgItem(w,60) && GetDlgItem(w,61) && GetDlgItem(w,62));
            CHECK(!GetDlgItem(w,66));
            CHECK(IsDlgButtonChecked(w,70)==BST_CHECKED && IsDlgButtonChecked(w,71)==BST_UNCHECKED);
            CHECK(SendDlgItemMessageW(w,61,CB_GETCURSEL,0,0)==0 && IsWindowVisible(GetDlgItem(w,67)));
            auto label=[&](int i){
                auto length=SendDlgItemMessageW(w,60,CB_GETLBTEXTLEN,i,0);
                CHECK(length>0);
                std::wstring name(size_t(length)+1,L'\0');
                SendDlgItemMessageW(w,60,CB_GETLBTEXT,i,LPARAM(name.data()));
                name.resize(size_t(length));
                return name;
            };
            CHECK(label(0)==L"2. logo.png" && label(1)==L"12. logo.png" && label(2)==L"15. eye_comp");
            SendDlgItemMessageW(w,60,CB_SETCURSEL,1,0);
            SendMessageW(w,WM_COMMAND,MAKEWPARAM(60,CBN_SELCHANGE),LPARAM(GetDlgItem(w,60)));
            CHECK(SendDlgItemMessageW(w,61,CB_GETCURSEL,0,0)==1 && !IsWindowVisible(GetDlgItem(w,67)));
            snap(w,"slot-texture-layer");
            CheckDlgButton(w,62,BST_UNCHECKED);
            SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
        });
        auto pick=editSlotTexture(host,info,[](HWND){return fs::path{};});
        CHECK(pick.action==SlotTextureAction::bindLayer && pick.layerId==11 && pick.textureMode==SA_FREE && !pick.hideLayer);

        // Editing existing replacement preserves mode, respects visible current layer, and can switch to new comp.
        info.hasReplacement=true; info.currentLayer=10; info.currentMode=SA_TRIMMED;
        schedule([](HWND w){
            CHECK(GetDlgItem(w,66) && IsWindowVisible(GetDlgItem(w,66)));
            CHECK(IsDlgButtonChecked(w,62)==BST_UNCHECKED);
            CHECK(SendDlgItemMessageW(w,61,CB_GETCURSEL,0,0)==0 && IsDlgButtonChecked(w,67)==BST_CHECKED);
            SendDlgItemMessageW(w,71,BM_CLICK,0,0);
            CHECK(IsWindowVisible(GetDlgItem(w,50)) && IsWindowVisible(GetDlgItem(w,51)) && !IsWindowVisible(GetDlgItem(w,60)));
            CHECK(IsWindowEnabled(GetDlgItem(w,63)));
            SetDlgItemTextW(w,50,L"320");
            SetDlgItemTextW(w,51,L"160");
            SendDlgItemMessageW(w,61,CB_SETCURSEL,2,0);
            SendMessageW(w,WM_COMMAND,MAKEWPARAM(61,CBN_SELCHANGE),LPARAM(GetDlgItem(w,61)));
            CHECK(!IsWindowVisible(GetDlgItem(w,67)));
            snap(w,"slot-texture-comp");
            CheckDlgButton(w,64,BST_UNCHECKED);
            SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
        });
        auto compChoice=editSlotTexture(host,info,[](HWND){return fs::path{};});
        CHECK(compChoice.action==SlotTextureAction::createComp && compChoice.width==320 && compChoice.height==160 &&
              compChoice.textureMode==SA_ADAPTIVE && compChoice.includeReference && !compChoice.openComp);

        // Restore directly from unified dialog.
        schedule([](HWND w){
            SendDlgItemMessageW(w,66,BM_CLICK,0,0);
        });
        auto restored=editSlotTexture(host,info,[](HWND){return fs::path{};});
        CHECK(restored.action==SlotTextureAction::restore);

        // Empty comp auto-selects New comp, and switching to Comp layer allows one-click file import.
        info.hasReplacement=false; info.regionName.clear(); info.candidates.clear(); info.currentLayer=0; info.currentMode=SA_INHERIT;
        schedule([](HWND w){
            CHECK(IsDlgButtonChecked(w,71)==BST_CHECKED && !IsWindowEnabled(GetDlgItem(w,63)) && IsWindowEnabled(GetDlgItem(w,IDOK)));
            SendDlgItemMessageW(w,70,BM_CLICK,0,0);
            CHECK(!IsWindowEnabled(GetDlgItem(w,IDOK)));
            wchar_t caption[32]{};
            GetDlgItemTextW(w,65,caption,32);
            CHECK(std::wstring(caption)==tr(L"导入图片",L"Import"));
            SendDlgItemMessageW(w,65,BM_CLICK,0,0);
            CHECK(IsWindowEnabled(GetDlgItem(w,IDOK)) && IsWindowEnabled(GetDlgItem(w,60)));
            CHECK(SendDlgItemMessageW(w,61,CB_GETCURSEL,0,0)==1);
            SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
        });
        auto imported=editSlotTexture(host,info,[](HWND){return fs::path(L"C:/art/arrow.png");});
        CHECK(imported.action==SlotTextureAction::importFile && imported.importPath==fs::path(L"C:/art/arrow.png") &&
              imported.textureMode==SA_FREE && imported.hideLayer);

        // New comp without original region keeps reference unchecked and disabled.
        schedule([](HWND w){
            CHECK(IsDlgButtonChecked(w,71)==BST_CHECKED && !IsWindowEnabled(GetDlgItem(w,63)));
            SendDlgItemMessageW(w,IDOK,BM_CLICK,0,0);
        });
        auto noRef=editSlotTexture(host,info);
        CHECK(noRef.action==SlotTextureAction::createComp && !noRef.includeReference && noRef.textureMode==SA_INHERIT);
    }
    DestroyWindow(host);
}
}
int wmain(int argc,wchar_t** argv) {
    return runTest([&]{
        auto desktop=CreateDesktopW((L"SpineAE-Popups-"+std::to_wstring(GetCurrentProcessId())).c_str(),
                                    nullptr,nullptr,0,GENERIC_ALL,nullptr);
        if (desktop) SetThreadDesktop(desktop);
        SetProcessDPIAware();
        if (argc>1) {
            output=argv[1];fs::create_directories(output);
        }
        InitCommonControls();
        windows();menus();context();
        if (failure) std::rethrow_exception(failure);
        CHECK(!task);
    });
}
