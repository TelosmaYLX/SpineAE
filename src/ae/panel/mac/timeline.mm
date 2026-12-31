#include "panel/mac/native.h"
#include "model/params.h"
#include <cmath>

using namespace sae::ae::panel;
@implementation SAEClipTimeline
- (BOOL)isFlipped {return YES;}
- (BOOL)acceptsFirstResponder {return YES;}
- (void)drawRect:(NSRect)dirty {if (_panel) _panel->draw();}
- (void)mouseDown:(NSEvent*)event {
    [self.window makeFirstResponder:self];
    if (_panel) _panel->mouse(event);
}
- (void)mouseDragged:(NSEvent*)event {if (_panel) _panel->mouse(event);}
- (void)mouseUp:(NSEvent*)event {if (_panel) _panel->mouse(event);}
- (NSMenu*)menuForEvent:(NSEvent*)event {
    if (!_panel) return nil;
    _panel->mouse(event,true);
    return _panel->menu(List);
}
- (void)keyDown:(NSEvent*)event {
    if (!_panel || !_panel->key(event,true)) [super keyDown:event];
}
- (void)scrollWheel:(NSEvent*)event {if (_panel) _panel->zoom(event);}
- (void)magnifyWithEvent:(NSEvent*)event {if (_panel) _panel->zoom(event);}
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    return _panel && sender.draggingSource==_panel->list?NSDragOperationCopy:NSDragOperationNone;
}
- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    return _panel && sender.draggingSource==_panel->list &&
        _panel->drop([self convertPoint:sender.draggingLocation fromView:nil],[sender.draggingPasteboard stringForType:NSPasteboardTypeString]);
}
@end

