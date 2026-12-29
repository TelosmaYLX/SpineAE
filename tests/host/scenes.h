#pragma once
// Test-only interaction with the panel owned by this instance of AE.
#include "project/actions.h"
#include "panel/view.h"
#include "../fixture.h"
#include "../drop.h"
#include <fstream>

namespace sae::ae::qa {
using Control=panel::Id;
class NativePanel {
    HWND root=nullptr;
    HWND control(int id) const { return GetDlgItem(root,id); }
    static BOOL CALLBACK search(HWND child,LPARAM context) {
        if (GetDlgCtrlID(child)!=Control::Import) return TRUE;
        wchar_t title[64]{};
        GetWindowTextW(child,title,64);
        if ((wcscmp(title,L"导入") && wcscmp(title,L"Import")) || !GetDlgItem(GetParent(child),Control::List)) return TRUE;
        reinterpret_cast<NativePanel*>(context)->root=GetParent(child);
        return FALSE;
    }
    static BOOL CALLBACK find(HWND window,LPARAM context) {
        EnumChildWindows(window,search,context);
        return reinterpret_cast<NativePanel*>(context)->root==nullptr;
    }
public:
    NativePanel() {
        EnumThreadWindows(GetCurrentThreadId(),find,LPARAM(this));
        if (!root) throw std::runtime_error("Missing native panel");
    }
    void drop(const fs::path& path) const { dropFiles(root,{path.wstring()}); }
    int rows() const { return int(SendMessageW(control(Control::List),LB_GETCOUNT,0,0)); }
    bool visible(Control id) const { return IsWindowVisible(control(id)); }
    void click(Control id) const {
        if (!IsWindowEnabled(control(id)) || !visible(id)) throw std::runtime_error("Button unavailable "+std::to_string(id));
        HWND parent=GetParent(root);
        SendMessageW(control(id),BM_CLICK,0,0);
        if (id==Control::WideTimeline && (GetParent(root)==parent || !IsWindowVisible(root)))
            throw std::runtime_error("Timeline window did not switch");
    }
    void historyKey(bool redo) const { shortcut('Z',true,redo); }
    void shortcut(WPARAM key,bool ctrl,bool shift=false,bool alt=false) const {
        BYTE saved[256]{},keys[256]{};
        if (!GetKeyboardState(saved)) throw std::runtime_error("Read keyboard state");
        if (ctrl) keys[VK_CONTROL]=0x80;
        if (shift) keys[VK_SHIFT]=0x80;
        if (alt) keys[VK_MENU]=0x80;
        if (!SetKeyboardState(keys)) throw std::runtime_error("Set history shortcut");
        SendMessageW(control(Control::List),alt?WM_SYSKEYDOWN:WM_KEYDOWN,key,alt?1L<<29:0);
        if (!SetKeyboardState(saved)) throw std::runtime_error("Restore keyboard state");
    }
    std::wstring cycles() const {
        wchar_t value[32]{};
        GetWindowTextW(control(Control::Cycles),value,32);
        return value;
    }
    bool animationVisible() const {
        return IsWindowVisible(control(Control::List)) && IsWindowVisible(control(Control::Cycles));
    }
    std::pair<int,int> resizeTimeline() const {
        auto box=[&](Control id) {
            RECT r{};GetWindowRect(control(id),&r);
            MapWindowPoints(nullptr,root,reinterpret_cast<POINT*>(&r),2);
            return r;
        };
        auto list=box(Control::List),lane=box(Control::MainLane);
        int row=int(SendMessageW(control(Control::List),LB_GETITEMHEIGHT,0,0));
        auto point=[&](int dy) {return MAKELPARAM(list.right/2,list.bottom+2-dy);};
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,point(0));
        if (GetCapture()!=root) throw std::runtime_error("Timeline splitter missed");
        // Four input samples per display update, including the cost of repainting in AE.
        for (int i=0;i<240;++i) {
            SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,point(10-std::abs(i%20-10)));
            if (i%4==3) {
                SendMessageW(root,WM_TIMER,panel::trackResizeTimer,0);
                RedrawWindow(root,nullptr,nullptr,RDW_UPDATENOW|RDW_ALLCHILDREN);
            }
        }
        int lift=std::min<int>(3*row,list.bottom-list.top-2*row);
        SendMessageW(root,WM_LBUTTONUP,0,point(lift));
        auto tall=box(Control::MainLane);
        int actual=lane.top-tall.top;
        if (GetCapture() || lift<=0 || lane.bottom!=tall.bottom) throw std::runtime_error("Timeline splitter bounds");
        if (actual!=lift) return {lift,actual};
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,point(actual));
        SendMessageW(root,WM_LBUTTONUP,0,point(0));
        if (box(Control::MainLane).top!=lane.top || box(Control::List).bottom!=list.bottom)
            throw std::runtime_error("Timeline splitter did not return to its initial position");
        return {lift,actual};
    }
    void scrubRuler(bool release) const {
        RECT row{},area{};
        GetWindowRect(control(Control::MainLane),&row);
        GetClientRect(root,&area);
        POINT p{row.right,row.top};
        ScreenToClient(root,&p);
        int unit=MulDiv(3,GetDpiForWindow(root),96);
        auto point=[&](int part) {
            return MAKELPARAM(p.x+unit+(area.right-p.x-3*unit)*part/8,p.y-unit);
        };
        if (release) SendMessageW(root,WM_LBUTTONUP,0,point(5));
        else {
            SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,point(1));
            UpdateWindow(root);
            int paints=0;
            SUBCLASSPROC count=[](HWND wnd,UINT msg,WPARAM w,LPARAM l,UINT_PTR,DWORD_PTR data)->LRESULT {
                if (msg==WM_PAINT) ++*reinterpret_cast<int*>(data);
                return DefSubclassProc(wnd,msg,w,l);
            };
            if (!SetWindowSubclass(root,count,1,DWORD_PTR(&paints))) throw std::runtime_error("Ruler paint counter");
            for (int i=0;i<64;++i)
                SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,point(i%2?3:2));
            UpdateWindow(root);
            RemoveWindowSubclass(root,count,1);
            if (paints!=1) throw std::runtime_error("Ruler burst paints: "+std::to_string(paints));
            if (GetCapture()!=root) throw std::runtime_error("Ruler did not capture the pointer");
        }
    }
    void dragMain(double start,int grab,double end,WPARAM mods) const {
        // The arrangement fixture is a two-second composition at full zoom.
        RECT label{},area{};
        GetWindowRect(control(Control::MainLane),&label);
        GetClientRect(root,&area);
        POINT p{label.right,(label.top+label.bottom)/2};
        ScreenToClient(root,&p);
        auto px=[&](int v){return MulDiv(v,GetDpiForWindow(root),96);};
        auto point=[&](double t,int offset) {
            int left=p.x+px(3);
            return MAKELPARAM(left+int(std::round((area.right-px(6)-left)*t/2))+px(offset),p.y);
        };
        SendMessageW(root,WM_LBUTTONDOWN,mods|MK_LBUTTON,point(start,grab));
        if (start==end) {
            SendMessageW(root,WM_LBUTTONUP,mods,point(start,grab));return;
        }
        SendMessageW(root,WM_MOUSEMOVE,mods|MK_LBUTTON,point(end,4));
        SendMessageW(root,WM_LBUTTONUP,mods,point(end,-10));
    }
    void boxFirstClips() const {
        RECT top{},bottom{},area{};
        GetWindowRect(control(Control::MainLane),&top);
        GetWindowRect(control(Control::Overlay2),&bottom);
        GetClientRect(root,&area);
        POINT start{bottom.right,(bottom.top+bottom.bottom)/2},end{top.right,(top.top+top.bottom)/2};
        ScreenToClient(root,&start);ScreenToClient(root,&end);
        auto from=MAKELPARAM(start.x+(area.right-start.x)/4,start.y);
        auto to=MAKELPARAM(end.x+(area.right-end.x)/6,end.y);
        SendMessageW(root,WM_LBUTTONDOWN,MK_LBUTTON,from);
        SendMessageW(root,WM_MOUSEMOVE,MK_LBUTTON,to);
        SendMessageW(root,WM_LBUTTONUP,0,to);
    }
    void actionKey(WPARAM key) const { SendMessageW(control(Control::List),WM_KEYDOWN,key,0); }
    void replaceMain(const wchar_t* name) const {
        select(name);
        auto list=control(Control::List);
        RECT row{};
        GetWindowRect(control(Control::MainLane),&row);
        POINT dest{row.right+25,(row.top+row.bottom)/2};
        ScreenToClient(list,&dest);
        auto target=MAKELPARAM(dest.x,dest.y);
        SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(45,5));
        SendMessageW(list,WM_SYSKEYDOWN,VK_MENU,0);
        SendMessageW(list,WM_MOUSEMOVE,MK_LBUTTON,target);
        SendMessageW(list,WM_LBUTTONUP,0,target);
    }
    void doubleClickAction(const wchar_t* name) const {
        select(name);
        auto list=control(Control::List);
        for (auto msg:{WM_LBUTTONDOWN,WM_LBUTTONUP,WM_LBUTTONDBLCLK,WM_LBUTTONUP})
            SendMessageW(list,msg,msg==WM_LBUTTONUP?0:MK_LBUTTON,MAKELPARAM(75,5));
    }
    void clickControlBadge(const wchar_t* name) const {
        auto list=control(Control::List);
        SetWindowTextW(control(Control::Search),name);
        // Skip the file row, whose stem can be the name of a bone.
        auto row=SendMessageW(list,LB_FINDSTRINGEXACT,0,LPARAM(name));
        if (row==LB_ERR) throw std::runtime_error("Missing control row "+utf8(name));
        SendMessageW(list,LB_SETTOPINDEX,row,0);
        RECT r{};
        SendMessageW(list,LB_GETITEMRECT,row,LPARAM(&r));
        auto point=MAKELPARAM(r.right-MulDiv(16,GetDpiForWindow(list),96),(r.top+r.bottom)/2);
        for (int i=0;i<5;++i) {
            SendMessageW(list,WM_MOUSEMOVE,0,point);
            for (auto msg:{WM_LBUTTONDOWN,WM_LBUTTONUP,WM_LBUTTONDBLCLK,WM_LBUTTONUP})
                SendMessageW(list,msg,msg==WM_LBUTTONUP?0:MK_LBUTTON,point);
        }
        SetWindowTextW(control(Control::Search),L"");
    }
    void hoverRow(int index,bool doubleClick=false) const {
        auto list=control(Control::List);
        SendMessageW(list,LB_SETTOPINDEX,index,0);
        RECT rect{};
        if (SendMessageW(list,LB_GETITEMRECT,index,LPARAM(&rect))==LB_ERR) throw std::runtime_error("Missing row");
        auto point=MAKELPARAM(75,(rect.top+rect.bottom)/2);
        SendMessageW(list,WM_MOUSEMOVE,0,point);
        if (doubleClick) SendMessageW(list,WM_LBUTTONDBLCLK,MK_LBUTTON,point);
    }
    void select(const wchar_t* name,bool add=false) const {
        SetWindowTextW(control(Control::Search),name);
        if (rows()!=1) throw std::runtime_error("Search mismatch "+utf8(name)+" count "+std::to_string(rows()));
        SendMessageW(control(Control::List),LB_SETCURSEL,0,0);
        auto list=control(Control::List);
        if (add) {
            SendMessageW(list,WM_LBUTTONDOWN,MK_LBUTTON|MK_CONTROL,MAKELPARAM(8,5));
            SendMessageW(list,WM_LBUTTONUP,0,MAKELPARAM(8,5));
        } else SendMessageW(list,WM_KEYDOWN,VK_SPACE,0);
    }
};

