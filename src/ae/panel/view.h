#pragma once
// AE owns the tab and menu. The two toolbars and context strip stay fixed,
// leaving the remaining space to a 22 DIP tree. Blue marks selection, green a live link.
#include "panel/viewport.h"
#include "model/labels.h"
#include "panel/gesture.h"
#include "shared/window.h"
#ifdef _WIN32
#include <commctrl.h>
#endif
#include <functional>
#include <optional>
#include <set>
#include <map>
#include <string_view>

namespace sae::ae::panel {
#ifdef _WIN32
inline constexpr UINT previewButton=WM_APP+12;
inline constexpr UINT_PTR trackResizeTimer=3;
#endif
enum Id {
    Import=100,Reload,Expand,Collapse,Replace,Bones,Points,Skins,Actions,Linked,Search,List,
    Rotate,ScaleInherit,ThreeD,Create,Refresh,Apply,ResetSkins,KeySkin,Constraints,Order,Events,Settings,WriteMarkers,
    MainLane,Overlay1,Overlay2,Overlay3,Overlay4,Overlay5,Enable1,Enable2,Enable3,Enable4,Enable5,MixEdit,InEdit,RateEdit,FadeEdit,ClearSearch,Cycles,MainSnap,AutoSnap,AddLane,Close1,Close2,Close3,Close4,Close5,
    UndoAction,RedoAction,MergeViews,AddCut,LockTarget,BindControl,ControlBone,Controlled,ClearMarkers,UnbindBone,UnbindControl,ArrangeAudio,BoneAxes,BoundConstraints,Relink,
    LayeredSlots,ReplacedSlots,ReplaceTexture,ClearTexture,TimelineRange,WideTimeline,End
};
enum class Icon { tree, search, clearSearch, bone, zeroBone, point, skins, skin, constraints, animation, action, events, link, expand, collapse, reload, folder, directory,
                  root, right, down, ik, path, clipping, pathAttachment, physics, slider, transform, order, slot, event, check, gear, control, baked, join, magnet, plus, close, undo, redo,
                  eye, solo, dot, activeDot, lock, unlock, axes, missingImage, missingFile, layerStack, swapImage, fitTime, wide };
using Submit=std::function<void(Request)>;
struct AppKitPanel;
class View : public PickPanel {
public:
    static int preferredZoom();
    static bool preferredFrames();
    View(NativeWindow container,Submit submit,int zoom=preferredZoom());
    void setZoom(int percent);
    void setShowFrames(bool frames);
    View(const View&)=delete;
    ~View();
    void update(ConsoleState state);
    void syncTime(double time);
    NativeWindow window() const;
    const ConsoleState& current() const { return state; }
    bool locked() const { return pinned; }
    bool animating() const { return scope==Scope::actions; }
    bool scrubbing() const { return dragState.kind==Gesture::scrub; }
    bool resizingTracks() const { return dragState.kind==Gesture::resizeTracks; }
    void message(std::string text);
    const std::vector<Target>& pickedTargets() const override {
        static const std::vector<Target> none;
        return bonePage()?selected:constraintPage()?constraintBones:none;
    }
    const std::vector<std::string>& pickedSlots() const override {
        static const std::vector<std::string> none;
        return tab()==Order?slots:none;
    }
    GuideHover hoveredGuide() const override;
    bool slotPage() const override { return tab()==Order; }
    void pickSlot(const std::string& name,bool toggle) override;
    bool constraintPage() const override { return tab()==Constraints; }
    bool guidePage() const { return bonePage() || slotPage() || constraintPage(); }
    void picked(std::vector<Target>,bool toggle) override;
    int selectedControl() const override;
    std::shared_ptr<const BonePreview> previewBone(const BoneEdit& change) override;
    void editBone(const BoneEdit& change) override;
    bool bonePage() const { return tab()==Bones; }
    bool takeFocusRequest() { bool request=focusRequested;focusRequested=false;return request; }
private:
    static constexpr int levels[]={80,90,100,110,125,150};
    bool pinned=false,focusRequested=false;
    Submit submit;
    ConsoleState state;
    std::string status;
    std::vector<std::string> actions,selectedEvents;
    void deselect();
    Scope scope=Scope::bones;
    struct Tab { Id id; Scope scope; const wchar_t* label; Icon icon; };
    const Tab tabs[6]={
        {Bones,Scope::bones,tr(L"骨骼",L"Bones"),Icon::bone},{Actions,Scope::actions,tr(L"动画",L"Clips"),Icon::animation},
        {Constraints,Scope::constraints,tr(L"约束",L"Rig"),Icon::constraints},{Order,Scope::order,tr(L"绘制顺序",L"Order"),Icon::order},
        {Skins,Scope::skins,tr(L"皮肤",L"Skins"),Icon::skins},{Events,Scope::events,tr(L"事件",L"Events"),Icon::events}
    };
    using Key=std::pair<Node,std::string>;
    struct PageState {
        std::optional<Scope> filter;
        std::wstring query;
        int resultTop=0;
        std::set<Key> folded;
    };
    struct TreeState {
        std::map<Scope,PageState> pages;
        std::map<Scope,int> positions;
        std::set<Key> folded;
        std::set<Node> groups;
    };
    std::map<std::pair<int,int>,TreeState> trees;
    TreeState& tree() { return trees[{state.compId,state.layer}]; }
    PageState& pageState() { return tree().pages[pageScope(scope)]; }
    int& scrollPosition() { return pageState().query.empty()?tree().positions[scope]:pageState().resultTop; }
    void rememberPage();
    void restorePage(Scope page);
    static Scope pageScope(Scope s) {
        switch (s) {
        case Scope::points:case Scope::controlled:case Scope::linked: return Scope::bones;
        case Scope::boundConstraints: return Scope::constraints;
        case Scope::layeredSlots:case Scope::replacedSlots: return Scope::order;
        default: return s;
        }
    }
    Id tab() const {
        auto current=pageScope(scope);
        for (auto& page:tabs) if (current==page.scope) return page.id;
        return Bones;
    }
    struct Tool { Id id; Icon icon; const wchar_t* tip; const wchar_t* label=nullptr; Scope filter=Scope::bones; };
    const Tool pointsFilter{Points,Icon::point,tr(L"仅点附件",L"Points only"),tr(L"点附件",L"Points"),Scope::points};
    const Tool controlFilter{Controlled,Icon::control,tr(L"仅已绑定控制层的骨骼",L"Bones with control layers"),tr(L"已控制",L"Driven"),Scope::controlled};
    const Tool bakedFilter{Linked,Icon::baked,tr(L"仅已烘焙的骨骼和点附件",L"Baked bones and points only"),tr(L"已烘焙",L"Baked"),Scope::linked};
    const Tool layeredFilter{LayeredSlots,Icon::layerStack,tr(L"仅显示分层和固定提取的插槽",L"Split boundaries and extracted slots only"),tr(L"已分层",L"Split"),Scope::layeredSlots};
    const Tool replacedFilter{ReplacedSlots,Icon::swapImage,tr(L"仅显示已设置贴图替换的插槽",L"Slots with texture replacements only"),tr(L"已替换",L"Replaced"),Scope::replacedSlots};
    const Tool tools[13]={
        {Settings,Icon::gear,tr(L"工程素材与界面设置",L"Project assets and settings")},{Reload,Icon::reload,tr(L"重新加载磁盘上的骨架与贴图",L"Reload skeleton and textures from disk")},{Replace,Icon::folder,tr(L"替换当前图层的 Spine 骨架文件",L"Replace Spine skeleton file")},
        {UndoAction,Icon::undo,tr(L"撤销 AE 上一步操作 (Ctrl+Z)",L"Undo in AE (Ctrl+Z)")},{RedoAction,Icon::redo,tr(L"重做 AE 操作 (Ctrl+Shift+Z)",L"Redo in AE (Ctrl+Shift+Z)")},
        {Expand,Icon::expand,tr(L"全部展开",L"Expand all"),tr(L"展开",L"Open")},{Collapse,Icon::collapse,tr(L"全部折叠",L"Collapse all"),tr(L"收起",L"Fold")},
        pointsFilter,controlFilter,bakedFilter,
        {BoundConstraints,Icon::link,tr(L"仅已绑定的约束",L"Bound constraints only"),tr(L"已绑定",L"Bound"),Scope::boundConstraints},
        layeredFilter,replacedFilter
    };
    struct FieldTip { Id id; const wchar_t* tip; };
    const FieldTip fieldTips[5]={
        {Cycles,tr(L"输入正整数，按总轮次调整动画长度",L"Enter a whole number of cycles to set clip length")},
        {MixEdit,tr(L"切入过渡时长；0 为硬切，叠加轨空白后为淡入",L"Mix duration. Zero cuts. After a gap on an overlay, fades in.")},
        {InEdit,tr(L"跳过动画开头的时长；Alt+拖左边界可直接裁入",L"Skip the start of the clip. Alt+drag the left edge to trim.")},
        {RateEdit,tr(L"动画速度只影响轨道上选中的这一次播放，0% 冻结，负值倒放",L"Clip speed affects the selected clip. Zero freezes and negative values reverse playback.")},
        {FadeEdit,tr(L"动画末尾姿态权重渐隐时长；叠加轨退回主轨，主轨退回初始姿态",L"Fade out to the main track or setup pose.")}
    };
    const wchar_t* axesLabel() const { return localAxes?tr(L"本地",L"Local"):tr(L"世界",L"World"); }
    struct Visible { int index,depth,children; };
    Inherit inherit;
    std::vector<Row> data;
    std::vector<Visible> visible;
    bool searching=false;
    auto& folds() { return searching?pageState().folded:tree().folded; }
    std::vector<std::string> slots;
    void editParts(Parts);
    void addParts(bool fixed);
    void renamePart(int);
    void removeParts(const std::vector<std::string>& names);
    void toggleSlots(const std::vector<std::string>& names);
    std::vector<ConstraintKey> constraints,toBind,toUnbind;
    std::vector<std::string> ikControls;
    std::vector<Target> constraintBones;
    bool constraintPicked(const Row&) const;
    void constraintButtons();
    void selectIKControls();
    void revealDriver(const Row&);
    void requestConstraints(bool bind,SaBoneMode mode=SA_BONE_ADDITIVE);
    std::vector<Target> selected;
    std::vector<std::string> uncontrolledBones,controlledBones;
    void requestBoneControls(SaBoneMode mode=SA_BONE_ADDITIVE);
    std::vector<std::string> skins;
    bool folderRow(int row) const {
        if (row<0 || row>=int(visible.size())) return false;
        auto& item=data[visible[row].index];
        return item.folder() || (constraintPage() && item.parent<0);
    }
    void fold(int row);
    bool listsTarget(const Target& target) const;
    void rebuild(bool preserve=false);
    void flatten(bool preserve);
    void send(Command cmd,std::vector<std::string> names={});
    void buttons(bool selection=false);
    static bool available(const Parts&,const std::vector<std::string>&,bool fixed=false);
    bool flattenRows();
    void bindingChoices();
    void driverChoices();

