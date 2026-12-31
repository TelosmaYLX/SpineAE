#include "check.h"
#include "panel/mac/native.h"

using namespace sae;
using namespace sae::ae;
using namespace sae::ae::panel;

namespace {
void exercise(Language locale) {
    language=locale;
    auto parent=[[NSView alloc] initWithFrame:NSMakeRect(0,0,450,540)];
    std::vector<Request> sent;
    SAEConsolePanel* root=nil;
    {
        View view((__bridge void*)parent,[&](Request r){sent.push_back(std::move(r));},100);
        root=(__bridge SAEConsolePanel*)view.window();
        CHECK(root && root.superview==parent && root.panel);
        auto& ui=*root.panel;
        auto click=[&](NSButton* button,Command expected) {
            CHECK(button.enabled);
            auto before=sent.size();
            [root activate:button];
            CHECK(sent.size()==before+1 && sent.back().command==expected);
            CHECK(sent.back().compId==view.current().compId && sent.back().layer==view.current().layer);
        };
        click(ui.file,Command::importFile);
        CHECK(!ui.importFile("non-spine.txt"));
        CHECK(ui.importFile("test.Skel") && sent.back().importPath.filename()=="test.Skel");
        ConsoleState s;
        s.layer=17;s.compId=42;s.layerName=L"骨架";
        s.binding.file=fs::u8path("测试.json");
        auto rig=std::make_shared<Rig>();
        rig->bones={{"root",-1},{"手臂",0},{"forearm",1}};
        rig->points={{"tip",0}};
        rig->slots={{"剑",1,0},{"belt",0,0}};
        rig->skins={"default","冬季"};
        rig->actions={{"Idle",1},{"Run",1.5}};
        rig->ik={{"arm",0,0,{1,2}}};
        rig->events={"step"};
        s.rig=rig;
        for (auto& lane:s.lanes) {lane.frame=1./30;lane.end=5;}
        s.lanes[0].clips={{0,"Idle",-1,{1}}};
        view.update(s);
        ui.layout();
        CHECK(ui.tabs.segmentCount==6 && ui.count()==5);
        CHECK(!ui.tabs.hidden && ui.narrowTabs.hidden);
        view.picked({{"手臂"}},false);
        CHECK(view.pickedTargets().size()==1 && !view.selectedControl());
        click(ui.primary,Command::bindBone);
        CHECK(sent.back().names==std::vector<std::string>{"手臂"});
        click(ui.secondary,Command::create);
        CHECK(sent.back().targets==view.pickedTargets());
        s.binding.boneDrivers.push_back({"手臂",311,0});
        view.update(s);
        CHECK(view.selectedControl()==311 && !ui.primary.enabled);
        view.picked({{"手臂"}},true);
        CHECK(view.pickedTargets().empty());
        auto page=[&](NSInteger index) {
            ui.tabs.selectedSegment=index;
            [root activate:ui.tabs];
            ui.layout();
            CHECK(ui.tabs.selectedSegment==index);
        };
        auto select=[&](int i) {
            CHECK(ui.count()>i);
            [ui.list selectRowIndexes:[NSIndexSet indexSetWithIndex:i] byExtendingSelection:NO];
        };
        page(1);
        CHECK(view.animating() && !ui.timeline.hidden);
        select(1);
        click(ui.primary,Command::append);
        CHECK(sent.back().names.at(0)=="Run");
        click(ui.secondary,Command::insert);
        ui.activate(AddLane);
        CHECK(sent.back().command==Command::addTrack && sent.back().track==1);
        ui.layout();
        CHECK(ui.drop(NSMakePoint(100,ui.ruler+1.5*ui.laneHeight()),@"Run"));
        CHECK(sent.back().command==Command::drop && sent.back().track==1);
        CHECK_NEAR(sent.back().range.length,1.5,1e-6);
        view.syncTime(.5);
        CHECK_NEAR(view.current().lanes[0].now,.5,1e-8);
        page(2);
        select(1);
        CHECK(view.constraintPage() && view.pickedTargets().size()==2);
        click(ui.primary,Command::bindConstraints);
        CHECK(sent.back().constraints.at(0).second=="arm");
        page(3);
        view.pickSlot("剑",false);
        CHECK(view.pickedSlots().size()==1);
        click(ui.primary,Command::split);
        CHECK(sent.back().layers && sent.back().layers->before.empty());
        CHECK(sent.back().layers->after.at(0).slots.at(0)=="剑");
        view.pickSlot("剑",false);
        click(ui.secondary,Command::replaceSlotTexture);
        page(4);
        select(1);
        click(ui.primary,Command::skins);
        CHECK(sent.back().names.at(0)=="冬季");
        page(5);
        select(0);
        click(ui.primary,Command::events);
        click(ui.secondary,Command::arrangeAudio);
        CHECK(sent.back().names.at(0)=="step");
        view.setZoom(150);
        ui.layout();
        CHECK(ui.tabs.hidden && !ui.narrowTabs.hidden);
        view.update({});
        CHECK(view.pickedTargets().empty() && ui.count()==0 && !ui.primary.enabled);
        [root removeFromSuperview];
        CHECK(!view.window());
    }
    CHECK(!root.panel);
}
}

int main() {
    @autoreleasepool {
        [NSApplication sharedApplication];
        return runTest([] {exercise(Language::chinese);exercise(Language::english);});
    }
}