// Make a real external edit on the QA copy, inserting a name before existing actions.
inline void extend(const fs::path& path) {
    std::ifstream in(path,std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)),{});
    in.close();
    auto start=bytes.find("\"animations\"");
    auto brace=bytes.find('{',start);
    if (brace==std::string::npos) throw std::runtime_error("Missing actions");
    bytes.insert(brace+1,"\"qa_new\":{},");
    if (!(std::ofstream(path,std::ios::binary)<<bytes)) throw std::runtime_error("Write QA asset");
}

inline void preparePoints(const fs::path& dir) {
    auto a=fixture();
    // Exercise direct panel splitting with a non-normal blend on the non-rendering point slot.
    std::string json(a.bytes.begin(),a.bytes.end()-1);
    json.insert(json.find(R"("name":"pin")"),R"("blend":"additive",)");
    std::ofstream(dir/"shape.json",std::ios::binary)<<json;
    std::ofstream(dir/"shape.atlas")<<"shape.png\nsize: 2,1\nfilter: Nearest,Nearest\npma: false\n"
        "tile01\n  bounds: 0,0,1,1\ntile02\n  bounds: 1,0,1,1\n";
}

inline void preparePhysics(const fs::path& dir) {
    std::string bones=R"({"name":"root"},{"name":"spring","parent":"root","length":30})";
    for (int i=0;i<22;++i)
        bones+=R"(,{"name":"b)"+std::to_string(i)+R"(","parent":")"+(i?("b"+std::to_string(i-1)):"spring")+R"(","x":8})";
    std::string json=R"({"skeleton":{"spine":"4.2.43","width":120,"height":80},"bones":[)"+bones+R"(],
        "physics":[{"name":"follow","order":0,"bone":"spring","x":1,"y":1,"rotate":1,"inertia":0.8,"fps":120,"damping":0.95}],
        "slots":[{"name":"tile","bone":"spring","attachment":"tile01"}],
        "skins":[{"name":"default","attachments":{"tile":{"tile01":{"width":40,"height":24}}}}],
        "animations":{
            "Idle":{"bones":{"root":{"translate":[{},{"time":1,"x":40},{"time":2}]}}},
            "Attack":{"bones":{"spring":{"rotate":[{},{"time":0.6,"value":45},{"time":1.2}]}}},
            "Skill_1_Idle":{"bones":{"root":{"translate":[{},{"time":0.8,"y":20},{"time":1.6}]}}}
        }})";
    std::ofstream(dir/"physics.json",std::ios::binary)<<json;
    std::ofstream(dir/"physics.atlas")<<"shape.png\nsize: 2,1\nfilter: Nearest,Nearest\npma: false\n"
        "tile01\n  bounds: 0,0,1,1\n";
}

