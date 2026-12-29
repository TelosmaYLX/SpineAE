#include "panel/update.h"
#include "panel/dialog.h"
#include "shared/text.h"
#include <algorithm>
#include <windowsx.h>
#include <stdexcept>

namespace sae::ae::panel {
namespace {
constexpr int visible=6,policyId=22,refreshId=23,choiceId=100;
std::wstring display(const Target& t) {
    return wide(t.slot.empty()?t.name:t.slot+" / "+t.name);
}
std::wstring duration(double value) {
    wchar_t text[48]{};
    swprintf_s(text,tr(L"%.4g 秒",L"%.4g s"),value);
    return text;
}
constexpr int restartId=30;
struct ReplaceDialog final : Dialog {
    const std::wstring& current;
    const std::wstring& incoming;
    ReplaceDialog(const std::wstring& from,const std::wstring& to):current(from),incoming(to) {}
    void init(HWND w) override {
        setup(w,tr(L"替换素材",L"Replace asset"),460,170);
        auto file=[&](int id,const wchar_t* caption,const std::wstring& name,int y) {
            label(id,caption,20,y,74);
            add(L"STATIC",id+2,name,SS_NOPREFIX|SS_CENTERIMAGE|SS_PATHELLIPSIS,105,y,335,25);
        };
        file(10,tr(L"当前文件",L"Current"),current,14);
        file(11,tr(L"新文件",L"New file"),incoming,44);
        label(14,tr(L"重新开始会清除原编排和烘焙绑定，保留空对象。",L"Restart clears clips and bake links. Nulls will stay."),20,81,420);
        button(IDCANCEL,tr(L"取消",L"Cancel"),20,124,76);
        button(restartId,tr(L"重新开始",L"Restart"),192,124,112);
        button(IDOK,tr(L"保留现有编排",L"Keep clips"),314,124,126);
    }
    void command(int id,int event) override {
        if (event==BN_CLICKED && (id==IDCANCEL || id==restartId || id==IDOK)) EndDialog(window,id);
    }
};

struct UpdateDialog final : Dialog {
    AssetUpdate& update;
    void saveRows() {
        for (int i=0;i<visible && first+i<int(update.rows.size());++i) {
            auto& row=update.rows[first+i];
            if (row.kind!=Change::duration)
                row.choice=int(SendDlgItemMessageW(window,choiceId+i,CB_GETCURSEL,0,0))-1;
        }
    }
    void scroll(int offset) override {
        offset=std::clamp(offset,0,limit);
        if (first==offset) return;
        saveRows();
        int focus=GetDlgCtrlID(GetFocus());
        if (focus>=choiceId && focus<choiceId+visible) SetFocus(window);
        first=offset;
        showRows();
        InvalidateRect(window,&rail,FALSE);
    }
    explicit UpdateDialog(AssetUpdate& u):update(u) {}
    void showRows() {
        const wchar_t* types[]={tr(L"缺失动画",L"Animation"),tr(L"时长变化",L"Duration"),tr(L"缺失骨骼",L"Bone"),tr(L"缺失点附件",L"Point"),tr(L"缺失皮肤",L"Skin"),tr(L"分层插槽",L"Split slot"),tr(L"固定插槽",L"Fixed slot"),tr(L"缺失 IK",L"IK"),tr(L"缺失滑块",L"Slider"),tr(L"缺失路径约束",L"Path"),tr(L"缺失变换约束",L"Transform"),tr(L"贴图替换",L"Texture slot")};
        for (int i=0;i<visible && first+i<int(update.rows.size());++i) {
            auto& row=update.rows[first+i];
            int y=52+35*i;
            auto box=GetDlgItem(window,choiceId+i);
            if (!box) {
                label(200+i,L"",20,y,86);
                label(300+i,L"",111,y,210);
                label(400+i,L"",335,y,245);
                box=combo(choiceId+i,335,y,245);
            }
            SetDlgItemTextW(window,200+i,types[int(row.kind)]);
            SetDlgItemTextW(window,300+i,display(row.old).c_str());
            bool timing=row.kind==Change::duration;
            ShowWindow(box,timing?SW_HIDE:SW_SHOWNA);
            ShowWindow(GetDlgItem(window,400+i),timing?SW_SHOWNA:SW_HIDE);
            if (timing) {
                auto text=duration(row.before)+L"   →   "+duration(row.after);
                SetDlgItemTextW(window,400+i,text.c_str());
                continue;
            }
            SendMessageW(box,CB_RESETCONTENT,0,0);
            auto addOption=[&](const std::wstring& name){
                if (SendMessageW(box,CB_ADDSTRING,0,LPARAM(name.c_str()))<0)
                    throw std::runtime_error(tr("无法加载更新选项","Cannot load update options"));
            };
            addOption(row.kind==Change::fixed?tr(L"请选择固定插槽",L"Select a fixed slot"):row.kind==Change::split?tr(L"请选择分层插槽",L"Select a split slot"):row.kind==Change::action?tr(L"保留占位",L"Keep placeholder"):
                      row.kind==Change::texture?labels::restoreTexture():
                      row.kind==Change::ik || row.kind==Change::slider || row.kind==Change::path || row.kind==Change::transform?labels::unbindConstraint():
                      row.kind==Change::skin?tr(L"保留名称，暂不使用",L"Keep name and skip"):tr(L"保留原空对象和关键帧",L"Keep null and keyframes"));
            for (auto& t:update.options.at(row.kind)) addOption(display(t));
            SendMessageW(box,CB_SETCURSEL,row.choice+1,0);
        }
    }
    void init(HWND w) override {
        auto& rows=update.rows;
        bool timing=std::any_of(rows.begin(),rows.end(),[](auto& row){
            return row.kind==Change::action || row.kind==Change::duration;
        });
        int y=60+std::min(visible,int(rows.size()))*35;
        int height=y+65+(timing?38:0)+(update.pins?34:0);
        setup(w,tr(L"更新素材",L"Update asset"),600,height);
        pageLines=visible;
        limit=std::max(0,int(rows.size())-visible);
        rail={px(582),px(header+52),px(598),px(header+52+35*visible-10)};
        std::wstring title=tr(L"待处理  ",L"Review  ")+std::to_wstring(rows.size());
        if (update.added) title+=tr(L"       新增动画  ",L"       New animations  ")+std::to_wstring(update.added);
        label(10,title,20,12,400);
        showRows();
        if (timing) {
            label(11,tr(L"时间轴",L"Timeline"),20,y,85);
            auto box=combo(policyId,111,y,305);
            for (auto option:{tr(L"保持时间位置",L"Keep timing"),tr(L"保持循环次数，顺延同轨后续动画",L"Keep loop counts and shift later clips on this track")})
                SendMessageW(box,CB_ADDSTRING,0,LPARAM(option));
            SendMessageW(box,CB_SETCURSEL,update.cycles,0);
            y+=38;
        }
        if (update.pins) {
            auto check=add(L"BUTTON",refreshId,tr(L"更新后重新烘焙，重写已匹配空对象的轨迹",L"Rebake and overwrite matching null keyframes"),
                WS_TABSTOP|BS_AUTOCHECKBOX,20,y,535,25);
            style(check,Field::check);
            CheckDlgButton(w,refreshId,update.refresh?BST_CHECKED:BST_UNCHECKED);
            y+=34;
        }
        button(IDCANCEL,tr(L"取消",L"Cancel"),377,y+13,90);
        button(IDOK,tr(L"确认更新",L"Update"),477,y+13,103);
    }
    void command(int id,int event) override {
        if (event==CBN_SELCHANGE || event==CBN_CLOSEUP) InvalidateRect(GetDlgItem(window,id),nullptr,FALSE);
        if (id==IDCANCEL) EndDialog(window,IDCANCEL);
        if (id!=IDOK) return;
        saveRows();
        for (size_t i=0;i<update.rows.size();++i) {
            auto& row=update.rows[i];
            if ((row.kind!=Change::split && row.kind!=Change::fixed) || row.choice>=0) continue;
            if (int(i)<first || int(i)>=first+visible) scroll(int(i));
            SetFocus(GetDlgItem(window,choiceId+int(i)-first));
            missingSplit(window);
            return;
        }
        update.cycles=SendDlgItemMessageW(window,policyId,CB_GETCURSEL,0,0)==1;
        update.refresh=IsDlgButtonChecked(window,refreshId)==BST_CHECKED;
        EndDialog(window,IDOK);
    }
};
}

ReplaceMode chooseReplacement(HWND owner,const fs::path& current,const fs::path& incoming,
                              const std::string& currentRig,const std::string& incomingRig) {
    const bool fullPath=current!=incoming && current.filename()==incoming.filename();
    auto title=[&](const fs::path& path,const std::string& rig) {
        auto name=fullPath?path.wstring():path.filename().wstring();
        if (!rig.empty()) name+=L" ["+wide(rig)+L"]";
        return name;
    };
    auto result=ReplaceDialog(title(current,currentRig),title(incoming,incomingRig)).show(owner);
    if (result==restartId) return ReplaceMode::restart;
    if (result==IDOK) return ReplaceMode::keep;
    return ReplaceMode::cancel;
}

bool reviewUpdate(HWND owner,AssetUpdate& update) {
    return UpdateDialog(update).show(owner)==IDOK;
}
}
