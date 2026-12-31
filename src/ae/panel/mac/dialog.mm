#include "panel/dialog.h"
#include "panel/update.h"
#include "shared/text.h"
#import <AppKit/AppKit.h>
#include <algorithm>

namespace sae::ae::panel {
namespace {
NSAlert* alert(NSString* title,NSString* action=nil,NSString* detail=nil) {
    auto box=[NSAlert new];
    box.messageText=title;
    if (detail) box.informativeText=detail;
    [box addButtonWithTitle:action ?: nsText(tr("关闭","Close"))];
    if (action) [box addButtonWithTitle:nsText(tr("取消","Cancel"))].keyEquivalent=@"\e";
    return box;
}

bool report(NSString* title,const std::wstring& text,NSString* action=nil) {
    auto box=alert(title,action);
    auto scroll=[[NSScrollView alloc] initWithFrame:NSMakeRect(0,0,460,235)];
    scroll.hasVerticalScroller=YES;
    auto body=[[NSTextView alloc] initWithFrame:NSMakeRect(0,0,scroll.contentSize.width,scroll.contentSize.height)];
    body.editable=NO;
    body.font=[NSFont systemFontOfSize:13];
    body.autoresizingMask=NSViewWidthSizable;
    body.string=nsText(text);
    scroll.documentView=body;
    box.accessoryView=scroll;
    return [box runModal]==NSAlertFirstButtonReturn;
}
NSButton* check(NSView* parent,CGFloat y,NSString* name,bool enabled) {
    auto button=[NSButton checkboxWithTitle:name target:nil action:NULL];
    button.frame=NSMakeRect(0,y,parent.frame.size.width,22);
    button.state=enabled?NSControlStateValueOn:NSControlStateValueOff;
    [parent addSubview:button];
    return button;
}
void caption(NSView* parent,NSRect frame,NSString* name) {
    auto text=[NSTextField labelWithString:name];
    text.frame=frame;
    text.toolTip=name;
    text.lineBreakMode=NSLineBreakByTruncatingMiddle;
    [parent addSubview:text];
}
}

bool editLayerName(NativeWindow,std::wstring& value) {
    auto box=alert(nsText(tr("图层名称","Layer name")),nsText(tr("确定","OK")));
    auto edit=[NSTextField textFieldWithString:nsText(value)];
    edit.frame=NSMakeRect(0,0,300,24);
    box.accessoryView=edit;
    box.window.initialFirstResponder=edit;
    while ([box runModal]==NSAlertFirstButtonReturn) {
        auto name=[edit.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
        if (name.length && name.length<=128) {value=wideText(name);return true;}
        box.informativeText=nsText(tr("名称长度须为 1 至 128 个字符","Enter a name of 1 to 128 characters"));
    }
    return false;
}
bool confirmClear(NativeWindow) {
    auto box=alert(nsText(tr("清除动画","Clear animation")),nsText(tr("清除","Clear")),
        nsText(tr("清除当前图层的素材和编排？已烘焙的空对象将保留。","Remove the asset and clips from this layer? Baked nulls will stay.")));
    return [box runModal]==NSAlertFirstButtonReturn;
}
void missingSplit(NativeWindow) {
    [alert(nsText(tr("缺少分层插槽","Missing slots")),nil,
        nsText(tr("请选择新的插槽，或取消更新后先移除对应的分层。","Choose new slots or cancel and remove the affected splits first."))) runModal];
}
void wrongJson(NativeWindow) {
    [alert(nsText(tr("导入动画失败","Animation import failed")),nil,
        nsText(tr("未找到有效的 Spine 动画数据。请选择导出的骨架文件或 .spine 工程文件。",
                  "No Spine animation data found. Choose an exported skeleton or a .spine project."))) runModal];
}
void showError(NativeWindow,const std::wstring& text) {
    [alert(nsText(tr("操作失败","Operation failed")),nil,nsText(text)) runModal];
}
bool fileReport(NativeWindow,const std::wstring& text,const wchar_t* action) {
    return report(nsText(tr("Spine 工程素材","Spine project assets")),text,action?nsText(action):nil);
}
void textureReport(NativeWindow,const std::wstring& text) {
    report(nsText(labels::textureReport()),text);
}
ReplaceMode chooseReplacement(NativeWindow,const fs::path& current,const fs::path& incoming,
                              const std::string& currentRig,const std::string& incomingRig) {
    auto display=[](const fs::path& path,const std::string& rig) {
        return nsText(path.u8string()+(rig.empty()?"":" ["+rig+"]"));
    };
    auto box=alert(nsText(tr("替换素材","Replace asset")),nsText(tr("保留现有编排","Keep clips")),
        [NSString stringWithFormat:@"%@\n→ %@\n\n%@",display(current,currentRig),display(incoming,incomingRig),
            nsText(tr("重新开始会清除原编排和烘焙绑定，保留空对象。","Restart clears clips and bake links. Nulls will stay."))]);
    [box addButtonWithTitle:nsText(tr("重新开始","Restart"))];
    auto result=[box runModal];
    return result==NSAlertFirstButtonReturn?ReplaceMode::keep:
           result==NSAlertThirdButtonReturn?ReplaceMode::restart:ReplaceMode::cancel;
}

bool reviewUpdate(NativeWindow owner,AssetUpdate& update) {
    auto box=alert(nsText(tr("更新素材","Update asset")),nsText(tr("确认更新","Update")),
        [NSString stringWithFormat:@"%@ %zu    %@ %d",nsText(tr("待处理","Review")),update.rows.size(),
            nsText(tr("新增动画","New animations")),update.added]);
    auto height=update.rows.size()*30.;
    auto view=[[NSView alloc] initWithFrame:NSMakeRect(0,0,530,std::min(height,240.)+52)];
    auto scroll=[[NSScrollView alloc] initWithFrame:NSMakeRect(0,52,530,std::min(height,240.))];
    scroll.hasVerticalScroller=YES;
    auto list=[[NSView alloc] initWithFrame:NSMakeRect(0,0,502,height)];
    scroll.documentView=list;
    [view addSubview:scroll];
    bool timing=false;
    auto choices=[NSMutableDictionary<NSNumber*,NSPopUpButton*> new];
    for (size_t i=0;i<update.rows.size();++i) {
        auto& row=update.rows[i];
        CGFloat y=height-30*(i+1);
        caption(list,NSMakeRect(4,y+4,84,20),nsText(updateType(row.kind)));
        caption(list,NSMakeRect(90,y+4,170,20),nsText(updateTarget(row.old)));
        timing|=row.kind==Change::duration || row.kind==Change::action;
        if (row.kind==Change::duration) {
            caption(list,NSMakeRect(265,y+4,232,20),[NSString stringWithFormat:@"%.4g s → %.4g s",row.before,row.after]);
            continue;
        }
        auto choice=[[NSPopUpButton alloc] initWithFrame:NSMakeRect(265,y+2,232,26) pullsDown:NO];
        [choice addItemWithTitle:nsText(updateDefault(row.kind))];
        for (auto& target:update.options.at(row.kind))
            [choice.menu addItemWithTitle:nsText(updateTarget(target)) action:NULL keyEquivalent:@""];
        [choice selectItemAtIndex:row.choice+1];
        [list addSubview:choice];
        choices[@(i)]=choice;
    }
    [list scrollPoint:NSMakePoint(0,height)];
    auto cycles=check(view,25,nsText(tr("保持循环次数，顺延同轨后续动画","Keep loop counts and shift later clips on this track")),update.cycles);
    auto refresh=check(view,0,nsText(tr("更新后重新烘焙，重写已匹配空对象的轨迹","Rebake and overwrite matching null keyframes")),update.refresh);
    cycles.hidden=!timing;
    refresh.hidden=!update.pins;
    box.accessoryView=view;
    while ([box runModal]==NSAlertFirstButtonReturn) {
        bool complete=true;
        for (size_t i=0;i<update.rows.size();++i) {
            auto kind=update.rows[i].kind;
            if ((kind==Change::split || kind==Change::fixed) && choices[@(i)].indexOfSelectedItem<=0) {
                [list scrollRectToVisible:choices[@(i)].frame];
                missingSplit(owner);
                complete=false;
                break;
            }
        }
        if (!complete) continue;
        for (NSNumber* index in choices) update.rows[index.unsignedIntegerValue].choice=int(choices[index].indexOfSelectedItem)-1;
        update.cycles=timing && cycles.state==NSControlStateValueOn;
        update.refresh=update.pins && refresh.state==NSControlStateValueOn;
        return true;
    }
    return false;
}

SlotTextureResult editSlotTexture(NativeWindow owner,const SlotTextureInfo& info,const PickTextureFile& pickFile) {
    SlotTextureResult result;
    auto title=nsText(labels::textureReplacement(info.hasReplacement));
    auto box=alert(title,nsText(tr("继续","Continue")),nsText(info.slotName));
    auto source=[[NSPopUpButton alloc] initWithFrame:NSMakeRect(0,0,354,26) pullsDown:NO];
    int selected=0;
    for (auto& c:info.candidates) {
        if (c.id==info.currentLayer) selected=int(source.numberOfItems);
        [source addItemWithTitle:nsText(textureLayerLabel(c.layerNumber,c.name))];
    }
    int create=int(source.numberOfItems);
    [source addItemWithTitle:nsText(tr("新建替换合成","New comp"))];
    if (pickFile) [source addItemWithTitle:nsText(tr("导入图片","Import image"))];
    [source selectItemAtIndex:selected];
    box.accessoryView=source;
    if (info.hasReplacement) [box addButtonWithTitle:nsText(labels::restoreTexture())];
    auto answer=[box runModal];
    if (answer==NSAlertThirdButtonReturn) {result.action=SlotTextureAction::restore;return result;}
    if (answer!=NSAlertFirstButtonReturn) return {};
    auto index=source.indexOfSelectedItem;
    int mode=SA_INHERIT;
    if (index==create) result.action=SlotTextureAction::createComp;
    else if (index>create && pickFile) {
        result.importPath=pickFile(owner);
        if (result.importPath.empty()) return {};
        result.action=SlotTextureAction::importFile;
        mode=SA_FREE;
    } else if (index>=0 && index<create) {
        auto& layer=info.candidates[index];
        result.layerId=layer.id;
        result.hideLayer=layer.id!=info.currentLayer || !layer.visible;
        result.action=SlotTextureAction::bindLayer;
        if (info.origWidth<=0 || info.origHeight<=0 || layer.width!=info.origWidth || layer.height!=info.origHeight) mode=SA_FREE;
    } else return {};
    if (info.hasReplacement) mode=info.currentMode;
    bool comp=index==create;
    box=alert(title,nsText(tr("应用","Apply")),result.importPath.empty()?source.titleOfSelectedItem:nsText(result.importPath.filename().u8string()));
    auto view=[[NSView alloc] initWithFrame:NSMakeRect(0,0,354,comp?120:60)];
    auto modes=[[NSPopUpButton alloc] initWithFrame:NSMakeRect(0,view.frame.size.height-26,354,26) pullsDown:NO];
    for (auto name:{tr("继承原网格","Inherit mesh"),tr("按裁剪边界贴合","Fit to trimmed bounds"),tr("自由替换","Free"),tr("自适应网格","Adaptive mesh")})
        [modes addItemWithTitle:nsText(name)];
    constexpr int values[]={SA_INHERIT,SA_TRIMMED,SA_FREE,SA_ADAPTIVE};
    for (int i=0;i<4;++i) if (mode==values[i]) [modes selectItemAtIndex:i];
    [view addSubview:modes];
    auto sizeField=[&](CGFloat x,int pixels) {
        auto text=[NSTextField textFieldWithString:[NSString stringWithFormat:@"%d",pixels>=4?pixels:512]];
        text.frame=NSMakeRect(x,58,92,24);
        [view addSubview:text];
        return text;
    };
    NSTextField *width=nil,*height=nil;
    NSButton *reference=nil,*open=nil,*hide=nil;
    if (comp) {
        width=sizeField(0,info.origWidth);
        caption(view,NSMakeRect(100,58,20,24),@"×");
        height=sizeField(120,info.origHeight);
        caption(view,NSMakeRect(220,58,40,24),@"px");
        reference=check(view,27,nsText(tr("加入原图参考层","Include reference art")),!info.regionName.empty());
        reference.enabled=!info.regionName.empty();
        open=check(view,0,nsText(tr("创建后打开合成","Open comp")),true);
    } else hide=check(view,0,nsText(tr("隐藏所选图层","Hide selected layer in comp")),result.hideLayer);
    box.accessoryView=view;
    while ([box runModal]==NSAlertFirstButtonReturn) {
        auto parse=[](NSTextField* field,int& value) {
            auto scanner=[NSScanner scannerWithString:field.stringValue];
            return [scanner scanInt:&value] && scanner.isAtEnd && value>=4 && value<=30000;
        };
        if (comp && (!parse(width,result.width) || !parse(height,result.height))) {
            box.informativeText=nsText(tr("尺寸须在 4 至 30000 像素之间","Enter a size from 4 to 30000 px"));
            continue;
        }
        result.hideLayer=hide.state==NSControlStateValueOn;
        result.includeReference=reference.state==NSControlStateValueOn;
        result.openComp=open.state==NSControlStateValueOn;
        result.textureMode=values[modes.indexOfSelectedItem];
        return result;
    }
    return {};
}
}
