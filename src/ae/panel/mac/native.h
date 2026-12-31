#pragma once
#include "panel/view.h"
#include "shared/text.h"
#import <AppKit/AppKit.h>

// Both views are owned by View. Their non-owning callbacks are disconnected
// before AE disposes of the panel or replaces its container while docking.
@interface SAEConsolePanel : NSView <NSTableViewDataSource,NSTableViewDelegate,NSSearchFieldDelegate,NSWindowDelegate>
@property(nonatomic,assign) sae::ae::panel::AppKitPanel *panel;
- (void)activate:(NSControl*)sender;
- (void)doubleClick:(NSTableView*)sender;
@end
@interface SAEConsoleList : NSTableView
@property(nonatomic,assign) sae::ae::panel::AppKitPanel *panel;
@end
@interface SAEClipTimeline : NSView
@property(nonatomic,assign) sae::ae::panel::AppKitPanel *panel;
@end

namespace sae::ae::panel {
struct Menu {
    NSMenu* menu;
    SAEConsolePanel* target;
    explicit Menu(SAEConsolePanel* panel):menu([NSMenu new]),target(panel) {menu.autoenablesItems=NO;}
    void add(int tag,NSString* label,bool enabled=true,bool checked=false);
    void separator() { [menu addItem:NSMenuItem.separatorItem]; }
};

struct AppKitPanel {
    View& v;
    SAEConsolePanel* root=nil;
    SAEConsoleList* list=nil;
    NSScrollView* scroll=nil;
    NSSegmentedControl* tabs=nil;
    NSPopUpButton* narrowTabs=nil;
    NSSearchField* search=nil;
    NSTextField* status=nil;
    NSButton *settings=nil,*file=nil,*lock=nil,*reload=nil,*undo=nil,*redo=nil,*options=nil;
    NSButton *primary=nil,*secondary=nil,*more=nil;
    SAEClipTimeline* timeline=nil;
    NSPanel* floating=nil;
    bool syncing=false;
    explicit AppKitPanel(View& view):v(view) {}
    void mount(NSView*);
    bool importFile(const char*);
    ~AppKitPanel();
    void layout();
    void showPage(Scope);
    void selectRows(bool reveal=false);
    void selectionChanged();
    bool pressRow(NSEvent*);
    void doubleClick();
    NSString* rowTitle(int);
    int count() const { return int(v.visible.size()); }
    const Row& row(int i) const { return v.data[v.visible[i].index]; }
    void activate(int id);
    void refresh();
    NSMenu* menu(int source);
    bool key(NSEvent*,bool onTimeline);

    static constexpr int rail=54,ruler=24;
    NSPoint press{};
    NSRect marquee{};
    int width() const {return std::max(1,int(timeline.bounds.size.width)-rail-4);}
    CGFloat laneHeight() const;
    int trackAt(NSPoint) const;
    void draw();
    void mouse(NSEvent*,bool context=false);
    bool drop(NSPoint,NSString*);
    void zoom(NSEvent*);
    void floatTimeline(bool detached);
    void addClipMenu(Menu&);
    bool clipAction(int id);
    void number(Id);
};
}
