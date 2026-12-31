#include "panel/mac/native.h"
#include "model/params.h"
#include <algorithm>

using namespace sae::ae::panel;

@implementation SAEConsolePanel
- (BOOL)isFlipped {return YES;}
- (void)layout {
    [super layout];
    if (_panel) _panel->layout();
}
- (void)activate:(NSControl*)sender {
    if (_panel) _panel->activate(int(sender.tag));
}
- (void)doubleClick:(NSTableView*)sender {
    if (_panel) _panel->doubleClick();
}
- (void)controlTextDidChange:(NSNotification*)note {
    if (_panel && note.object==_panel->search) _panel->activate(Search);
}
- (NSInteger)numberOfRowsInTableView:(NSTableView*)table {
    return _panel?_panel->count():0;
}
- (NSView*)tableView:(NSTableView*)table viewForTableColumn:(NSTableColumn*)column row:(NSInteger)i {
    if (!_panel || i<0 || i>=_panel->count()) return nil;
    NSTextField* cell=[table makeViewWithIdentifier:@"SpineAERow" owner:nil];
    if (!cell) {
        cell=[NSTextField labelWithString:@""];
        cell.identifier=@"SpineAERow";
        cell.font=[NSFont systemFontOfSize:12];
        cell.lineBreakMode=NSLineBreakByTruncatingMiddle;
    }
    cell.stringValue=_panel->rowTitle(int(i));
    cell.toolTip=sae::ae::nsText(_panel->row(int(i)).target.name);
    return cell;
}
- (id<NSPasteboardWriting>)tableView:(NSTableView*)table pasteboardWriterForRow:(NSInteger)i {
    if (!_panel || i<0 || i>=_panel->count() || _panel->row(int(i)).kind!=sae::ae::Node::action) return nil;
    return sae::ae::nsText(_panel->row(int(i)).target.name);
}
- (void)tableViewSelectionDidChange:(NSNotification*)note {
    if (_panel && !_panel->syncing) _panel->selectionChanged();
}
- (void)windowWillClose:(NSNotification*)note {
    if (_panel && note.object==_panel->floating) _panel->floatTimeline(false);
}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    return [sender.draggingPasteboard availableTypeFromArray:@[NSPasteboardTypeFileURL]]?NSDragOperationCopy:NSDragOperationNone;
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    if (!_panel) return NO;
    bool accepted=false;
    for (NSURL* url in [sender.draggingPasteboard readObjectsForClasses:@[NSURL.class]
        options:@{NSPasteboardURLReadingFileURLsOnlyKey:@YES}]) {
        if (!url.fileURL || !url.fileSystemRepresentation) continue;
        accepted|=_panel->importFile(url.fileSystemRepresentation);
    }
    return accepted;
}
@end

@implementation SAEConsoleList
- (void)mouseDown:(NSEvent*)event {
    if (!_panel || !_panel->pressRow(event)) [super mouseDown:event];
}
- (NSMenu*)menuForEvent:(NSEvent*)event {
    NSInteger i=[self rowAtPoint:[self convertPoint:event.locationInWindow fromView:nil]];
    if (i>=0 && ![self isRowSelected:i]) [self selectRowIndexes:[NSIndexSet indexSetWithIndex:i] byExtendingSelection:NO];
    return _panel?_panel->menu(List):nil;
}
- (void)keyDown:(NSEvent*)event {
    if (!_panel || !_panel->key(event,false)) [super keyDown:event];
}
@end