namespace sae::ae::panel {
namespace {
enum ClipTag {
    Play=2000,RemoveClip,ReplaceClip,Duplicate,MoveBack,MoveForward,TrackEnabled,CloseTrack,LoopClip,Once,DefaultLoop,
    Reverse,FlipX,FlipY,ResetLength,ResetMix,TimeUnit
};
void fill(NSRect box,NSColor* color) {
    [color setFill];
    NSRectFill(box);
}
void text(NSString* label,NSRect box,NSColor* color) {
    [label drawInRect:box withAttributes:@{NSFontAttributeName:[NSFont systemFontOfSize:11],NSForegroundColorAttributeName:color}];
}
}

int View::timeX(double at) const {return AppKitPanel::rail+viewport.offset(currentLane(),at,native->width());}
double View::timeAt(int x) const {return viewport.timeAt(currentLane(),x-AppKitPanel::rail,native->width());}
CGFloat AppKitPanel::laneHeight() const {
    return std::max(1.,(timeline.bounds.size.height-ruler)/v.rowCount());
}
int AppKitPanel::trackAt(NSPoint p) const {
    if (p.y<ruler || p.y>=timeline.bounds.size.height) return -1;
    int row=int((p.y-ruler)/laneHeight());
    for (int n=0;n<int(v.openTracks.size());++n) if (v.openTracks[n] && !row--) return n;
    return -1;
}
void AppKitPanel::draw() {
    fill(timeline.bounds,[NSColor colorWithWhite:.105 alpha:1]);
    if (!v.state.rig || !v.animating() || v.visibleEnd()<=v.visibleStart()) return;
    NSColor *white=NSColor.whiteColor,*muted=NSColor.lightGrayColor,*blue=NSColor.systemBlueColor;
    auto& lane=v.currentLane();
    int w=width();
    text(nsText(v.showFrames?tr("帧","Fr"):tr("秒","Sec")),NSMakeRect(6,4,rail-8,18),muted);
    int divisions=std::max(1,w/65);
    for (int i=0;i<divisions;++i) {
        int x=rail+i*w/divisions;
        text(nsText(v.formatTime(v.timeAt(x),false)),NSMakeRect(x+3,3,59,18),muted);
        fill(NSMakeRect(x,ruler-6,1,6),muted);
    }
    auto h=laneHeight();
    for (size_t track=0;track<v.openTracks.size();++track) if (v.openTracks[track]) {
        auto& current=v.state.lanes[track];
        auto y=ruler+h*v.rowCount(track);
        fill(NSMakeRect(0,y,rail+w,h-1),[NSColor colorWithWhite:track==v.activeTrack?.23:.16 alpha:1]);
        auto title=!track?nsText(tr("主轨","Main")):[NSString stringWithFormat:@"%@ %zu",current.enabled?@"●":@"○",track];
        text(title,NSMakeRect(5,y+h/2-7,rail-6,16),track==v.activeTrack?blue:muted);
        auto& clips=v.shownClips(track);
        for (int i=0;i<int(clips.size());++i) {
            auto& clip=clips[i];
            int x=v.timeX(clip.at),end=v.timeX(v.shownEnd(track,i));
            if (x>=end || h<5) continue;
            bool chosen=v.group.count({track,i}) || (track==v.activeTrack && i==v.clipIndex());
            auto color=chosen?blue:!current.enabled?NSColor.darkGrayColor:[NSColor colorWithRed:.2 green:.37 blue:.46 alpha:1];
            if (v.state.missingAction(clip.name)) color=NSColor.systemRedColor;
            auto box=NSMakeRect(x+1,y+2,std::max(1,end-x-2),h-5);
            [color setFill];
            [[NSBezierPath bezierPathWithRoundedRect:box xRadius:3 yRadius:3] fill];
            if (end-x>15) text(nsText(clip.name),NSMakeRect(x+5,y+h/2-7,end-x-10,15),white);
            if (v.canMix(track,i)) {
                int mixEnd=std::min(end,v.timeX(clip.at+v.shownMix(track,i)));
                if (mixEnd>x+1) fill(NSMakeRect(x+1,y+h-5,mixEnd-x-1,2),NSColor.systemOrangeColor);
            }
        }
    }
    auto line=[&](double at,NSColor* color) {
        if (v.inView(at)) fill(NSMakeRect(v.timeX(at),2,1.5,timeline.bounds.size.height-2),color);
    };
    line(lane.now,NSColor.systemRedColor);
    if (v.dragState.seam) line(*v.dragState.seam,NSColor.systemOrangeColor);
    if (v.dragState.kind==Gesture::box) fill(marquee,[blue colorWithAlphaComponent:.22]);
    if (v.dragState.kind==Gesture::move && !v.dragState.valid) line(v.preview,NSColor.systemOrangeColor);
}
void AppKitPanel::floatTimeline(bool detached) {
    if (detached && !floating) {
        floating=[[NSPanel alloc] initWithContentRect:NSMakeRect(0,0,810,245)
            styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskResizable
            backing:NSBackingStoreBuffered defer:NO];
        floating.title=nsText(labels::floatingTimeline());
        floating.releasedWhenClosed=NO;
        floating.delegate=root;
        floating.minSize=NSMakeSize(300,160);
        [timeline removeFromSuperview];
        floating.contentView=timeline;
        [floating center];
        [floating makeKeyAndOrderFront:nil];
    } else if (!detached && floating) {
        floating.delegate=nil;
        floating.contentView=nil;
        [floating orderOut:nil];
        floating=nil;
        [root addSubview:timeline];
    }
    refresh();
}
void AppKitPanel::zoom(NSEvent* event) {
    auto& lane=v.currentLane();
    if (lane.end<=lane.start) return;
    auto p=[timeline convertPoint:event.locationInWindow fromView:nil];
    auto previous=v.viewport;
    if (event.type==NSEventTypeScrollWheel && std::abs(event.scrollingDeltaX)>std::abs(event.scrollingDeltaY))
        v.viewport.moveTo(previous.left-event.scrollingDeltaX*previous.span/width());
    else {
        double amount=event.type==NSEventTypeMagnify?event.magnification:event.scrollingDeltaY*.04;
        v.viewport.zoom(lane,std::exp(-amount),std::clamp((p.x-rail)/width(),0.,1.));
    }
    if (v.viewport.span==1 && previous.span<1) v.lastDetail=previous;
    timeline.needsDisplay=YES;
}
bool AppKitPanel::drop(NSPoint p,NSString* title) {
    int track=trackAt(p);
    if (track<0 || p.x<rail || !title || !v.animating() || !v.state.rig) return false;
    auto name=utf8(wideText(title));
    auto& lane=v.state.lanes[track];
    if (v.state.missingAction(name) || (!lane.enabled && !lane.clips.empty()) || lane.end<=lane.start) return false;
    v.actions={name};
    v.chooseTrack(track);
    v.dropTrack=track;
    v.preview=v.timeAt(int(p.x));
    v.dragState.kind=Gesture::drop;
    v.snapEdges(int(p.x),false,-1);
    v.dragState={};
    for (auto& clip:lane.clips) if (std::abs(clip.at-v.preview)<1e-5) {
        v.message(tr("起点已占用，请用替换命令","Start time taken. Use Replace clip."));return false;
    }
    Request op{Command::drop,v.state.layer,{},{},v.actions,v.preview,0,v.activeTrack};
    op.range={v.dropLength(),1};
    v.submit(std::move(op));
    return true;
}
void AppKitPanel::mouse(NSEvent* event,bool context) {
    auto& lane=v.currentLane();
    if (!v.state.rig || lane.end<=lane.start || lane.frame<=0) return;
    NSPoint p=[timeline convertPoint:event.locationInWindow fromView:nil];
    int track=trackAt(p);
    int x=std::clamp(int(p.x),rail,rail+width());
    bool up=event.type==NSEventTypeLeftMouseUp;
    bool shift=event.modifierFlags&NSEventModifierFlagShift;
    bool command=event.modifierFlags&NSEventModifierFlagCommand;
    bool option=event.modifierFlags&NSEventModifierFlagOption;
    auto& drag=v.dragState;
    timeline.needsDisplay=YES;
    if (event.type==NSEventTypeLeftMouseDown || context) {
        bool right=context;
        press=p;
        drag={};
        v.moveOp.edit.reset();
        if (track<0) {
            if (right) return;
            if (x==rail) {clipAction(TimeUnit);return;}
            drag.kind=Gesture::scrub;
        } else {
            if (p.x<rail) {
                v.chooseTrack(track);
                if (!right && track && event.clickCount==2) v.send(Command::enableTrack);
                return;
            }
            int trim=v.tail(x,track),left=option?v.head(x,track):-1;
            int index=left>=0?left:trim>=0?trim:v.clipAt(x,track);
            if (index<0) {
                v.chooseTrack(track);
                v.priorSelection=command?v.selection():ClipSet{};
                if (!right && event.clickCount==2 && v.actions.size()==1) {drop(p,nsText(v.actions.front()));return;}
                if (!right) {drag.kind=Gesture::box;marquee={};}
                return;
            }
            auto chosen=v.selection();
            auto key=std::make_pair(size_t(track),index);
            if (!right || !chosen.count(key)) {
                if (shift && v.clipAnchor && v.clipAnchor->first==size_t(track)) {
                    if (!command) chosen.clear();
                    for (int i=std::min(v.clipAnchor->second,index);i<=std::max(v.clipAnchor->second,index);++i)
                        chosen.emplace(track,i);
                } else if (command) {if (!chosen.erase(key)) chosen.insert(key);}
                else if (!chosen.count(key)) chosen={key};
                v.selectClips(std::move(chosen));
            }
            if (right || command || shift || !v.state.lanes[track].enabled) return;
            v.moving=index;
            v.dropTrack=track;
            drag.kind=!v.group.empty()?Gesture::batch:left>=0?Gesture::trimIn:trim>=0?Gesture::trim:Gesture::pending;
            return;
        }
    }
    if (drag.kind==Gesture::none) return;
    if (drag.kind==Gesture::scrub) {
        double time=v.scrubTime(x,shift);
        v.syncTime(Playback::sequenceTime(time,v.state.period));
        v.submit({Command::seek,v.state.layer,{},{},{},time});
    } else if (drag.kind==Gesture::box) {
        marquee=NSMakeRect(std::min(press.x,p.x),std::min(press.y,p.y),std::abs(p.x-press.x),std::abs(p.y-press.y));
        auto chosen=v.priorSelection;
        for (size_t n=0;n<v.openTracks.size();++n) if (v.openTracks[n]) {
            auto& clips=v.state.lanes[n].clips;
            for (int i=0;i<int(clips.size());++i) {
                int start=v.timeX(clips[i].at),end=v.timeX(v.shownEnd(n,i));
                auto box=NSMakeRect(start,ruler+v.rowCount(n)*laneHeight(),end-start,laneHeight());
                if (end>start && NSIntersectsRect(marquee,box)) chosen.emplace(n,i);
            }
        }
        v.selectClips(std::move(chosen));
    } else if (std::abs(p.x-press.x)>2 || (track>=0 && track!=int(v.activeTrack) && (drag.kind==Gesture::pending || drag.kind==Gesture::move))) {
        double delta=std::round((p.x-press.x)*(v.visibleEnd()-v.visibleStart())/width()/lane.frame)*lane.frame;
        if (drag.kind==Gesture::batch) {
            Request op{Command::moveSwitch,v.state.layer};
            op.group=v.group;op.track=v.activeTrack;op.at=delta;op.copy=option;
            op.edit=std::make_shared<ClipEdit>(planEdit(v.state.lanes,op));
            drag.valid=op.edit->error.empty();
            v.moveOp=std::move(op);
        } else {
            auto& clip=lane.clips.at(v.moving);
            if (drag.kind==Gesture::pending) drag.kind=Gesture::move;
            if (drag.kind==Gesture::move) {
                if (track<0) track=int(v.dropTrack);
                drag.target(track,v.dropTrack,command,shift);
                v.dropTrack=track;
                v.preview=lane.snap(clip.at+delta);
                if (!command) v.snapEdges(v.timeX(v.preview),shift,-1);
                v.previewMove(track,-1);
            } else if (drag.kind==Gesture::trim) {
                drag.target(int(v.activeTrack),v.activeTrack,command,shift);
                v.preview=std::clamp(lane.snap(v.visibleStart()+(x-rail)*(v.visibleEnd()-v.visibleStart())/width()),
                                     std::min(clip.at+lane.frame,lane.end),lane.end);
                if (!command) v.snapEdges(x,shift,-1);
                if (drag.stepping) v.snapCycle(x,v.activeTrack);
                drag.valid=v.preview>clip.at;
            } else if (drag.kind==Gesture::trimIn) {
                double end=clip.range.length?clip.at+clip.range.length:v.moving+1<int(lane.clips.size())?lane.clips[v.moving+1].at:lane.end;
                auto span=clip.range;
                v.preview=std::min(end-lane.frame,v.timeAt(x));
                span.in=std::max(0.,span.in+(v.preview-clip.at)*lane.rate*span.rate*.01);
                span.length=end-v.preview;
                Request op{Command::trimIn,v.state.layer,{},{},{clip.name},v.preview,clip.at,v.activeTrack,-1,0,span};
                op.edit=std::make_shared<ClipEdit>(planEdit(v.state.lanes,op));
                drag.valid=op.edit->error.empty();
                v.moveOp=std::move(op);
            }
        }
    } else drag.valid=false;
    if (!up) return;
    auto finished=drag;
    drag={};
    if (finished.kind==Gesture::move || finished.kind==Gesture::trimIn || finished.kind==Gesture::batch) {
        if (finished.valid) {
            if (finished.kind==Gesture::batch) v.pendingGroup=v.moveOp.edit;
            v.commitEdit(std::move(v.moveOp));
        } else if (v.moveOp.edit && !v.moveOp.edit->error.empty()) v.message(v.moveOp.edit->error);
        v.moveOp={Command::moveSwitch};
    } else if (finished.kind==Gesture::trim && finished.valid) {
        auto& clip=lane.clips.at(v.moving);
        auto range=clip.range;
        range.length=v.preview-clip.at;
        if (finished.stepping) range.loop=1;
        v.submit({Command::trim,v.state.layer,{},{},{clip.name},clip.at,0,v.activeTrack,-1,0,range});
    }
}

void AppKitPanel::addClipMenu(Menu& m) {
    auto& lane=v.currentLane();
    int i=v.clipIndex();
    m.add(Play,nsText(tr("播放或暂停","Play or pause")));
    m.add(AddLane,nsText(tr("添加叠加轨","Add track")),v.rowCount()<int(v.openTracks.size()));
    if (v.activeTrack) {
        m.add(TrackEnabled,nsText(tr("启用叠加轨","Enable track")),true,lane.enabled);
        m.add(CloseTrack,nsText(tr("收起空轨","Close empty track")),lane.clips.empty());
    }
    if (i>=0 && lane.enabled && v.group.empty()) {
        auto& clip=lane.clips[i];
        m.separator();
        m.add(ReplaceClip,nsText(tr("替换为所选动画","Replace with selected animation")),v.canReplace(v.activeTrack,i));
        m.add(MoveBack,nsText(tr("前移","Move earlier")),i>0);
        m.add(MoveForward,nsText(tr("后移","Move later")),i+1<int(lane.clips.size()));
        m.separator();
        m.add(Cycles,nsText(tr("轮次…","Cycles…")));
        m.add(InEdit,nsText(tr("裁入…","Trim in…")));
        m.add(RateEdit,nsText(labels::animationSpeed()));
        m.add(FadeEdit,nsText(tr("淡出…","Fade out…")));
        m.add(MixEdit,nsText(tr("过渡时长…","Mix duration…")),v.canMix(v.activeTrack,i));
        m.add(ResetMix,nsText(tr("重置过渡","Reset mix")),clip.mix>=0);
        m.add(ResetLength,nsText(tr("自动时长","Automatic length")),clip.range.length>0);
        m.add(DefaultLoop,nsText(tr("跟随轨道循环","Follow track loop")),true,clip.range.loop<0);
        m.add(LoopClip,nsText(tr("循环播放","Loop")),true,clip.range.loop==1);
        m.add(Once,nsText(tr("播放一次","Play once")),true,!clip.range.loop);
        m.add(Reverse,nsText(tr("倒放","Reverse")),true,clip.range.rate<0);
        m.add(FlipX,nsText(tr("水平翻转","Flip horizontal")),true,clip.range.flip&1);
        m.add(FlipY,nsText(tr("垂直翻转","Flip vertical")),true,clip.range.flip&2);
    }
    m.separator();
    m.add(Duplicate,nsText(tr("复制片段","Duplicate clips")),!v.selection().empty());
    m.add(RemoveClip,nsText(tr("删除片段","Delete clips")),!v.selection().empty());
    m.separator();
    m.add(MainSnap,nsText(tr("主轨吸附","Main track snap")),true,v.mainSnap);
    m.add(AutoSnap,nsText(tr("自动吸附","Snap to clips")),true,v.autoSnap);
    m.add(TimeUnit,nsText(tr("显示帧数","Show frames")),true,v.showFrames);
    m.add(TimelineRange,nsText(tr("全览或恢复范围","Fit or restore range")));
    m.add(WideTimeline,nsText(labels::floatingTimeline()),true,floating!=nil);
}
void AppKitPanel::number(Id field) {
    int i=v.clipIndex();
    auto& lane=v.currentLane();
    if (!lane.enabled || i<0) return;
    auto clip=lane.clips[i];
    auto alert=[NSAlert new];
    for (auto& tip:v.fieldTips) if (field==tip.id) {
        alert.messageText=nsText(tip.tip);
        break;
    }
    bool pct=field==RateEdit,cycles=field==Cycles;
    double t=field==MixEdit?v.shownMix(v.activeTrack,i):field==FadeEdit?clip.range.fadeOut:clip.range.in;
    NSString* value=pct?[NSString stringWithFormat:@"%.5g",clip.range.rate*100]:cycles?@"1":nsText(v.formatTime(t,false));
    auto input=[NSTextField textFieldWithString:value];
    input.frame=NSMakeRect(0,0,250,24);
    alert.accessoryView=input;
    alert.window.initialFirstResponder=input;
    alert.informativeText=pct?@"%":cycles?@"":v.showFrames?nsText(tr("帧","Frames")):nsText(tr("秒","Seconds"));
    [alert addButtonWithTitle:nsText(tr("应用","Apply"))];
    [alert addButtonWithTitle:nsText(tr("取消","Cancel"))].keyEquivalent=@"\e";
    while ([alert runModal]==NSAlertFirstButtonReturn) {
        auto scanner=[NSScanner scannerWithString:input.stringValue];
        double n=0;
        bool valid=[scanner scanDouble:&n] && scanner.isAtEnd && std::isfinite(n);
        if (!pct && !cycles && v.showFrames && lane.frame>0) n*=lane.frame;
        if (!valid || (pct?(n< -1000 || n>1000):cycles?(n<1 || n>99999999 || n!=std::floor(n)):
            n<0 || ((field==MixEdit || field==FadeEdit) && n>maxMix))) {
            alert.informativeText=nsText(tr("数值超出范围","Value out of range"));continue;
        }
        Request op{Command::trim,v.state.layer,{},{},{clip.name},clip.at,0,v.activeTrack,-1,0,clip.range};
        if (cycles) op.passes=int(n);
        else if (pct) op.range.rate=n*.01;
        else if (field==InEdit) op.range.in=n;
        else if (field==MixEdit) {op.command=Command::transition;op.mix=n;}
        else {
            op.range.fadeOut=n;
            if (n>0 && op.range.length<=0) op.range.length=std::max(lane.frame,v.shownEnd(v.activeTrack,i)-clip.at);
        }
        v.submit(std::move(op));break;
    }
}
bool AppKitPanel::clipAction(int tag) {
    auto& lane=v.currentLane();
    int i=v.clipIndex();
    switch (tag) {
    case AddLane:
        for (size_t n=1;n<v.openTracks.size();++n) if (!v.openTracks[n]) {
            v.openTracks[n]=true;
            v.chooseTrack(n);
            v.send(Command::addTrack);break;
        }
        break;
    case CloseTrack:
        if (v.activeTrack && lane.clips.empty()) {
            v.send(Command::closeTrack);
            v.openTracks[v.activeTrack]=false;
            v.chooseTrack(0);
        }
        break;
    case TrackEnabled: if (v.activeTrack) v.send(Command::enableTrack);break;
    case MainSnap: v.mainSnap=!v.mainSnap;break;
    case AutoSnap: v.autoSnap=!v.autoSnap;break;
    case TimeUnit:
        v.setShowFrames(!v.showFrames);
        [NSUserDefaults.standardUserDefaults setBool:v.showFrames forKey:@"SpineAE.TimeUnit"];break;
    case TimelineRange:
        if (v.viewport.span<1) {v.lastDetail=v.viewport;v.viewport={};}
        else v.viewport=v.lastDetail;
        break;
    case WideTimeline: floatTimeline(!floating);break;
    case Play: v.send(Command::preview);break;
    case Duplicate: v.shiftClips(0);break;
    case RemoveClip:
        if (!v.group.empty()) v.deleteGroup();
        else if (!v.selection().empty()) v.editClip(Command::removeSwitch);
        break;
    case MoveBack:case MoveForward:
        if (i>=0 && (tag!=MoveBack || i>0)) v.editClip(Command::moveSwitch,i+(tag==MoveBack?-1:1));
        break;
    case ReplaceClip: v.editClip(Command::replaceClip);break;
    case Cycles:case InEdit:case MixEdit:case RateEdit:case FadeEdit: number(Id(tag));break;
    case LoopClip:case Once:case DefaultLoop:case ResetLength:case FlipX:case FlipY:case Reverse:case ResetMix: {
        if (i<0 || !lane.enabled) break;
        auto clip=lane.clips[i];
        if (tag==FlipX || tag==FlipY) clip.range.flip^=tag==FlipX?1:2;
        else if (tag==ResetLength) clip.range.length=0;
        else if (tag==Reverse) clip.range.rate=clip.range.rate?-clip.range.rate:-1;
        else if (tag!=ResetMix) clip.range.loop=tag==DefaultLoop?-1:tag==LoopClip;
        v.submit({tag==ResetMix?Command::transition:Command::trim,v.state.layer,{},{},{clip.name},
                  clip.at,0,v.activeTrack,-1,0,clip.range});
        break;
    }
    default: return false;
    }
    refresh();
    return true;
}
bool AppKitPanel::key(NSEvent* event,bool onTimeline) {
    auto text=event.charactersIgnoringModifiers.lowercaseString;
    if (!text.length) return false;
    auto key=[text characterAtIndex:0];
    bool command=event.modifierFlags&NSEventModifierFlagCommand;
    bool option=event.modifierFlags&NSEventModifierFlagOption;
    bool shift=event.modifierFlags&NSEventModifierFlagShift;
    if (key==27) {
        v.dragState={};v.moveOp={Command::moveSwitch};
        v.deselect();return true;
    }
    if (command && key=='z') {activate(shift?RedoAction:UndoAction);return true;}
    if (key==NSCarriageReturnCharacter && !onTimeline && primary.enabled) {activate(int(primary.tag));return true;}
    if (!v.animating()) return false;
    if (key==' ' && !command) {
        if (![event isARepeat]) clipAction(Play);
        return true;
    }
    if (!onTimeline) return false;
    if (key==NSDeleteFunctionKey || key==NSDeleteCharacter || key==NSBackspaceCharacter) return clipAction(RemoveClip);
    if (command && key=='d') return clipAction(Duplicate);
    if (command && key=='a') {
        ClipSet clips;
        for (size_t n=0;n<v.openTracks.size();++n) if (v.openTracks[n])
            for (int i=0;i<int(v.state.lanes[n].clips.size());++i) clips.emplace(n,i);
        v.selectClips(std::move(clips));return true;
    }
    if (key=='p' && !command) return clipAction(MainSnap);
    if (key==NSLeftArrowFunctionKey || key==NSRightArrowFunctionKey) {
        int frames=(key==NSLeftArrowFunctionKey?-1:1)*(shift?10:1);
        if (option) v.shiftClips(frames);
        else {
            Request op{Command::seek,v.state.layer};
            op.frameStep=frames;
            v.submit(std::move(op));
        }
        return true;
    }
    return false;
}
}
