#import <AppKit/AppKit.h>
#include "panel/popup.h"
#include "shared/text.h"

@interface SAEPopupChoice : NSObject
@property NSInteger selected;
@end
@implementation SAEPopupChoice
- (void)choose:(NSMenuItem*)item { self.selected=item.tag; }
@end

namespace sae::ae {
namespace {
int choice(const std::vector<std::string>& names,int current,NSString* title,bool allowAll) {
    if (names.empty()) return -1;
    auto menu=[[NSMenu alloc] initWithTitle:@"SpineAE"];
    menu.autoenablesItems=NO;
    auto target=[SAEPopupChoice new];
    target.selected=-1;
    if (title) [menu addItemWithTitle:title action:nullptr keyEquivalent:@""].enabled=NO;
    auto add=[&](NSString* label,int index) {
        auto item=[menu addItemWithTitle:label action:@selector(choose:) keyEquivalent:@""];
        item.target=target;
        item.tag=index;
        if (index==current) item.state=NSControlStateValueOn;
    };
    for (size_t i=0;i<names.size();++i) add(nsText(names[i]),int(i));
    if (allowAll) {
        [menu addItem:NSMenuItem.separatorItem];
        add(nsText(tr("导入全部","Import all")),int(names.size()));
    }
    [menu popUpMenuPositioningItem:nil atLocation:NSEvent.mouseLocation inView:nil];
    return int(target.selected);
}
}

int chooseItem(NativeWindow,const std::vector<std::string>& names,int current) {
    return choice(names,current,nil,false);
}
std::vector<std::string> panel::chooseSkeletons(NativeWindow,const std::vector<std::string>& names,bool allowAll) {
    if (names.size()<2) return names;
    auto index=choice(names,-1,nsText(tr("选择骨架","Choose skeleton")),allowAll);
    if (index<0) return {};
    if (index==int(names.size())) return names;
    return {names[index]};
}
}