namespace sae::ae::panel {
namespace {
enum Extra {
    Tabs=End,NarrowTabs,Options,More,Append,InsertClip,BindAbsolute,SelectBone,SelectBaked,BindAbsoluteIK,
    SelectIK,Reveal,ToggleSlot,SoloSlot,VisKey,ClearVis,ClearVisKeys,Extract,Remove,Rename,SelectSplit,Shape,Mask,
    OpenTexture,SelectTexture,ResetTexture,ClearSkins,CheckFiles,RelinkFiles,Collect,AutoImport,WorkArea,Simplify,
    Physics,Chinese,English,Guides,Report,Clear,Scale=1000
};
template<class T> bool contains(const std::vector<T>& list,const T& item) {
    return std::find(list.begin(),list.end(),item)!=list.end();
}
template<class T> void toggle(std::vector<T>& list,const T& item) {
    auto it=std::find(list.begin(),list.end(),item);
    if (it==list.end()) list.push_back(item); else list.erase(it);
}
}

int View::preferredZoom() {
    int value=int([NSUserDefaults.standardUserDefaults integerForKey:@"SpineAE.Zoom"]);
    return std::find(std::begin(levels),std::end(levels),value)==std::end(levels)?100:value;
}
bool View::preferredFrames() {return [NSUserDefaults.standardUserDefaults boolForKey:@"SpineAE.TimeUnit"];}
void View::setZoom(int percent) {
    zoom=std::clamp(percent,levels[0],levels[std::size(levels)-1]);
    native->root.needsLayout=YES;
}
void View::setShowFrames(bool frames) {
    showFrames=frames;
    native->timeline.needsDisplay=YES;
    flatten(true);
}
View::View(NativeWindow parent,Submit callback,int percent)
    : submit([this,send=std::move(callback)](Request r) {r.compId=state.compId;send(std::move(r));}),
      showFrames(preferredFrames()),zoom(percent),native(std::make_unique<AppKitPanel>(*this)) {
    if (!parent) throw std::invalid_argument("SpineAE requires an NSView");
    native->mount((__bridge NSView*)parent);
    rebuild();
}
View::~View()=default;
NativeWindow View::window() const {
    return native->root.superview?(__bridge void*)native->root:nullptr;
}
void AppKitPanel::mount(NSView* parent) {
    root=[[SAEConsolePanel alloc] initWithFrame:parent.bounds];
    root.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
    root.appearance=[NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    [root registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    auto button=[&](int tag,NSString* title) {
        auto control=[NSButton buttonWithTitle:title target:root action:@selector(activate:)];
        control.tag=tag;
        control.controlSize=NSControlSizeSmall;
        control.font=[NSFont systemFontOfSize:12];
        for (auto& tool:v.tools) if (tool.id==tag) control.toolTip=nsText(tool.tip);
        [root addSubview:control];
        return control;
    };
    settings=button(Settings,@"⚙");
    file=button(Import,nsText(tr("导入","Import")));
    reload=button(Reload,@"↻");
    undo=button(UndoAction,@"↶");
    redo=button(RedoAction,@"↷");
    undo.toolTip=nsText(tr("撤销 (⌘Z)","Undo (⌘Z)"));
    redo.toolTip=nsText(tr("重做 (⇧⌘Z)","Redo (⇧⌘Z)"));
    lock=button(LockTarget,@"");
    lock.toolTip=nsText(tr("锁定或解锁当前图层","Lock or unlock current layer"));
    ((NSCell*)lock.cell).lineBreakMode=NSLineBreakByTruncatingMiddle;
    options=button(Options,nsText(tr("筛选","Filter")));
    primary=button(0,@"");
    secondary=button(0,@"");
    more=button(More,@"•••");
    more.toolTip=nsText(tr("更多操作","More actions"));
    search=[NSSearchField new];
    search.tag=Search;
    search.delegate=root;
    search.placeholderString=nsText(tr("搜索","Search"));
    [root addSubview:search];
    tabs=[NSSegmentedControl new];
    tabs.segmentCount=std::size(v.tabs);
    tabs.tag=Tabs;
    tabs.target=root;
    tabs.action=@selector(activate:);
    tabs.controlSize=NSControlSizeSmall;
    [root addSubview:tabs];
    narrowTabs=[[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    narrowTabs.target=root;
    narrowTabs.tag=NarrowTabs;
    narrowTabs.action=@selector(activate:);
    [root addSubview:narrowTabs];
    for (size_t i=0;i<std::size(v.tabs);++i) {
        auto title=nsText(v.tabs[i].label);
        [tabs setLabel:title forSegment:i];
        [narrowTabs addItemWithTitle:title];
    }
    status=[NSTextField labelWithString:@""];
    status.font=[NSFont systemFontOfSize:11];
    status.lineBreakMode=NSLineBreakByTruncatingTail;
    [root addSubview:status];
    scroll=[NSScrollView new];
    scroll.hasVerticalScroller=YES;
    list=[[SAEConsoleList alloc] initWithFrame:scroll.bounds];
    list.panel=this;
    list.tag=List;
    list.headerView=nil;
    list.allowsMultipleSelection=YES;
    list.allowsEmptySelection=YES;
    list.rowHeight=21;
    list.intercellSpacing=NSMakeSize(2,1);
    list.columnAutoresizingStyle=NSTableViewUniformColumnAutoresizingStyle;
    auto column=[[NSTableColumn alloc] initWithIdentifier:@"SpineAETree"];
    column.minWidth=1;
    column.resizingMask=NSTableColumnAutoresizingMask;
    [list addTableColumn:column];
    list.target=root;
    list.doubleAction=@selector(doubleClick:);
    list.dataSource=root;
    list.delegate=root;
    scroll.documentView=list;
    [root addSubview:scroll];
    timeline=[SAEClipTimeline new];
    timeline.panel=this;
    [timeline registerForDraggedTypes:@[NSPasteboardTypeString]];
    [list setDraggingSourceOperationMask:NSDragOperationCopy forLocal:YES];
    [root addSubview:timeline];
    root.panel=this;
    [parent addSubview:root];
}
AppKitPanel::~AppKitPanel() {
    root.panel=nullptr;
    timeline.panel=nullptr;
    list.panel=nullptr;
    list.delegate=nil;
    list.dataSource=nil;
    search.delegate=nil;
    floating.delegate=nil;
    [floating close];
    [root removeFromSuperview];
}
void AppKitPanel::layout() {
    auto size=root.frame.size;
    CGFloat scale=v.zoom*.01;
    if (root.bounds.size.width!=size.width/scale || root.bounds.size.height!=size.height/scale)
        [root setBoundsSize:NSMakeSize(size.width/scale,size.height/scale)];
    auto w=root.bounds.size.width,h=root.bounds.size.height;
    bool narrow=w<340;
    auto place=[](NSView* item,CGFloat x,CGFloat y,CGFloat width,CGFloat height=24) {
        item.frame=NSMakeRect(x,y,std::max(0.,width),std::max(0.,height));
    };
    place(settings,4,4,32);
    place(file,36,4,60);
    place(reload,96,4,32);
    undo.hidden=redo.hidden=w<285;
    place(undo,128,4,32);
    place(redo,160,4,32);
    auto start=undo.hidden?128:192;
    place(lock,start,4,w-start-5);
    tabs.hidden=narrow;
    narrowTabs.hidden=!narrow;
    if (narrow) place(narrowTabs,5,31,w-10);
    else {
        place(tabs,5,31,w-10);
        for (NSInteger i=0;i<tabs.segmentCount;++i) [tabs setWidth:(w-24)/tabs.segmentCount forSegment:i];
    }
    place(search,6,59,w-79,22);
    place(options,w-71,58,66);
    CGFloat bottom=h-49;
    place(status,8,h-21,w-16,17);
    CGFloat half=(w-52)*.5;
    place(primary,5,bottom,half);
    place(secondary,6+half,bottom,half);
    place(more,w-44,bottom,39);
    if (!timeline.hidden && !floating) {
        CGFloat height=std::min(std::max(0.,bottom-112),ruler+v.rowCount()*32.);
        bottom-=height+5;
        place(timeline,4,bottom,w-8,height);
    }
    place(scroll,5,85,w-10,bottom-89);
    [list sizeLastColumnToFit];
}
bool AppKitPanel::importFile(const char* filePath) {
    Request request{Command::importFile};
    request.importPath=fs::path(filePath);
    auto ext=extension(request.importPath);
    if (ext!=".json" && ext!=".skel" && ext!=".bytes" && ext!=".spine") return false;
    v.submit(std::move(request));
    return true;
}

void View::rememberPage() {
    pageState().filter=scope;
    scrollPosition()=int(native->scroll.contentView.bounds.origin.y);
}
void View::restorePage(Scope page) {
    scope=tree().pages[page].filter.value_or(page);
    native->search.stringValue=nsText(pageState().query);
}
void AppKitPanel::showPage(Scope page) {
    if (page==View::pageScope(v.scope)) return;
    if (floating) floatTimeline(false);
    v.rememberPage();
    v.restorePage(page);
    v.status.clear();
    v.focusRequested=v.guidePage();
    v.rebuild();
}
void View::rebuild(bool preserve) {
    auto& page=pageState();
    auto query=wideText(native->search.stringValue);
    if (page.query!=query) {
        rememberPage();
        page.query=std::move(query);
        page.folded.clear();
        page.resultTop=0;
        preserve=false;
    }
    data=rows(state,scope,utf8(page.query));
    searching=!page.query.empty() || scope==Scope::boundConstraints;
    if (bonePage()) selected.erase(std::remove_if(selected.begin(),selected.end(),[&](const auto& t){return !listsTarget(t);}),selected.end());
    auto prune=[&](auto& names) {
        names.erase(std::remove_if(names.begin(),names.end(),[&](const auto& name){
            return std::none_of(data.begin(),data.end(),[&](auto& item){return item.target.name==name;});
        }),names.end());
    };
    if (animating()) prune(actions);
    if (slotPage()) prune(slots);
    if (tab()==Events) prune(selectedEvents);
    if (constraintPage()) {
        constraints.erase(std::remove_if(constraints.begin(),constraints.end(),[&](auto& key){
            return std::none_of(data.begin(),data.end(),[&](auto& item){return item.parent>=0 && item.kind==key.first && item.target.name==key.second;});
        }),constraints.end());
        constraintBones=state.drivenBones(constraints);
    }
    flatten(preserve);
}
void View::flatten(bool preserve) {
    auto list=native->list;
    auto top=preserve?native->scroll.contentView.bounds.origin.y:scrollPosition();
    native->syncing=true;
    flattenRows();
    [list reloadData];
    native->selectRows();
    [list scrollPoint:NSMakePoint(0,top)];
    native->syncing=false;
    buttons();
}
void AppKitPanel::selectRows(bool reveal) {
    auto selected=[NSMutableIndexSet indexSet];
    for (int i=0;i<count();++i) {
        auto& r=row(i);
        auto& name=r.target.name;
        bool chosen=r.pin()?contains(v.selected,r.target):r.kind==Node::action?contains(v.actions,name):
            r.kind==Node::skin?contains(v.skins,name):r.kind==Node::slot?contains(v.slots,name):
            r.kind==Node::event?contains(v.selectedEvents,name):v.constraintPicked(r);
        if (chosen) [selected addIndex:i];
    }
    bool wasSyncing=syncing;
    syncing=true;
    [list selectRowIndexes:selected byExtendingSelection:NO];
    if (reveal && selected.count) [list scrollRowToVisible:selected.lastIndex];
    syncing=wasSyncing;
}
void AppKitPanel::selectionChanged() {
    if (v.bonePage()) v.selected.clear();
    if (v.slotPage()) v.slots.clear();
    if (v.constraintPage()) v.constraints.clear();
    if (v.animating()) v.actions.clear();
    if (v.tab()==Events) v.selectedEvents.clear();
    if (v.tab()==Skins) v.skins.clear();
    auto indices=list.selectedRowIndexes;
    for (auto i=indices.firstIndex;i!=NSNotFound && i<NSUInteger(count());i=[indices indexGreaterThanIndex:i]) {
        auto& item=row(int(i));
        auto& name=item.target.name;
        if (item.pin()) v.selected.push_back(item.target);
        else if (item.kind==Node::action) v.actions.push_back(name);
        else if (item.kind==Node::slot) v.slots.push_back(name);
        else if (item.kind==Node::skin) v.skins.push_back(name);
        else if (item.kind==Node::event) v.selectedEvents.push_back(name);
        else if (v.constraintPage() && item.parent>=0) v.constraints.emplace_back(item.kind,name);
    }
    if (v.constraintPage()) v.constraintBones=v.state.drivenBones(v.constraints);
    if (v.guidePage()) v.focusRequested=true;
    v.status.clear();
    refresh();
}
bool AppKitPanel::pressRow(NSEvent* event) {
    NSPoint p=[list convertPoint:event.locationInWindow fromView:nil];
    int i=int([list rowAtPoint:p]);
    if (i<0 || i>=count()) return false;
    auto& item=row(i);
    auto& line=v.visible[i];
    if (line.children && (!item.pin() || p.x<20+line.depth*10)) {
        if (event.clickCount==1) {
            View::Key k{item.kind,item.target.name};
            if (!v.folds().erase(k)) v.folds().insert(k);
            v.flatten(true);
        }
        return true;
    }
    if (item.kind==Node::slot && p.x<22) {
        if (event.clickCount==1) v.toggleSlots({item.target.name});
        return true;
    }
    return false;
}
void AppKitPanel::doubleClick() {
    int i=int(list.clickedRow);
    if (i<0 || i>=count()) return;
    auto& item=row(i);
    if (item.kind==Node::action) v.appendActions();
    else if (item.kind==Node::skin) activate(Apply);
    else if (item.kind==Node::slot) activate(ReplaceTexture);
    else if (item.kind==Node::bone && !v.controlledBones.empty()) activate(SelectBone);
    else if (item.pin() && v.state.bound(item.target)) activate(SelectBaked);
    else if (v.constraintPage() && item.parent>=0 && v.state.constraintSlot(item.kind,item.target.name)>=0) {
        if (item.kind==Node::ik) v.selectIKControls();else v.revealDriver(item);
    }
}
NSString* AppKitPanel::rowTitle(int i) {
    auto& line=v.visible[i];
    auto& item=row(i);
    auto& name=item.target.name;
    auto& s=v.state;
    std::string label(std::min(line.depth,12)*3,' ');
    if (line.children) label+=v.folds().count({item.kind,name})?"▸  ":"▾  ";
    if (item.kind==Node::slot) {
        label+=s.slotHidden(name)?"○  ":"●  ";
        if (s.slotSolo(name)) label+="S  ";
        if (s.rig->slots[item.rigIndex].missingImage) label+="⚠  ";
    }
    if (item.kind==Node::point) label+="◆  ";
    if (item.kind==Node::skin && contains(s.currentSkins(),name)) label+="✓  ";
    label+=item.label();
    if (item.kind==Node::point) label+="   · "+item.target.slot;
    if (item.kind==Node::action) label+="    "+utf8(v.formatTime(item.duration));
    if (item.pin() && s.bound(item.target)) label+=tr("    已烘焙","    Baked");
    if (item.kind==Node::bone && s.boneDriverSlot(name)>=0) label+=tr("    已控制","    Driven");
    if (v.constraintPage() && item.parent>=0 && s.constraintSlot(item.kind,name)>=0) label+=tr("    已绑定","    Bound");
    if (item.kind==Node::slot) {
        int part=partIndex(s.binding.parts,name);
        if (part>=0) label+="    ↳ "+s.binding.parts[part].layerName(s.binding.file);
        if (auto texture=s.slotTexture(name)) label+="    ⇄ "+utf8(texture->layerName);
    }
    return nsText(label);
}

void View::update(ConsoleState next) {
    bool changed=state.layer!=next.layer || state.compId!=next.compId || state.binding.file.empty()!=next.binding.file.empty();
    bool source=changed || state.binding.file!=next.binding.file || state.binding.skeleton!=next.binding.skeleton ||
        state.revision!=next.revision || state.binding.generation!=next.binding.generation || bool(state.rig)!=bool(next.rig);
    bool skinsChanged=state.currentSkins()!=next.currentSkins();
    bool refresh=source || skinsChanged || state.binding.parts!=next.binding.parts || state.slotTextures!=next.slotTextures ||
        state.currentHidden()!=next.currentHidden() || state.binding.soloSlots!=next.binding.soloSlots ||
        state.binding.boneDrivers!=next.binding.boneDrivers || state.binding.ikDrivers!=next.binding.ikDrivers ||
        state.binding.sliderDrivers!=next.binding.sliderDrivers || state.binding.transformDrivers!=next.binding.transformDrivers ||
        state.binding.pathDrivers!=next.binding.pathDrivers || !std::equal(state.binding.links.begin(),state.binding.links.end(),
        next.binding.links.begin(),next.binding.links.end(),[](auto& a,auto& b){return a.target==b.target;});
    if (bonePage() && (next.guides&ae::Bones) && state.binding.boneDrivers!=next.binding.boneDrivers && selected.size()==1 &&
        selected.front().slot.empty() && next.boneDriverSlot(selected.front().name)>=0) focusRequested=true;
    if (source) {
        rememberPage();
        scope=pageScope(scope);
        if (!changed) trees.erase({state.compId,state.layer});
        selected.clear();constraints.clear();constraintBones.clear();slots.clear();actions.clear();selectedEvents.clear();
        status.clear();focusRequested=false;
        activeTrack=0;viewport={};lastDetail={};
        if (changed) pinned=false;
    }
    if (source || skinsChanged) skins=next.currentSkins();
    bool edited=source;
    for (size_t n=0;n<state.lanes.size();++n) {
        auto& lane=next.lanes[n];
        openTracks[n]=!n || !lane.clips.empty() || next.binding.keyedStart[n];
        if (state.lanes[n].clips!=lane.clips) edited=true;
    }
    if (!openTracks[activeTrack]) activeTrack=0;
    if (edited || currentLane().start!=next.lanes[activeTrack].start || currentLane().end!=next.lanes[activeTrack].end) {
        dragState={};group.clear();clipAnchor.reset();clipFocus=false;
        if (source) selectedClip=-2;
        if (!source && pendingGroup && std::all_of(pendingGroup->changes.begin(),pendingGroup->changes.end(),[&](auto& c){
            auto& actual=next.lanes[c.track].clips;
            return std::equal(actual.begin(),actual.end(),c.after.begin(),c.after.end(),[](auto& a,auto& b){
                return a.name==b.name && std::abs(a.at-b.at)<1e-5;
            });
        })) group=pendingGroup->selection;
        pendingGroup.reset();
    }
    state=std::move(next);
    if (source) restorePage(scope);
    if (!state.rig && native->floating) native->floatTimeline(false);
    if (refresh) rebuild(!source);else buttons();
}
void View::syncTime(double time) {
    if (time==currentLane().now) return;
    for (auto& lane:state.lanes) lane.setTime(time);
    if (animating()) native->timeline.needsDisplay=YES;
}
void View::buttons(bool) {native->refresh();}
void View::message(std::string text) {status=std::move(text);buttons();}
void View::deselect() {
    [native->list deselectAll:nil];
    if (animating()) selectClips({});
}
void View::editParts(Parts next) {
    if (next==state.binding.parts) return;
    Request op{Command::split,state.layer};
    op.layers=std::make_shared<LayerEdit>(LayerEdit{state.binding.parts,std::move(next)});
    deselect();
    submit(std::move(op));
}
GuideHover View::hoveredGuide() const {
    auto list=native->list;
    if (!guidePage() || !list.window || !list.window.keyWindow) return {};
    NSPoint p=[list convertPoint:list.window.mouseLocationOutsideOfEventStream fromView:nil];
    if (!NSPointInRect(p,list.visibleRect)) return {};
    int i=int([list rowAtPoint:p]);
    if (i<0 || i>=native->count()) return {};
    auto& row=native->row(i);
    if (constraintPage() && row.parent>=0) return {{},{},state.drivenBones({{row.kind,row.target.name}})};
    if (row.pin()) return {row.target,{}};
    if (row.kind==Node::slot) return {{},row.target.name};
    return {};
}
void View::pickSlot(const std::string& name,bool extend) {
    if (!slotPage()) native->showPage(Scope::order);
    if (!extend || name.empty()) slots.clear();
    if (!name.empty()) toggle(slots,name);
    if (!name.empty() && (searching || !matchesSlotFilter(state,scope,name))) {
        native->search.stringValue=@"";
        scope=Scope::order;
        rebuild();
    }
    native->selectRows(true);
    focusRequested=false;
    buttons();
}
void View::picked(std::vector<Target> targets,bool extend) {
    if (!bonePage()) native->showPage(Scope::bones);
    if (!extend) selected=std::move(targets);else for (auto& t:targets) toggle(selected,t);
    if (std::any_of(selected.begin(),selected.end(),[&](auto& t){return !listsTarget(t);})) {
        scope=Scope::bones;
        native->search.stringValue=@"";
        rebuild();
    }
    for (auto& r:data) if (r.pin() && contains(selected,r.target))
        for (int p=r.parent;p>=0;p=data[p].parent) folds().erase({data[p].kind,data[p].target.name});
    flatten(true);
    native->selectRows(true);
}

void AppKitPanel::refresh() {
    auto& s=v.state;
    bool ready=bool(s.rig);
    file.tag=s.layer?Replace:Import;
    file.title=nsText(s.layer?tr("替换","Replace"):tr("导入","Import"));
    reload.enabled=!s.binding.file.empty();
    lock.enabled=ready;
    lock.title=ready?[NSString stringWithFormat:@"%@%@",v.pinned?@"● ":@"",nsText(s.layerName)]:@"SpineAE";
    for (size_t i=0;i<std::size(v.tabs);++i) if (v.tabs[i].id==v.tab()) {
        tabs.selectedSegment=i;
        [narrowTabs selectItemAtIndex:i];
    }
    status.stringValue=nsText(!v.status.empty()?v.status:!s.error.empty()?s.error:
        !ready?tr("导入动画或选择 Spine 图层","Import an animation or select a Spine layer"):
        s.version+"  ·  "+utf8(s.layerName));
    status.toolTip=status.stringValue;
    timeline.hidden=!v.animating() || !ready;
    timeline.needsDisplay=YES;
    bool picked=!v.selected.empty();
    v.driverChoices();
    v.bindingChoices();
    auto set=[&](NSButton* button,int tag,NSString* title,bool enabled) {
        button.tag=tag;
        button.enabled=ready && enabled;
        button.title=button.toolTip=title;
    };
    switch (v.tab()) {
    case Bones:
        set(primary,ControlBone,nsText(labels::createControl()),!v.uncontrolledBones.empty());
        set(secondary,Create,nsText(tr("烘焙","Bake")),picked && std::any_of(v.selected.begin(),v.selected.end(),[&](auto& t){return !s.bound(t);}));
        break;
    case Actions:
        set(primary,Append,nsText(tr("追加","Append")),!v.actions.empty());
        set(secondary,InsertClip,nsText(tr("插入","Insert")),v.actions.size()==1);
        break;
    case Constraints:
        set(primary,BindControl,nsText(tr("绑定","Bind")),!v.toBind.empty());
        set(secondary,UnbindControl,nsText(labels::unbindConstraint()),!v.toUnbind.empty());
        break;
    case Order:
        set(primary,AddCut,nsText(labels::addSplit()),View::available(s.binding.parts,v.slots));
        set(secondary,ReplaceTexture,nsText(labels::textureReplacement(v.slots.size()==1 && s.slotTexture(v.slots.front()))),v.slots.size()==1);
        break;
    case Skins:
        set(primary,Apply,nsText(tr("应用皮肤","Apply skins")),!v.skins.empty() && v.skins!=s.currentSkins());
        set(secondary,KeySkin,nsText(tr("添加关键帧","Keyframe")),true);
        break;
    case Events:
        set(primary,WriteMarkers,nsText(v.selectedEvents.empty()?tr("写入全部标记","All markers"):tr("写入所选标记","Write selected")),true);
        set(secondary,ArrangeAudio,nsText(v.selectedEvents.empty()?tr("排布全部音效","All audio"):tr("排布所选音效","Selected audio")),true);
        break;
    default: break;
    }
    more.enabled=ready;
    options.enabled=ready;
    root.needsLayout=YES;
}
void Menu::add(int tag,NSString* title,bool enabled,bool checked) {
    auto item=[menu addItemWithTitle:title action:@selector(activate:) keyEquivalent:@""];
    item.target=target;
    item.tag=tag;
    item.enabled=enabled;
    item.state=checked?NSControlStateValueOn:NSControlStateValueOff;
}
NSMenu* AppKitPanel::menu(int source) {
    Menu m(root);
    auto& s=v.state;
    if (source==Settings) {
        m.add(Import,nsText(labels::importAnimation()));
        m.add(Relink,nsText(labels::relink()),s.layer);
        m.add(Report,nsText(labels::textureReport()),bool(s.rig));
        m.add(Clear,nsText(tr("清除动画","Clear animation")),!s.binding.file.empty());
        m.separator();
        m.add(CheckFiles,nsText(tr("检查工程素材","Check project assets")));
        m.add(RelinkFiles,nsText(tr("批量重定位","Relink assets")));
        m.add(Collect,nsText(labels::importAssets()));
        m.separator();
        m.add(AutoImport,nsText(tr("素材自动导入 AE","Auto-import assets to AE")),true,autoImportMedia());
        auto bake=bakeOptions();
        m.add(WorkArea,nsText(tr("仅烘焙 AE 工作区","Bake AE work area only")),true,bake.workArea);
        m.add(Simplify,nsText(tr("自动精简烘焙关键帧","Simplify baked keyframes")),true,bake.simplify);
        if (s.rig && !s.rig->physics.empty())
            m.add(Physics,nsText(tr("连续物理（当前图层）","Continuous physics (this layer)")),true,s.binding.continuousPhysics);
        m.separator();
        m.add(Chinese,@"简体中文（重启 AE）",true,preferredLanguage()==Language::chinese);
        m.add(English,@"English (restart AE)",true,preferredLanguage()==Language::english);
        m.separator();
        for (int level:View::levels) m.add(Scale+level,[NSString stringWithFormat:@"%d%%",level],true,level==v.zoom);
        return m.menu;
    }
    if (source==Options) {
        for (auto& tool:v.tools) if (tool.label && (tool.filter==Scope::bones || View::pageScope(tool.filter)==View::pageScope(v.scope)))
            m.add(tool.id,nsText(tool.label),true,tool.filter!=Scope::bones && v.scope==tool.filter);
        if (v.guidePage()) m.add(Guides,nsText(tr("全部参考线","All guides")),true,s.guides!=0);
        if (v.bonePage()) m.add(BoneAxes,nsText(tr("本地坐标","Local axes")),true,v.localAxes);
        return m.menu;
    }
    m.add(int(primary.tag),primary.title,primary.enabled);
    m.add(int(secondary.tag),secondary.title,secondary.enabled);
    m.separator();
    if (!s.rig) return m.menu;
    if (v.bonePage()) {
        bool bound=std::any_of(v.selected.begin(),v.selected.end(),[&](auto& t){return s.bound(t);});
        bool rebake=v.selected.empty()?!v.searching && (v.scope==Scope::bones || v.scope==Scope::linked) && !s.binding.links.empty():bound;
        m.add(BindAbsolute,nsText(tr("创建接管控制层","Create takeover controls")),!v.uncontrolledBones.empty());
        m.add(SelectBone,nsText(labels::selectControl()),!v.controlledBones.empty());
        m.add(UnbindBone,nsText(labels::unbindBone()),!v.controlledBones.empty());
        m.add(SelectBaked,nsText(tr("选中已烘焙的空对象","Select baked nulls")),bound);
        m.add(Refresh,nsText(s.dirty?tr("重新烘焙 *","Rebake *"):tr("重新烘焙","Rebake")),rebake);
        m.separator();
        m.add(Rotate,nsText(tr("继承旋转","Inherit rotation")),true,v.inherit.rotate);
        m.add(ScaleInherit,nsText(tr("继承缩放","Inherit scale")),true,v.inherit.scale);
        m.add(ThreeD,@"3D",true,v.inherit.threeD);
    } else if (v.animating()) addClipMenu(m);
    else if (v.constraintPage()) {
        m.add(BindAbsoluteIK,nsText(tr("绑定接管控制层","Bind takeover controls")),!v.toBind.empty());
        m.add(SelectIK,nsText(labels::selectControl()),!v.ikControls.empty());
        m.add(Reveal,nsText(tr("显示效果参数","Reveal property")),v.toUnbind.size()==1 && effectConstraint(v.toUnbind.front().first));
    } else if (v.slotPage()) {
        auto& parts=s.binding.parts;
        bool any=!v.slots.empty(),one=v.slots.size()==1;
        int part=one?partIndex(parts,v.slots.front()):-1;
        auto texture=one?s.slotTexture(v.slots.front()):nullptr;
        m.add(ToggleSlot,nsText(tr("显示或隐藏","Toggle visibility")),any);
        m.add(SoloSlot,nsText(tr("独显","Solo")),any);
        m.add(VisKey,nsText(tr("记录可见性关键帧","Key visibility")));
        m.add(ClearVis,nsText(tr("显示全部","Show all")));
        m.add(ClearVisKeys,nsText(tr("清除可见性关键帧","Clear visibility keys")),s.visKeyed);
        m.separator();
        m.add(Extract,nsText(tr("提取为独立图层","Extract as layer")),View::available(parts,v.slots,true));
        m.add(Rename,nsText(tr("重命名","Rename layer")),part>=0);
        m.add(SelectSplit,nsText(tr("选中分层","Select split layer")),part>=0);
        m.add(Remove,nsText(tr("移除所选分层","Remove selected splits")),any && !parts.empty());
        m.add(MergeViews,nsText(tr("合并全部分层","Merge all splits")),!parts.empty());
        m.separator();
        m.add(Shape,nsText(tr("烘焙形状","Bake shapes")),any);
        m.add(Mask,nsText(tr("烘焙蒙版","Bake masks")),any);
        m.add(OpenTexture,nsText(tr("打开贴图合成","Open texture comp")),texture && texture->precomp);
        m.add(SelectTexture,nsText(tr("选中贴图图层","Select texture layer")),texture && texture->layer);
        m.add(Reveal,nsText(tr("显示贴图参数","Reveal texture properties")),texture);
        m.add(ResetTexture,nsText(tr("重置贴图变换","Reset texture transform")),texture);
        m.add(ClearTexture,nsText(labels::restoreTexture()),std::any_of(v.slots.begin(),v.slots.end(),[&](auto& name){return s.slotTexture(name);}));
    } else if (v.tab()==Skins) {
        m.add(ResetSkins,nsText(labels::resetSkins()));
        m.add(ClearSkins,nsText(tr("清除皮肤关键帧","Clear skin keys")),s.skinKeyed);
    } else m.add(ClearMarkers,nsText(v.selectedEvents.empty()?tr("清除全部标记","Clear all markers"):tr("清除所选标记","Clear selected markers")));
    return m.menu;
}
void AppKitPanel::activate(int tag) {
    auto& s=v.state;
    if (tag==Settings || tag==More || tag==Options) {
        auto anchor=tag==Settings?settings:tag==Options?options:more;
        [menu(tag) popUpMenuPositioningItem:nil atLocation:NSMakePoint(0,anchor.bounds.size.height) inView:anchor];
        return;
    }
    if (tag==Tabs || tag==NarrowTabs) {
        int i=int(tag==Tabs?tabs.selectedSegment:narrowTabs.indexOfSelectedItem);
        if (i>=0 && i<int(std::size(v.tabs))) showPage(v.tabs[i].scope);
        return;
    }
    if (tag>=Scale && tag<=Scale+150) {
        v.setZoom(tag-Scale);
        [NSUserDefaults.standardUserDefaults setInteger:v.zoom forKey:@"SpineAE.Zoom"];
        return;
    }
    for (auto& tool:v.tools) if (tag==tool.id && tool.filter!=Scope::bones) {
        v.rememberPage();
        v.scope=v.scope==tool.filter?View::pageScope(v.scope):tool.filter;
        v.rebuild();
        return;
    }
    if (v.animating() && clipAction(tag)) return;
    switch (tag) {
    case Import: v.send(Command::importFile);break;
    case Replace: v.send(Command::replace);break;
    case Reload: v.send(Command::reload);break;
    case Relink: v.send(Command::relink);break;
    case Clear: v.send(Command::clear);break;
    case Report: v.send(Command::report);break;
    case CheckFiles: v.send(Command::checkFiles);break;
    case RelinkFiles: v.send(Command::relinkFiles);break;
    case Collect: v.send(Command::collectFiles);break;
    case Physics: v.send(Command::continuousPhysics);break;
    case AutoImport:case WorkArea:case Simplify:case Chinese:case English: {
        auto bake=bakeOptions();
        auto automatic=autoImportMedia();
        auto lang=preferredLanguage();
        if (tag==AutoImport) automatic=!automatic;
        if (tag==WorkArea) bake.workArea=!bake.workArea;
        if (tag==Simplify) bake.simplify=!bake.simplify;
        if (tag==Chinese || tag==English) lang=tag==English?Language::english:Language::chinese;
        savePreferences(bake,automatic,lang);break;
    }
    case UndoAction:case RedoAction: v.send(tag==UndoAction?Command::historyUndo:Command::historyRedo);break;
    case LockTarget: v.pinned=!v.pinned;break;
    case BoneAxes: v.localAxes=!v.localAxes;break;
    case Guides: v.send(Command::guide);break;
    case Search: v.rebuild();return;
    case Collapse:case Expand:
        v.folds().clear();
        if (tag==Collapse) for (auto& item:v.data) if (item.parent>=0) {
            auto& parent=v.data[item.parent];
            v.folds().emplace(parent.kind,parent.target.name);
        }
        v.flatten(true);return;
    case ControlBone:case BindAbsolute:
        if (!v.uncontrolledBones.empty()) v.requestBoneControls(tag==BindAbsolute?SA_BONE_TAKEOVER:SA_BONE_ADDITIVE);
        break;
    case SelectBone: if (!v.controlledBones.empty()) v.send(Command::selectBoneControl,v.controlledBones);break;
    case UnbindBone: if (!v.controlledBones.empty()) v.send(Command::unbindBone,v.controlledBones);break;
    case SelectBaked: if (!v.selected.empty()) v.send(Command::selectBaked);break;
    case Create: if (!v.selected.empty()) v.send(Command::create);break;
    case Refresh: if (!v.selected.empty() || (!v.searching && (v.scope==Scope::bones || v.scope==Scope::linked))) v.send(Command::refresh);break;
    case Rotate: v.inherit.rotate=!v.inherit.rotate;break;
    case ScaleInherit: v.inherit.scale=!v.inherit.scale;break;
    case ThreeD: v.inherit.threeD=!v.inherit.threeD;break;
    case BindControl:case BindAbsoluteIK: v.requestConstraints(true,tag==BindAbsoluteIK?SA_BONE_TAKEOVER:SA_BONE_ADDITIVE);break;
    case UnbindControl: v.requestConstraints(false);break;
    case SelectIK: v.selectIKControls();break;
    case Reveal: {
        Request request{Command::revealDriver,s.layer};
        if (v.slotPage() && v.slots.size()==1) request.constraints.emplace_back(Node::slot,v.slots.front());
        else if (v.constraintPage() && v.toUnbind.size()==1) request.constraints=v.toUnbind;
        else return;
        v.focusRequested=false;
        v.submit(std::move(request));break;
    }
    case ToggleSlot: v.toggleSlots(v.slots);break;
    case SoloSlot: if (!v.slots.empty()) v.send(Command::soloSlot,v.slots);break;
    case VisKey: v.send(Command::slotVisKey,s.currentHidden());break;
    case ClearVis: v.send(Command::slotVisibility);break;
    case ClearVisKeys: v.send(Command::clearSlotVisKeys);break;
    case Extract:case AddCut: v.addParts(tag==Extract);break;
    case Rename: if (v.slots.size()==1) v.renamePart(partIndex(s.binding.parts,v.slots.front()));break;
    case Remove: v.removeParts(v.slots);break;
    case MergeViews: v.editParts({});break;
    case Shape:case Mask: if (!v.slots.empty()) v.send(tag==Shape?Command::bakeShapes:Command::bakeMasks,v.slots);break;
    case ReplaceTexture: if (v.slots.size()==1) v.send(Command::replaceSlotTexture,v.slots);break;
    case ClearTexture: if (!v.slots.empty()) v.send(Command::restoreSlotTexture,v.slots);break;
    case OpenTexture: if (v.slots.size()==1) v.send(Command::openTextureComp,v.slots);break;
    case SelectTexture: if (v.slots.size()==1) v.send(Command::selectTextureLayer,v.slots);break;
    case SelectSplit: if (v.slots.size()==1) v.send(Command::selectSplitLayer,v.slots);break;
    case ResetTexture: if (v.slots.size()==1) v.send(Command::resetSlotTextureTransform,v.slots);break;
    case Apply: if (!v.skins.empty()) v.send(Command::skins,v.skins);break;
    case KeySkin: v.send(Command::skinKey,v.skins.empty()?s.currentSkins():v.skins);break;
    case ClearSkins: v.send(Command::clearSkinKeys);break;
    case ResetSkins: v.skins.clear();selectRows();v.send(Command::skins);break;
    case WriteMarkers: v.send(Command::events,v.selectedEvents);break;
    case ArrangeAudio: v.send(Command::arrangeAudio,v.selectedEvents);break;
    case ClearMarkers: v.send(Command::clearMarkers,v.selectedEvents);break;
    case Append: v.appendActions();break;
    case InsertClip: if (v.actions.size()==1) v.send(Command::insert,v.actions);break;
    default: return;
    }
    refresh();
}
}