    static constexpr Id laneIds[]={MainLane,Overlay1,Overlay2,Overlay3,Overlay4,Overlay5};
    static_assert(std::size(laneIds)==Binding::trackCount);
    std::array<bool,Binding::trackCount> openTracks{true};
    int rowCount(size_t before=Binding::trackCount) const;
    size_t activeTrack=0,dropTrack=0;
    const Arrangement& currentLane() const { return state.lanes[activeTrack]; }
    void chooseTrack(size_t track);
    Viewport viewport,initialView,lastDetail;
    double visibleStart() const;
    double visibleEnd() const;
    bool inView(double t) const { return t>=visibleStart()-1e-8 && t<=visibleEnd()+1e-8; }
    int timeX(double at) const;
    double timeAt(int x) const;
    double shownEnd(size_t track,int index) const;
    int endX(size_t track,int index) const;
    int tail(int x,size_t track) const;
    int head(int x,size_t track) const;
    int clipAt(int x,size_t track,int tolerance=1) const;
    bool showFrames=false;
    std::wstring formatTime(double seconds,bool unit=true) const;
    double parseTime(const wchar_t* text,bool& ok) const;
    Request moveOp{Command::moveSwitch};
    bool clipFocus=false,timelineKeys=false;
    ClipSet group,priorSelection,boxSelection;
    std::optional<ClipSet::value_type> clipAnchor;
    std::shared_ptr<const ClipEdit> pendingGroup;
    ClipSet selection() const;
    void selectClips(ClipSet clips,bool refresh=true);
    void deleteGroup();
    void shiftClips(int frames);
    double scrubTime(int x,bool snap) const;
    void previewMove(int target,int reorder);
    void editClip(Command command,int to=-1);
    void commitEdit(Request op);
    const std::vector<Switch>& shownClips(size_t track) const;
    bool canMix(size_t track,int index) const;
    double shownMix(size_t track,int index) const;
    TimelineGesture dragState;
    double dropLength() const;
    void appendActions();
    bool canReplace(size_t track,int index) const;
    int moving=-1;
    double preview=0;
    bool mainSnap=true,autoSnap=true;
    void snapEdges(int x,bool force,int reorder);
    double cycle(size_t track,int index) const;
    void snapCycle(int x,size_t track);
    int selectedClip=-2; // Follow AE until a clip is selected, -1 clears selection.
    int clipIndex() const;
    int zoom=100;
#ifdef __APPLE__
    friend struct AppKitPanel;
    std::unique_ptr<AppKitPanel> native;
    int px(int n) const { return n; } // NSView bounds are in points.
#else
    bool editingMenu=false;
    static constexpr COLORREF background=RGB(43,43,43),field=RGB(32,32,32),ink=RGB(219,219,219),
                              muted=RGB(158,158,158),accent=RGB(50,126,194);
    struct Scroll { int maxTop=0,travel=0; RECT thumb{}; };
    HWND container,root=nullptr,tips=nullptr;
    HWND editor=nullptr,dockHint=nullptr;
    void openEditor();
    void dockEditor();
    LRESULT editorInput(HWND,UINT,WPARAM,LPARAM);
    // The v2 size works with both legacy and themed Windows common controls.
    TOOLINFOW clipTip{TTTOOLINFOW_V2_SIZE};
    int tipTrack=-1;
    std::optional<LPARAM> listMouse;
    HWND hoveredButton=nullptr;
    int rowAt(POINT client,RECT* bounds=nullptr) const;
    int contextRow(POINT& screen) const;
    int hoveredRow() const;
    void invalidateRow(int index) const;
    std::vector<int> clipEndRows;
    void hideClipTip();
    void hoverClip(WPARAM,LPARAM);
    void showTip(HWND,RECT,std::wstring&,int);
    void relayTip(WPARAM,LPARAM);
    HWND controls[End-Import]{};
    HWND get(Id id) const { return controls[id-Import]; }
    ULONG_PTR graphics=0;
    HFONT font=nullptr,strong=nullptr,detailFont=nullptr,numberFont=nullptr;
    int numberHeight=0;
    HBRUSH editBrush=nullptr,listBrush=nullptr;
    int dpi=0;
    int drag=0,wheel=0;
    int px(int value) const { return MulDiv(value,dpi,96); }
    int railWidth() const { return tab()==Order?2*px(19):px(19); }
    int arrow(int depth) const;
    Scroll scroll() const;
    void scrollTo(int top);
    int anchor=-1;
    int rowHeight() const { return px(22); }
    bool narrow=false,wrapFooterButtons=false,hasAudio=false,wrapEvents=false;
    static constexpr int searchHeight=50,tabHeight=25;
    int searchRight(int width) const { return width-px(127); }
    int axesLeft(int width) const { return width-px(language==Language::english?64:56); }
    int toolsRight=0;
    int toolbar() const { return px(searchHeight+tabHeight*(narrow?2:1)); }
    int listTop() const { return toolbar()+px(guidePage()?23:1); }
    bool compactFields=false,inlineFields=false;
    int cycleLeft() const { return px(narrow?34:compactFields?40:62); }
    int cycleWidth() const { return px(narrow?22:compactFields?26:32); }
    int mixLabel() const { return cycleLeft()+cycleWidth()+px(narrow?5:compactFields?8:14); }
    int mixLeft() const { return mixLabel()+px(narrow?24:28); }
    int mixWidth() const { return px(narrow?28:compactFields?31:36); }
    int inLabelX() const { return inlineFields?mixLeft()+mixWidth()+px(30):px(narrow?5:8); }
    int inEditX() const { return inlineFields?inLabelX()+px(28):px(narrow?27:34); }
    int inEditW() const { return px(narrow?26:compactFields?30:36); }
    int rateLabelX() const { return inEditX()+inEditW()+px(narrow?5:compactFields?11:16); }
    int rateEditX() const { return rateLabelX()+px(narrow?23:compactFields?26:54); }
    int rateEditW() const { return px(narrow?32:compactFields?34:40); }
    int fadeLabelX() const { return rateEditX()+rateEditW()+px(narrow?15:compactFields?15:18); }
    int fadeEditX() const { return fadeLabelX()+px(narrow?23:compactFields?26:28); }
    int fadeEditW() const { return px(narrow?28:compactFields?28:36); }
    int trackRateX() const { return inlineFields?fadeEditX()+fadeEditW()+px(14):mixLeft()+mixWidth()+px(12); }
    int bakeOptionsLeft(int width) const { return width<px(180)?px(5):px(58); }
    int propertyTop() const { return animating()?1:23; }
    bool buttonFooter() const { return tab()!=Bones && tab()!=Actions; }
    int footerHeight() const {
        if (buttonFooter()) {
            bool wrap=(tab()==Events && wrapEvents) || ((tab()==Skins || tab()==Order) && wrapFooterButtons);
            return px(wrap?59:31);
        }
        if (animating()) return px(propertyTop()+(inlineFields?25:49));
        return px(propertyTop()+(wrapFooterButtons?82:54));
    }
    int timelineBottom() const { return timelineTop+px(23)+ruler+rowCount()*laneHeight-px(2); }
    int timelineTop=0,laneHeight=0,ruler=0,toolLeft=0;
    int splitterHeight() const { return px(8); }
    int laneSize=0,editorLaneSize=0,initialLaneHeight=0;
    UINT_PTR resizeTimer=0;
    struct Positions;
    int fitLaneHeight(int available,int desired) const;
    void placeTracks(Positions&,int width,int bottom,bool show);
    void resizeTracks(int height);
    void finishNavigation(Viewport previous);
    void toggleRange();
    struct RangeBar { RECT track,thumb; int travel; };
    RangeBar rangeBar() const;
    enum class Pan { bar, left, right, hand };
    Pan pan=Pan::bar;
    bool panned=false;
    void panTo(int x);
    void revealClip(int index);
    void drawRuler(HDC dc);
    RECT playhead(double at) const;
    void invalidateTimeline() const;
    RECT strip(size_t track=0) const;
    int trackAt(POINT p) const;
    int dragTrack(POINT p) const;
    RECT unitRect() const;
    RECT marquee{};
    WPARAM pressMods=0;
    void updateBox(POINT p);
    void moveGroup(POINT p,WPARAM mods);
    bool shortcut(WPARAM key,WPARAM mods,bool alt,bool repeat);
    void scrubTo(int x,bool snap,bool force);
    void clickClip(size_t track,int index);
    int reorderTarget() const;
    void drawSequence(HDC dc);
    void drawLane(HDC,size_t track,bool selected);
    void showMix();
    void showClipProps();
    Request editMix{Command::transition};
    Request editSpan{Command::trim};
    POINT press{},pointer{};
    bool body=false;
    void showCycles();
    Request editCycles{Command::trim};
    void finishGesture();
    void settings();
    enum class Sweep { visibility,solo,remove };
    Sweep sweep=Sweep::visibility;
    int sweepFirst=-1,sweepLast=-1;
    bool sweepSelection=false,sweepOn=false,sweepFixed=false;
    bool removesPart(int i) const {
        return i>=0 && sweep==Sweep::remove && (sweepFirst==sweepLast || state.binding.parts[i].fixed==sweepFixed);
    }
    int draggingPart=-1,partDrop=-1,partPressY=0;
    void layerButtons();
    int partLabelWidth(int width) const;
    enum class BadgeKind {
        none, boneControl, boneBaked, constraintControl, constraintParam,
        slotTexture, slotLayer, slotRemove, slotClip, slotPath, slotMissing,
        skinDot, foldArrow
    };
    struct RowBadge {
        BadgeKind kind=BadgeKind::none;
        RECT rect{};
        bool interactive=true;
    };
    struct RowBadges {
        std::vector<RowBadge> items;
        int textRight=0;
        std::wstring partLabel;
        RECT partLabelRect{};
    };
    RowBadges rowBadges(int visibleRow,RECT,HDC dc=nullptr) const;
    BadgeKind hoveredBadge() const;
    bool rowBadgeInput(UINT,WPARAM,LPARAM);
    bool orderInput(UINT,WPARAM,LPARAM);
    bool skinsInput(UINT,WPARAM,LPARAM);
    bool constraintsInput(UINT,WPARAM,LPARAM);
    bool bonesInput(UINT,WPARAM,LPARAM);
    bool changing=false,searchPending=false;
    HBITMAP buffers[2]{};
    mutable HDC symbolDC=nullptr;
    mutable std::map<std::pair<Icon,COLORREF>,HBITMAP> symbols;
    void clearSymbols() const;
    HWND editing=nullptr,numberDrag=nullptr;
    std::wstring original;
    bool commitNumber(HWND);
    bool numberInput(HWND,UINT,WPARAM,LPARAM);
    int numberStart=0,wheelDelta=0;
    double numberBase=0;
    bool sliding=false;
    static LRESULT CALLBACK relay(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
    static LRESULT CALLBACK buttonProc(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
    static std::wstring windowText(HWND);
    std::optional<LRESULT> capturedInput(HWND,UINT,WPARAM,LPARAM);
    std::optional<LRESULT> timelineInput(HWND,UINT,WPARAM,LPARAM,bool track);
    LRESULT handle(HWND,UINT,WPARAM,LPARAM);
    void click(Id);
    void select(int row,int x,bool keyboard=false,WPARAM modifiers=0,bool all=false);
    void resize();
    void layout();
    void syncSearch();
    void typography(int width,int height);
    void paint(HDC);
    void footer(HDC,int width,int top);
    void drawControl(const DRAWITEMSTRUCT&);
    void drawRow(const DRAWITEMSTRUCT&);
    void drawTrack(HDC);
    void checkbox(HDC,int x,int cy,bool on,bool over=false) const;
    void icon(HDC,Icon,int x,int y,COLORREF) const;
    int fittedText(HDC,std::wstring_view,RECT,COLORREF,UINT align=DT_LEFT) const;
    void text(HDC,std::wstring_view,RECT,COLORREF,UINT align=DT_LEFT,HFONT face=nullptr) const;
#endif
};
}