inline void initialAction(project::Instance& fx,const std::string& name) {
    project::Undo undo(fx.host,"QA initial action");
    fx.number(ActionId,fx.read().id(name));
}

inline void physics(project::Instance& fx) {
    auto b=fx.read();
    initialAction(fx,"Idle");
    project::Undo edits(fx.host,"QA 4.2");
    fx.number(Scale,38);
    fx.number(Physics,1);
    fx.number(Warmup,.35);
    fx.number(T1Id,b.id("Attack"));
    fx.number(T1Enabled,1);
    fx.number(T1Weight,30);
    fx.number(T2Id,b.id("Skill_1_Idle"));
    fx.number(T2Enabled,1);
    fx.number(T2Weight,15);
    fx.number(T2Blend,2);
    auto& s=fx.stream(Rate);
    s.setKey(project::ticks(0),project::scalar(80));
    s.setKey(project::ticks(1),project::scalar(165));
    s.setKey(project::ticks(2.5),project::scalar(-35));
}

inline int largeBake(project::Instance& fx) {
    auto source=project::sourceFor(fx.host,fx.read());
    auto& rig=source->rig();
    if (rig.bones.size()<20 || rig.physics.empty()) throw std::runtime_error("Wrong physics fixture");
    std::vector<Target> targets;
    for (size_t i=0;i<20;++i) targets.push_back({rig.bones[i].name,""});
    return project::bake(fx,targets,{true,true,false},false,{false,false});
}
}
