#include "check.h"
#include "fixture.h"
#include "model/params.h"
#include "model/pins.h"
#include "model/picker.h"
#include "model/update.h"
#include "model/files.h"
#include <chrono>
#include <algorithm>
#include <fstream>
using namespace sae;
using namespace sae::ae;
namespace {
struct Values : Reader {
    int main=1,next=2;
    double x=0;
    Vector3 world(Param p,double time) override {
        if (p==WorldX) return {1,0,0};
        if (p==WorldY) return {0,1,0};
        return {};
    }
    double current() const override { return .2; }
    double frameDuration() const override { return 1./30; }
    double value(Param p,double t) override {
        if (p==Rate) return 100*t*t;
        if (p==ActionId) return t<1?main:next;
        if (p==X) return x;
        return parameters[p-1].value;
    }
    std::vector<double> times(Param p) override {
        if (p==Rate || p==ActionId) return {0,1};
        return {};
    }
};
void fileManagement() {
    // A project copied from Windows must retain a searchable filename on macOS.
    Binding foreign;
    foreign.file=fs::u8path(R"(D:\demo\骨架\hero.json)");
    CHECK(Binding::decode(foreign.encode()).file.filename()=="hero.json");
    foreign.file=fs::u8path(R"(/Volumes/Demo/骨架/A\B.json)");
    CHECK(Binding::decode(foreign.encode()).file.native()==foreign.file.native());
    auto root=fs::temp_directory_path()/("sae-files-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    CHECK(fs::create_directory(root));
    struct Cleanup {
        fs::path path;
        ~Cleanup() {std::error_code ec;fs::remove_all(path,ec);}
    } cleanup{root};
    auto dir=root/L"角色";
    fs::create_directories(dir/"images");
    auto a=fixture();
    Binding b;
    b.locate(dir/"shape.json");
    std::ofstream(b.file,std::ios::binary).write(reinterpret_cast<const char*>(a.bytes.data()),a.bytes.size()-1);
    std::ofstream(dir/"shape.atlas")<<"images/shape.png\nsize: 2,1\nfilter: Nearest,Nearest\npma: false\n"
        "tile01\n  bounds: 0,0,1,1\ntile02\n  bounds: 1,0,1,1\n";
    auto image=dir/"images/shape.png";
    writePng(image,2,1,a.textures[0].rgba.data());
    b.reference={0,0,40,20};
    b.media="SpineAE/test";
    CHECK(Binding::decode(b.encode()).media==b.media);
    FilePlan broken;
    broken.add(b,{});
    broken.inspect(Command::checkFiles,{});
    CHECK(!broken.groups.at(b.file).ready);
    broken.inspect(Command::relinkFiles,dir);
    CHECK(broken.groups.at(b.file).ready && broken.groups.at(b.file).target==b.file);
    b.locate(b.file);
    CHECK(b.media.empty());
    CHECK(isSpineData(dir/"shape.atlas"));
    CHECK(!isSpineData(b.file) && !isSpineData(image));
    FilePlan plan;
    plan.add(b,b.file);plan.add(b,b.file);
    auto& g=plan.groups.at(b.file);
    CHECK(g.references.size()==2);
    plan.inspect(Command::checkFiles,{});
    CHECK(g.ready && g.target.empty() && g.status.find("3 个文件")!=std::string::npos);
    auto alternate=root/"alternate";
    fs::copy(dir,alternate,fs::copy_options::recursive);
    plan.inspect(Command::relinkFiles,root);
    CHECK(!g.ready && g.status.find("同名")!=std::string::npos);
    auto relocated=root/"replaced.png";
    fs::copy_file(image,relocated);
    fs::remove(image);
    AssetLinks links{dir/"shape.atlas",{{"images/shape.png",relocated}}};
    auto mapped=openSource(b.file,1,links);
    CHECK(mapped->rig().missing.empty() && mapped->asset().textures.at(0).path==relocated);
    auto other=openSource(b.file,2,links);
    CHECK(other!=mapped && openSource(b.file,1,links)==mapped);
    auto touch=[](const fs::path& f){ fs::last_write_time(f,fs::last_write_time(f)+std::chrono::seconds(2)); };
    touch(links.atlas);
    auto atlasChanged=openSource(b.file,1,links);
    CHECK(mapped!=atlasChanged && mapped->asset().revision!=atlasChanged->asset().revision);
    touch(relocated);
    auto textureChanged=openSource(b.file,1,links);
    CHECK(atlasChanged!=textureChanged && atlasChanged->asset().revision!=textureChanged->asset().revision);
    CHECK(!openSource(b.file,1)->rig().missing.empty());
    FilePlan outside;outside.add(b,b.file,links);
    FilePlan conflict;
    conflict.add(b,b.file,links);
    conflict.add(b,b.file,AssetLinks{links.atlas,{{"images/shape.png",image}}});
    conflict.inspect(Command::checkFiles,{});
    CHECK(!conflict.groups.at(b.file).ready);
    outside.inspect(Command::checkFiles,{});
    CHECK(outside.groups.at(b.file).ready);
    plan.inspect(Command::checkFiles,{});
    CHECK(!g.ready);
    std::ofstream(dir/"shape.atlas")<<"../replaced.png\nsize: 2,1\nfilter: Nearest,Linear\nrepeat: xy\nscale: 0.5\n"
        "tile01\n  bounds: 0,0,1,1\n  index: 0\ntile02\n  bounds: 1,0,1,1\n";
    auto shared=loadAsset(b.file);
    auto& tex=shared.textures.at(0);
    CHECK(tex.path==relocated && tex.sampling.repeat==3 && tex.sampling.scale==.5f);
    CHECK(tex.sampling.minNearest && !tex.sampling.magNearest && !tex.sampling.mip);
    CHECK(shared.regions.front().index==0 && shared.regions.back().name=="tile01_0");
    plan.inspect(Command::checkFiles,{});
    CHECK(g.ready);
    fs::create_directory(root/"shared");
    fs::rename(dir/"shape.atlas",root/"shared/shape.atlas");
    std::string json(a.bytes.begin(),a.bytes.end()-1);
    json.insert(json.find('{',json.find("\"skeleton\""))+1,"\"images\":\"../shared/\",");
    std::ofstream(b.file,std::ios::binary)<<json;
    auto fromShared=loadAsset(b.file);
    CHECK(fromShared.atlas==root/"shared/shape.atlas" && fromShared.textures.at(0).path==relocated);
    fs::remove(b.file);
    plan.inspect(Command::checkFiles,{});
    CHECK(!g.ready && g.status.find("骨架")!=std::string::npos);
    plan.inspect(Command::relinkFiles,alternate);
    CHECK(g.ready && g.target==alternate/"shape.json");
    g.references.front().durations["move"]=2;
    plan.inspect(Command::relinkFiles,alternate);
    CHECK(!g.ready);

    // Direct-disk bindings (empty media) encode/decode and work with check/collect/relink.
    Binding direct=b;
    direct.locate(alternate/"shape.json");
    CHECK(direct.media.empty());
    auto decodedDirect=Binding::decode(direct.encode());
    CHECK(decodedDirect.media.empty() && decodedDirect.file==direct.file);
    CHECK(decodedDirect.skeleton.empty() && direct.encode().find("\"skeleton\"")==std::string::npos);
    // BonePreview separates different direct-disk files even when both have empty media.
    Binding directA=direct,directB=direct;
    directA.boneDrivers.push_back({"joint",11,0});
    directB.boneDrivers.push_back({"joint",11,0});
    directB.file=dir/"other.json";
    auto holdPreview=BonePreview::begin(directA,1,"joint",{Grip::move,11,0,{0,0},{10,0}});
    CHECK(holdPreview && BonePreview::current(directA,0,0,0) && !BonePreview::current(directB,0,0,0));
    holdPreview.reset();

    // Independent selections of the same project must survive save, collect and relink.
    auto pair=fs::path(__FILE__).parent_path()/"projects"/"multi"/"pair.spine";
    auto bindRig=[&](const std::string& name) {
        AssetLinks selected;
        selected.skeleton=name;
        Binding saved;
        saved.attach(*openSource(pair,0,selected),true);
        auto restored=Binding::decode(saved.encode());
        CHECK(restored.skeleton==name);
        return restored;
    };
    auto kite=bindRig("kite"),star=bindRig("星星");
    FilePlan rigs;
    auto kiteKey=rigs.add(kite,{});
    star.media="SpineAE/shared";
    auto starKey=rigs.add(star,star.file);
    auto& kg=rigs.groups.at(kiteKey);
    auto& sg=rigs.groups.at(starKey);
    CHECK(rigs.groups.size()==2 && sg.links.skeleton==star.skeleton);
    rigs.inspect(Command::checkFiles,{});
    CHECK(kg.ready && sg.ready);
    rigs.inspect(Command::collectFiles,{});
    CHECK(kg.ready && kg.needsImport && sg.ready && sg.needsImport);
    auto moved=root/"moved";
    fs::copy(pair.parent_path(),moved,fs::copy_options::recursive);
    rigs.inspect(Command::relinkFiles,moved);
    CHECK(kg.ready && sg.ready && kg.target==moved/"pair.spine" && sg.target==kg.target);
    sg.references.front().durations["glide"]=1;
    rigs.inspect(Command::relinkFiles,moved);
    CHECK(kg.ready && !sg.ready);
    star.locate(moved/"pair.spine");
    CHECK(star.media.empty() && star.skeleton=="星星");
    kite.media=star.media="SpineAE/shared";
    kite.boneDrivers.push_back({"root",11,0});
    star.boneDrivers=kite.boneDrivers;
    holdPreview=BonePreview::begin(kite,1,"root",{Grip::move,11,0,{0,0},{10,0}});
    CHECK(holdPreview && BonePreview::current(kite,0) && !BonePreview::current(star,0));
    holdPreview.reset();
    star.attach(*mapped,false);
    CHECK(star.skeleton.empty());

    FilePlan directPlan;
    directPlan.add(direct,{});
    directPlan.inspect(Command::checkFiles,{});
    auto& dg=directPlan.groups.at(direct.file);
    CHECK(dg.ready && dg.unimported==1 && dg.status.find("未导入 AE")!=std::string::npos);
    directPlan.inspect(Command::collectFiles,{});
    CHECK(dg.ready && dg.needsImport && dg.status.find("待导入 AE")!=std::string::npos);

    AssetLinks completeLinks{alternate/"shape.atlas",{{"images/shape.png",alternate/"images/shape.png"}}};
    auto loadedAlt=loadAsset(alternate/"shape.json",completeLinks);
    CHECK(!assetNeedsLinks(loadedAlt,completeLinks));
    CHECK(assetNeedsLinks(loadedAlt,AssetLinks{alternate/"shape.atlas",{}}));

    Binding linked=direct;
    linked.media="SpineAE/linked";
    FilePlan alreadyInAE;
    alreadyInAE.add(linked,linked.file,completeLinks);
    alreadyInAE.inspect(Command::collectFiles,{});
    auto& ag=alreadyInAE.groups.at(linked.file);
    CHECK(ag.ready && !ag.needsImport && ag.status.find("已导入 AE")!=std::string::npos);

    // Mixed AE-linked and direct-disk layers for the same skeleton must not conflict.
    FilePlan mixed;
    mixed.add(linked,linked.file,completeLinks);
    mixed.add(direct,{});
    mixed.inspect(Command::checkFiles,{});
    auto& mg=mixed.groups.at(linked.file);
    CHECK(mg.ready && !mg.conflict && mg.unimported==1 && mg.status.find("部分未导入 AE")!=std::string::npos);
    mixed.inspect(Command::collectFiles,{});
    CHECK(mg.ready && mg.needsImport);

    // Missing AE footage can still be re-imported by collectFiles when the disk file exists.
    FilePlan lostMedia;
    lostMedia.add(linked,{});
    lostMedia.inspect(Command::checkFiles,{});
    CHECK(!lostMedia.groups.at(linked.file).ready);
    lostMedia.inspect(Command::collectFiles,{});
    CHECK(lostMedia.groups.at(linked.file).ready && lostMedia.groups.at(linked.file).needsImport);

    // Missing disk file is reported as an issue by collectFiles; missing texture still allows import.
    fs::remove(alternate/"images/shape.png");
    FilePlan partial;
    partial.add(direct,{});
    partial.inspect(Command::collectFiles,{});
    CHECK(partial.groups.at(direct.file).ready && partial.groups.at(direct.file).needsImport &&
          partial.groups.at(direct.file).status.find("缺少")!=std::string::npos);
    fs::remove(alternate/"shape.json");
    partial.inspect(Command::collectFiles,{});
    CHECK(!partial.groups.at(direct.file).ready && !partial.groups.at(direct.file).needsImport);
}
void updates() {
    Binding b;
    b.durations={{"run",1},{"walk",.5},{"unused",5}};
    b.actions={"run","walk","unused"};
    Lanes lanes;
    auto& lane=lanes[0];
    lane.end=12;lane.frame=1./30;lane.uniform=true;
    lane.clips={{0,"run",0,{2,1,3}},{1.8,"walk",.2,{.5},true},{3.5,"run",-1,{1},true}};
    lanes[1]=lane;
    lanes[1].clips={{.2,"walk",.1,{.5},true}};
    Rig rig;
    rig.actions={{"walk",.5},{"run",1},{"attack",.7}};
    AssetUpdate compatible(b,lanes,rig);
    CHECK(compatible.rows.empty() && compatible.added==1);
    rig.actions={{"stride",.5},{"run",1.5}};
    b.links={{{"hand"},14},{{"tip","slot"},15}};
    b.skins={"red"};b.parts={{{"old"}}};
    rig.bones={{"wrist"}};rig.slots={{"body"}};
    rig.points={{"tip",0}};rig.skins={"blue"};
    AssetUpdate plan(b,lanes,rig);
    CHECK(plan.rows.size()==6 && plan.pins==2);
    Binding next=b;
    next.durations={{"stride",.5},{"run",1.5}};
    expectError([&]{plan.apply(b,next,lanes);},"插槽");
    for (auto& row:plan.rows) if (row.kind==Change::split) row.choice=0;
    auto hold=lanes;
    auto preserved=next;
    plan.apply(b,preserved,hold);
    CHECK(preserved.parts[0].slots[0]=="body" && preserved.links[0].target.name=="hand");
    {
        auto layers=b;
        layers.parts={{{"old"},false,37,"body"},{{"pin","lost"},true,38,"props"}};
        auto changed=rig;
        changed.slots={{"body"},{"pin"},{"new"}};
        AssetUpdate fix(layers,{},changed);
        Lanes empty;
        auto saved=layers;
        for (auto& row:fix.rows) if (row.kind==Change::split || row.kind==Change::fixed) row.choice=0;
        expectError([&]{fix.apply(layers,saved,empty);},"重复");
        saved=layers;
        fix.rows.back().choice=2;
        fix.apply(layers,saved,empty);
        CHECK(saved.parts[0].slots[0]=="body" && saved.parts[1].slots[1]=="new");
        CHECK(saved.parts[1].layer==38 && saved.parts[1].name=="props");
        auto o=Values{}.options(0,saved,changed);
        CHECK(o.band==0 && o.cuts.size()==1 && o.fixed.size()==2 && !o.extract);
        saved.output=2;
        o=Values{}.options(0,saved,changed);
        CHECK(o.band==0 && o.extract && o.cuts.empty() && o.fixed.size()==2);
    }
    CHECK(preserved.range(0,3.5).length==1 && preserved.range(1,.2).length==.5);
    CHECK(hold[0].clips[1].name=="walk" && !hold[0].clips[1].natural);
    for (auto& row:plan.rows) if (row.kind!=Change::duration) row.choice=0;
    plan.cycles=true;
    auto limited=lanes;
    limited[0].end=4.5;
    auto rejected=next;
    expectError([&]{plan.apply(b,rejected,limited);},"图层范围");
    limited=lanes;limited[0].uniform=false;
    rejected=next;
    expectError([&]{plan.apply(b,rejected,limited);},"保持时间");
    plan.apply(b,next,lanes);
    CHECK(next.range(0,0).length==3 && next.range(0,0).loop==1 && next.range(0,0).flip==3);
    CHECK(next.transition(0,2.8)==.2 && next.transition(0,1.8)<0);
    CHECK(lane.clips[1].name=="stride" && lanes[1].clips[0].name=="stride");
    CHECK_NEAR(lane.clips[1].at,2.8,1e-6);
    CHECK_NEAR(lane.clips[2].at,4.5,1e-6);
    CHECK_NEAR(next.range(0,4.5).length,1.5,1e-6);
    CHECK(next.links[0].layer==14 && next.links[0].target.name=="wrist");
    CHECK(next.links[1].layer==15 && next.links[1].target.slot=="body");
    CHECK(next.skins==rig.skins);
    Playback playback;
    playback.allowMissing=true;
    playback.skins={"red"};
    playback.tracks[0].actions={{0,"run"},{1,"missing",.5},{2,"stride",.5}};
    playback.tracks[1].actions={{0,"run"}};
    Timeline tl(rig,playback);
    std::vector<SaKey> keys;
    tl.resolve(1.2,1,keys);
    CHECK(keys.size()==1 && keys[0].track==1 && tl.skins().empty());
    tl.resolve(2.1,2,keys);
    CHECK(keys.size()==2 && keys.front().animation==0 && keys.front().mix==0);
}

void schema() {
    int i=1,depth=0,view=1;
    for (auto& spec:parameters) {
        if (auto index=viewIndex(spec.param)) CHECK(index==view++);
        CHECK(spec.param==i++);
        if (spec.kind==Kind::group) ++depth;
        if (spec.kind==Kind::end) --depth;
        CHECK(depth>=0);
        for (std::string_view text:{spec.label.en,spec.options.en})
            CHECK(std::all_of(text.begin(),text.end(),[](unsigned char c){return c>=32 && c<127 && c!='?';}));
        CHECK(strlen(spec.label.en)<32);
        CHECK(bool(*spec.label.zh)==bool(*spec.label.en));
        CHECK(bool(*spec.options.zh)==bool(*spec.options.en));
        if (spec.kind==Kind::popup) for (auto option:{spec.options.zh,spec.options.en}) {
            auto s=std::string(option);
            CHECK(spec.hi==std::count(s.begin(),s.end(),'|')+1);
        }
    }
    CHECK(i==Count && !depth && Binding{}.encode()=="{}");
    CHECK(viewIndex(Data)==Data && viewIndex(Count)==view);
    CHECK(viewIndex(LinkSummary) && viewIndex(LinkKeys) && viewIndex(LinkFirstKey));
    CHECK(viewIndex(WorldCenter) && viewIndex(WorldX) && viewIndex(WorldY));
    CHECK(viewIndex(bonePosParam(0)) && viewIndex(LinkDriverKeys1));
    CHECK(!viewIndex(bonePosParam(boneDriverSlots-1)) && !viewIndex(boneLayerParam(0)));
    CHECK(parameters[LinkFirstKey-1].lo==-keyEnd && parameters[LinkFirstKey-1].hi==keyEnd);
    std::array<bool,Count> timed{},linked{};
    for (auto& group:keyChannels) for (auto p:group) if (p) {
        CHECK(!timed[p] && parameters[p-1].animated);
        timed[p]=true;
    }
    for (auto& group:linkGroups) for (auto p:group.values) if (p) {
        CHECK(!linked[p] && parameters[group.output-1].kind==Kind::point3D);
        auto field=linkFields[p];
        CHECK(field.output==group.output && group.values[field.axis]==p);
        CHECK(viewIndex(field.output) && linkBit(field.output)<linkKeysBit);
        linked[p]=true;
    }
    for (auto p:linkSwitches) {
        auto field=linkFields[p];
        auto& s=parameters[p-1];
        CHECK(!linked[p] && field.output==LinkSwitches && field.axis<3 && viewIndex(field.output));
        CHECK((s.kind==Kind::check || s.kind==Kind::popup) && s.hi-s.lo<=3);
        CHECK(field.shift+2<=2*switchesPerAxis);
        linked[p]=true;
    }
    for (auto& s:parameters) {
        auto p=s.param;
        if (p>=GuideGroup) break;
        if (s.kind!=Kind::number && s.kind!=Kind::angle && s.kind!=Kind::action && s.kind!=Kind::check && s.kind!=Kind::popup) continue;
        CHECK(linked[p]!=isDriverControl(p));
        CHECK(timed[p]==(s.animated && (s.kind==Kind::action || (p<PositionGroup) || isDriverCurve(p))));
    }
    CHECK(parameters[Rotation-1].kind==Kind::angle && parameters[Rotation-1].animated &&
          std::string(parameters[Rotation-1].label.zh)=="旋转" && std::string(parameters[Rotation-1].label.en)=="Rotation");
    CHECK(std::string(parameters[Physics-1].label.zh)=="物理模拟");
    CHECK(std::string(parameters[MotionGroup-1].label.zh)=="图层运动影响模拟");
    CHECK(Physics<MotionGroup && MotionGroup+1==MotionEnabled && MotionEnabled+1==MoveInfluence &&
          TurnInfluence+1==MotionEnd && MotionEnd<Wind);
    CHECK(std::string(parameters[MotionEnabled-1].label.zh)=="启用影响");
    CHECK(timed[MotionEnabled] && linkFields[MotionEnabled].output==LinkSwitches);
    CHECK(Warmup==Gravity+1 && PhysicsEnd==Warmup+1 && !parameters[Warmup-1].animated);
    CHECK(std::string(parameters[Warmup-1].label.zh)=="预热次数");
    CHECK(parameters[Warmup-1].value==0 && parameters[Warmup-1].lo==0 &&
          parameters[Warmup-1].hi==maxWarmupCycles && linkFields[Warmup].output==LinkMotion);
    for (auto p:{MoveInfluence,TurnInfluence}) {
        CHECK(timed[p] && linkFields[p].output==LinkMotion);
        CHECK(parameters[p-1].value==100 && parameters[p-1].lo==0 && parameters[p-1].hi==100);
    }
    CHECK(RenderGroup==ControlEnd+1 && TextureGroup==LinkSummary+1 && TextureSlot0==TextureGroup+1 &&
          textureSlotGroup(textureReplaceSlots-1)+textureSlotStride==TextureEnd && TextureEnd+1==Count);
    CHECK(textureReplaceSlots==8 && std::string(parameters[TextureGroup-1].label.zh)=="贴图替换");
    for (size_t s=0;s<textureReplaceSlots;++s) {
        auto gp=textureSlotGroup(s), lp=textureLayerParam(s), mp=textureModeParam(s);
        CHECK(parameters[gp-1].kind==Kind::group && parameters[textureParam(s,TextureSlotEnd0)-1].kind==Kind::end);
        CHECK(!isTextureControl(gp) && !isTextureTransform(gp));
        CHECK(isTextureControl(lp) && isTextureLayer(lp) && !isTextureMode(lp) && !isTextureTransform(lp));
        CHECK(isTextureControl(mp) && isTextureMode(mp) && !isTextureLayer(mp) && !isTextureTransform(mp));
        CHECK(parameters[lp-1].kind==Kind::layer && parameters[mp-1].kind==Kind::popup && !parameters[mp-1].animated);
        CHECK(!viewIndex(gp) && bool(viewIndex(lp))==(s<2) && bool(viewIndex(mp))==(s<2));
        for (auto p:textureTransforms(s)) {
            CHECK(isTextureTransform(p) && !isTextureControl(p));
            CHECK(bool(viewIndex(p))==(s<2));
            CHECK(parameters[p-1].animated && parameters[p-1].kind==(p==textureParam(s,TextureRotation0)?Kind::angle:Kind::number));
        }
        CHECK(!linked[lp] && !linked[mp] && !timed[lp] && !timed[mp]);
    }
    CHECK(boneDriverSlots==32 && driverSlots==12 && std::size(trackParams)==6);
    CHECK(std::string(parameters[Loop-1].label.zh)=="循环");
    CHECK(std::string(parameters[ActionId-1].label.zh)=="动画切换");
    CHECK(std::string(parameters[ActionButton-1].label.zh)=="动画");
    CHECK(std::string(parameters[FileButton-1].options.zh)=="导入 / 替换");
    CHECK(std::string(parameters[FileButton-1].options.en)=="Import / Replace");
    for (auto& track:trackParams) {
        auto& caption=parameters[track.button-1].options;
        CHECK(std::string(caption.zh)=="选择动画" && std::string(caption.en)=="Choose Animation");
    }
    CHECK(std::string(parameters[ControlGroup-1].label.zh)=="骨骼与约束");
    CHECK(std::string(parameters[BoneGroup-1].label.zh)=="骨骼");
    CHECK(std::string(parameters[IkGroup-1].label.zh)=="IK 约束");
    CHECK(std::string(parameters[SliderGroup-1].label.zh)=="滑块约束");
    CHECK(std::string(parameters[PathGroup-1].label.zh)=="路径约束");
    CHECK(std::string(parameters[TransformGroup-1].label.zh)=="变换约束");
    CHECK(std::string(parameters[PositionGroup-1].label.zh)=="变换");
    CHECK(Premultiply+1==RenderEnd && linkSwitches[std::size(linkSwitches)-1]==Premultiply);
    for (int i=ControlGroup;i<=ControlEnd;++i) {
        auto kind=parameters[i-1].kind;
        CHECK(isDriverControl(Param(i))==(kind!=Kind::group && kind!=Kind::end));
        if (kind==Kind::group || kind==Kind::end) CHECK(!timed[i] && !viewIndex(Param(i)));
    }
    {
        Binding b;
        b.boneDrivers={{"arm",1,31}};
        b.ikDrivers={{"target",2,11}};
        b.sliderDrivers={{"smile",5}};
        b.pathDrivers={{"Star",0},{"Ghost_R_Leg_line",7}};
        b.transformDrivers={{"lock",2}};
        std::map<std::string,std::vector<std::string>> groups;
        visitDriverGroups(b,[&](const DriverLayout& layout,int slot,const auto& name) {
            auto group=layout.group(slot),end=layout.end(slot);
            CHECK(parameters[group-1].kind==Kind::group && parameters[end-1].kind==Kind::end);
            for (int p=group+1;p<end;++p) {
                CHECK(isDriverControl(Param(p)));
                groups[name].push_back(parameters[p-1].label.zh);
            }
        });
        CHECK(groups.size()==6);
        CHECK(groups.at("Star")==std::vector<std::string>({"权重 (%)","权重模式","位置偏移","间距偏移","蒙版"}));
        CHECK(groups.at("Ghost_R_Leg_line")==groups.at("Star"));
        CHECK(groups.at("lock")==std::vector<std::string>({"权重 (%)","权重模式"}));
        CHECK(groups.at("arm")==std::vector<std::string>({"权重 (%)","控制模式"}));
        CHECK(groups.at("target")==groups.at("arm"));
        CHECK(groups.at("smile")==std::vector<std::string>({"进度 (%)","权重 (%)","控制模式"}));
    }
    for (size_t i=1;i<std::size(trackParams);++i) {
        auto& t=trackParams[i];
        CHECK(std::string(parameters[t.group-1].label.zh)=="轨道 "+std::to_string(i));
        CHECK(std::string(parameters[t.button-1].label.zh)==parameters[ActionButton-1].label.zh);
        CHECK(std::string(parameters[t.button-1].options.zh)==parameters[ActionButton-1].options.zh);
        CHECK(std::string(parameters[t.loop-1].label.zh)=="动画循环");
        CHECK(std::string(parameters[t.blend-1].options.zh)=="覆盖|叠加");
    }
    for (size_t i=0;i<constraintSlots;++i) {
        CHECK(parameters[pathMaskParam(i)-1].kind==Kind::mask);
        for (auto mode:{pathWeightModeParam(i),transformWeightModeParam(i)}) {
            auto& spec=parameters[mode-1];
            CHECK(spec.kind==Kind::popup && spec.value==1 && spec.hi==2 && spec.animated);
            CHECK(std::string(spec.options.zh)=="相对|绝对" && std::string(spec.options.en)=="Relative|Absolute");
        }
        CHECK(parameters[pathMixParam(i)-1].value==100 && parameters[transformMixParam(i)-1].value==100);
    }
    for (size_t slot=0;slot<driverSlots;++slot) {
        auto mix=ikMixParam(slot),mode=ikModeParam(slot);
        CHECK(mix>ControlGroup && mode<ControlEnd && int(mix)+1==int(mode));
        CHECK(isDriverControl(mix) && isDriverControl(mode) && isDriverCurve(mode));
        CHECK(parameters[mix-1].kind==Kind::number && parameters[mode-1].kind==Kind::popup);
        CHECK(parameters[mode-1].value==SA_BONE_ADDITIVE && parameters[mode-1].hi==SA_BONE_TAKEOVER);
        CHECK(std::string(parameters[mode-1].options.zh)=="叠加|接管");
    }
    for (size_t slot=0;slot<boneDriverSlots;++slot) {
        auto mix=boneMixParam(slot),mode=boneModeParam(slot);
        CHECK(isDriverControl(mix) && isDriverControl(mode) && isDriverCurve(mode));
        CHECK(parameters[mix-1].kind==Kind::number && parameters[mode-1].kind==Kind::popup);
        CHECK(parameters[mode-1].value==1 && parameters[mode-1].hi==2);
        CHECK(std::string(parameters[mode-1].options.zh)=="叠加|接管");
        for (auto p:{bonePosParam(slot),boneXParam(slot),boneYParam(slot)})
            CHECK(!isDriverControl(p) && parameters[p-1].kind==Kind::point3D);
    }
    CHECK(ConsoleButton==1 && MasterButton==2 && FileButton==3 && Data==4);
    CHECK(viewIndex(ConsoleButton)==ConsoleButton && viewIndex(MasterButton)==MasterButton && viewIndex(Data)==Data);
    CHECK(parameters[MasterButton-1].kind==Kind::button && !parameters[MasterButton-1].animated &&
          std::string(parameters[MasterButton-1].options.zh)=="定位主图层");
    CHECK(TrackGroup<T1Group && T1Group<T1Enabled && T1Blend<T1End && T1End<T2Group &&
          T2Group<T2Enabled && T2Blend<T2End && T2End<TrackEnd);
    for (auto group:{T1Group,T2Group,GuideGroup}) CHECK(parameters[group-1].kind==Kind::group);
    CHECK(std::string(parameters[GuideGroup-1].label.zh)=="视图");
    unsigned flags=0;
    for (auto item:guideParams) {
        auto& spec=parameters[item.param-1];
        CHECK(guideControl(item.param) && spec.kind==Kind::check && !spec.animated && spec.value==(item.param==ShowBones?1.0:0.0));
        CHECK(!(flags&item.flag));
        flags|=item.flag;
    }
    CHECK(flags==allGuides);
    for (auto& track:trackParams) {
        CHECK(parameters[track.loop-1].value==1);
        CHECK(parameters[track.id-1].kind==Kind::action);
        CHECK(parameters[track.button-1].kind==Kind::button);
    }
    expectError([]{Binding::decode(R"({"schema":4})");},"版本");
    {
        Binding b;
        b.file="hero.json"; b.media="SpineAE/test"; b.refRegion="eye_L";
        b.textureReplaces={{"eye_L",12,0},{"screen",34,2}};
        auto round=Binding::decode(b.encode());
        CHECK(round.refRegion=="eye_L" && round.textureReplaces==b.textureReplaces);
        CHECK(driverSlot(round,Node::slot,"screen")==2 && driverSlot(round,Node::slot,"missing")==-1);
        Rig rig;
        rig.slots={{"face",0},{"eye_R",0}};
        Lanes lanes{};
        AssetUpdate u(round,lanes,rig);
        int texConflicts=0;
        for (auto& row:u.rows) if (row.kind==Change::texture) {
            ++texConflicts;
            row.choice=row.old.name=="eye_L"?1:-1;
        }
        CHECK(texConflicts==2 && u.options.at(Change::texture).size()==2);
        auto next=round;
        u.apply(round,next,lanes);
        CHECK(next.textureReplaces.size()==1 && next.textureReplaces[0].slotName=="eye_R" && next.textureReplaces[0].slot==0);
    }
}
void arrangementEdits() {
    Lanes lanes;
    for (auto& lane:lanes) { lane.end=12;lane.frame=1./30; }
    lanes[0].clips={{0,"a",.2,{1,1,1}},{1,"b",.4,{2,0,2}},{3,"c",0,{1,0}}};
    lanes[1].enabled=false;
    {
        auto multi=lanes;
        multi[1].clips={{.5,"x",.25,{1,1}}};
        Request batch{Command::moveSwitch,1};
        batch.group={{0,0},{0,1},{1,0}};
        batch.at=1;
        auto shift=planEdit(multi,batch);
        CHECK(shift.error.empty() && shift.changes.size()==2 && shift.selection.size()==3);
        CHECK(shift.lane(0)->after[1].at==2 && shift.lane(0)->after[1].range.flip==2);
        CHECK(shift.lane(1)->after[0].at==1.5 && shift.lane(1)->after[0].mix==.25);
        batch.at=2;
        CHECK(!planEdit(multi,batch).error.empty());
        batch.at=.25;batch.copy=true;
        auto copy=planEdit(multi,batch);
        CHECK(copy.lane(0)->after.size()==5 && copy.lane(1)->after.size()==2 && copy.selection.size()==3);
        batch.copy=false;batch.command=Command::removeSwitch;
        auto erase=planEdit(multi,batch);
        CHECK(erase.lane(0)->after.size()==1 && erase.lane(1)->after.empty());
    }
    Request move{Command::moveSwitch,1,{},{},{"a"},3,0};
    move.reorder=1;
    auto swap=planEdit(lanes,move);
    CHECK(swap.error.empty() && swap.selected==1);
    auto result=swap.lane(0)->after;
    CHECK(result[0].name=="b" && result[0].at==0 && result[0].mix==.4 && result[0].range.flip==2);
    CHECK(result[1].name=="a" && result[1].at==2 && result[1].range.loop==1 && result[2]==lanes[0].clips[2]);
    move.reorder=2;
    auto last=planEdit(lanes,move);
    result=last.lane(0)->after;
    CHECK(result[0].name=="b" && result[1].name=="c" && result[1].at==2 && result[2].at==3);
    lanes[0].clips=result;
    move.from=3;move.reorder=0;
    lanes[0].clips=planEdit(lanes,move).lane(0)->after;
    CHECK(lanes[0].clips==swap.lane(0)->before);
    move.from=0;move.reorder=-1;move.at=6;
    auto free=planEdit(lanes,move);
    CHECK(free.selected==2 && free.lane(0)->after.front().at==1 && free.lane(0)->after.back().at==6);
    move.at=1;
    CHECK(!planEdit(lanes,move).error.empty());
    move.destination=1;
    auto cross=planEdit(lanes,move);
    CHECK(cross.lane(1)->fresh);
    lanes[1].clips={{0,"muted"}};
    CHECK(!planEdit(lanes,move).error.empty());
    lanes[1].clips.clear();
    CHECK(cross.changes.size()==2 && cross.lane(1)->after.size()==1 && cross.lane(0)->after.size()==2);
    CHECK(cross.lane(1)->after[0].range.flip==1 && cross.lane(1)->after[0].mix==.2);
    move.copy=true;
    CHECK(!planEdit(lanes,move).lane(0));
    auto replace=planEdit(lanes,{Command::replaceClip,1,{},{},{"b","c"},1});
    CHECK(replace.lane(0)->after[1].name=="c" && replace.lane(0)->after[1].range==lanes[0].clips[1].range);
    auto del=planEdit(lanes,{Command::removeSwitch,1,{},{},{"a"},0});
    CHECK(del.lane(0)->after.front().at==1);
    {
        Request trimIn{Command::trimIn,1,{},{},{"b"},1.5,1,0,-1,0,{1.5,0,2,.5,1.,0}};
        auto trimmed=planEdit(lanes,trimIn);
        CHECK(trimmed.error.empty() && trimmed.selected==1);
        auto& clip=trimmed.lane(0)->after[1];
        CHECK_NEAR(clip.at,1.5,1e-6); CHECK_NEAR(clip.range.length,1.5,1e-6); CHECK_NEAR(clip.range.in,.5,1e-6);
        trimIn.at=3; // collides with "c" at 3
        CHECK(!planEdit(lanes,trimIn).error.empty());
    }
}

void worldMotion() {
    struct Moving : Values {
        Vector3 center{20,8,0},u{2,0,0},v{0,2,0};
        double scale=100,move=100,turn=100,rotation=0;
        bool flip=false,keyed=false,enabled=true;
        double enableAt=0;
        Vector3 world(Param p,double t) override {
            if (!t) return Values::world(p,t);
            return p==WorldCenter?center:p==WorldX?u:v;
        }
        std::vector<double> times(Param p) override {
            if (p==Rotation && rotation) return {0,1};
            if (p==MotionEnabled && enableAt) return {0,enableAt};
            if (keyed && (p==MoveInfluence || p==TurnInfluence)) return {0,1};
            return Values::times(p);
        }
        double value(Param p,double t) override {
            if (p==Scale) return scale;
            if (p==MotionEnabled) return enabled && t>=enableAt;
            if (p==MoveInfluence) return keyed?move*t:move;
            if (p==TurnInfluence) return keyed?turn*t*t:turn;
            if (p==Align) return 2;
            if (p==Rotation) return rotation*t;
            return Values::value(p,t);
        }
    } reader;
    auto source=std::make_shared<Source>(fixture());
    auto sample=[&] {
        Playback p;
        if (reader.flip) p.tracks[0].actions={{0,source->rig().actions.at(0).name,-1,{0,-1,1}}};
        reader.enableMotion(p,{-10,-7,30,22},123);
        Timeline timeline(source->rig(),p);
        CHECK(p.motionRevision==123 && p.motion);
        return p.motion(timeline,0,1);
    };
    reader.scale=200;
    auto m=sample();
    CHECK_NEAR(m.x,5,.001);CHECK_NEAR(m.y,-2,.001);
    CHECK_NEAR(m.pivot_x,10,.001);CHECK_NEAR(m.pivot_y,7.5,.001);
    // Origin Bottom aligns Spine origin (root ground line) to the composition bottom center,
    // including placement, scaling pivot, path mask projection, and world-space controllers.
    {
        CHECK(std::string_view(parameters[Align-1].options.zh)=="原点居中|画面居中|原点置底");
        CHECK(std::string_view(parameters[Align-1].options.en)=="Origin Center|Bounds Center|Origin Bottom");
        struct Bottom : Values {
            int h=1080;
            double scale=100;
            Vector3 target{960,1080,0};
            int layerHeight() const override { return h; }
            Vector3 world(Param p,double) override {
                if (p==WorldCenter) return {960,540,0};
                if (p==WorldX) return {1,0,0};
                if (p==WorldY) return {0,1,0};
                if (p==IkPos0) return target;
                return {};
            }
            CubicPath mask(Param,double) override {
                // Layer pixel (960, 1080) relative to layer center (960, 540) is (0, +540).
                return {{0,540, 0,540, 0,440, 0,440},false};
            }
            double value(Param p,double t) override {
                if (p==Align) return 3; // bottomCenter
                if (p==Scale) return scale;
                if (p==IkMix0) return 100;
                if (p==IkMode0) return SA_BONE_TAKEOVER;
                if (p==PathMask0) return 1;
                if (p==PathMix0) return 100;
                return Values::value(p,t);
            }
        } bottom;
        Bounds ref{-40,-10,80,300};
        Timeline tl(source->rig(),{});
        auto m1=bottom.placement(0,1920,1080,tl).matrix(ref);
        auto root1=m1.map(0,0),head1=m1.map(0,100);
        CHECK_NEAR(root1.x,960,.001); CHECK_NEAR(root1.y,1080,.001);
        CHECK_NEAR(head1.x,960,.001); CHECK_NEAR(head1.y,980,.001);
        bottom.scale=200;
        auto m2=bottom.placement(0,1920,1080,tl).matrix(ref);
        auto root2=m2.map(0,0),head2=m2.map(0,100);
        CHECK_NEAR(root2.x,960,.001); CHECK_NEAR(root2.y,1080,.001);
        CHECK_NEAR(head2.x,960,.001); CHECK_NEAR(head2.y,880,.001);
        bottom.scale=100;
        Binding bb;
        bb.reference=ref;
        bb.ikDrivers={{"ik",1,0}};
        bb.pathDrivers={{"path",0}};
        auto pb=bottom.playback(bb);
        bottom.enableControls(pb,bb,ref,1);
        auto ikAt=pb.iks.at(0).target(tl,0,SA_BONE_TAKEOVER);
        CHECK_NEAR(ikAt.first,0,.001); CHECK_NEAR(ikAt.second,0,.001);
        bottom.target={960,980,0};
        ikAt=pb.iks.at(0).target(tl,0,SA_BONE_TAKEOVER);
        CHECK_NEAR(ikAt.first,0,.001); CHECK_NEAR(ikAt.second,100,.001);
        auto maskPath=pb.constraints.at(0).mask(tl,0);
        CHECK(maskPath.vertices.size()==8);
        CHECK_NEAR(maskPath.vertices[0],0,.001); CHECK_NEAR(maskPath.vertices[1],0,.001);
        CHECK_NEAR(maskPath.vertices[6],0,.001); CHECK_NEAR(maskPath.vertices[7],100,.001);
        bb.file="path.json";
        bb.pathDrivers={{"path",0,1,{{.2,.4},{.6,.8}}}};
        auto baked=Binding::decode(bb.encode());
        CHECK(baked.pathDrivers==bb.pathDrivers);
        auto active=[&](double t) {
            return !bottom.playback(baked).constraints.at(0).mask(tl,t).vertices.empty();
        };
        CHECK(!active(0) && active(.2) && !active(.4) && active(.7) && !active(.8));
        baked.pathDrivers[0].maskRanges={{.8,.2}};
        CHECK(active(.8) && active(.5) && !active(.2));
        baked.pathDrivers[0].bakedMask=2;
        CHECK(active(0)); // A manually selected replacement is not limited to the old work area.
    }
    // A parent rotates around an offset origin. Account for the child's
    // offset exactly once, then resolve travel along the new axes.
    reader.scale=100;reader.x=10;
    reader.center={0,0,0};reader.u={0,1,0};reader.v={-1,0,0};
    m=sample();
    CHECK_NEAR(m.x,10,.001);CHECK_NEAR(m.y,-10,.001);CHECK_NEAR(m.degrees,-90,.001);
    // Both influences start at zero. Sample two different curves on the same playback.
    {
        reader.keyed=true;
        Playback p;
        reader.enableMotion(p,{},123);
        Timeline tl(source->rig(),p);
        CHECK(p.motion && p.motionRevision==123);
        auto mid=p.motion(tl,0,.5);
        CHECK_NEAR(mid.x,5,.001);CHECK_NEAR(mid.y,-5,.001);CHECK_NEAR(mid.degrees,-22.5,.001);
        auto end=p.motion(tl,0,1);
        CHECK_NEAR(end.x,10,.001);CHECK_NEAR(end.degrees,-90,.001);
        auto signature=reader.signature({},tl);
        reader.enabled=false;
        Playback muted;
        reader.enableMotion(muted,{},123);
        CHECK(muted.physics && !muted.motion && !muted.motionRevision);
        CHECK(reader.signature({},tl)!=signature);
        reader.enabled=true;
        reader.enableAt=.75;
        Playback switched;
        reader.enableMotion(switched,{},123);
        auto silent=switched.motion(tl,0,.5);
        CHECK(!silent.x && !silent.y && !silent.degrees);
        auto resumed=switched.motion(tl,0,.75);
        CHECK_NEAR(resumed.x,7.5,.001);CHECK_NEAR(resumed.degrees,-50.625,.001);
        reader.enableAt=0;
        CHECK(reader.signature({},tl)==signature);
        reader.keyed=false;
        CHECK(reader.signature({},tl)!=signature);
    }
    reader.flip=true;reader.move=50;reader.turn=25;
    m=sample();
    CHECK_NEAR(m.x,-5,.001);CHECK_NEAR(m.y,-5,.001);CHECK_NEAR(m.degrees,22.5,.001);
    reader.u={1,0,0};reader.v={0,1,0};reader.x=0;reader.flip=false;
    reader.rotation=90;reader.turn=100;
    CHECK_NEAR(reader.curve(Rotation).value(.5),45,1e-5);
    CHECK_NEAR(sample().degrees,-90,.001);
    reader.rotation=0;reader.u={1,0,0};reader.v={1,0,1};reader.center={9,0,4};
    reader.move=100;
    m=sample();
    CHECK_NEAR(m.x,5,.001);CHECK_NEAR(m.y,-4,.001);
    reader.v=reader.u;
    m=sample();
    CHECK(!m.x && !m.y && !m.degrees);
    reader.move=reader.turn=0;
    Playback off;
    reader.enableMotion(off,{},123);
    CHECK(!off.motion && !off.motionRevision);

    // Verify AE world-to-skeleton IK target projection across scale, flip, additive/takeover modes, and missing-null sentinel.
    struct Driven : Values {
        int ikMode=SA_BONE_ADDITIVE;
        Vector3 target{1070,500,0};
        Vector3 world(Param p,double t) override {
            if (p==WorldCenter) return {960,540,0};
            if (p==WorldX) return {1,0,0};
            if (p==WorldY) return {0,1,0};
            if (p==IkPos0) return target;
            return Values::world(p,t);
        }
        double value(Param p,double t) override {
            if (p==X) return 10;
            if (p==Y) return 20;
            if (p==Scale) return 200;
            if (p==Align) return 1; // origin
            if (p==IkMix0) return 75;
            if (p==IkMode0) return ikMode;
            if (p==Wind) return 4;
            if (p==Gravity) return -2;
            if (p==Slider0) return 50;
            if (p==SliderMix0) return 40;
            return Values::value(p,t);
        }
    } driven;
    Binding db;
    // Additive mode is default: neutral null at bind ref (50, 30) is omitted so original animation is untouched.
    db.ikDrivers={{"arm_ik",55,0,50.f,30.f}};
    db.sliderDrivers={{"mouth",0}};
    auto pb=driven.playback(db);
    CHECK_NEAR(pb.wind.value(0),4,1e-6);
    CHECK_NEAR(pb.gravity.value(0),-2,1e-6);
    CHECK(pb.sliders.size()==1 && pb.sliders[0].name=="mouth");
    CHECK_NEAR(pb.sliders[0].value.value(0),.5,1e-6);
    driven.enableControls(pb,db,{-10,-7,30,22},777);
    CHECK(pb.controlRevision==777 && pb.iks.size()==1);
    Rig dummyRig=source->rig();
    dummyRig.ik={{"arm_ik",0,0}};
    dummyRig.slider={{"mouth",2.f,0}};
    Timeline addTl(dummyRig,pb);
    std::vector<SaIkTarget> ikOut; std::vector<SaSlider> slOut; std::vector<SaBoneControl> boneOut; SaForces fOut{};
    addTl.controlsAt(0,ikOut,slOut,fOut,boneOut);
    CHECK(ikOut.empty());
    CHECK(slOut.size()==1 && slOut[0].additive); CHECK_NEAR(slOut[0].time,1.,1e-5);
    CHECK_NEAR(slOut[0].mix,.4,1e-5);
    driven.target={1070+1e-5,500,0};
    addTl.controlsAt(0,ikOut,slOut,fOut,boneOut);
    CHECK(ikOut.empty());
    // Move null +20 AE px (+10 Spine X at 200% scale), -10 AE px (+5 Spine Y): additive emits world delta (10, 5).
    driven.target={1090,490,0};
    addTl.controlsAt(0,ikOut,slOut,fOut,boneOut);
    CHECK(ikOut.size()==1 && ikOut[0].mode==SA_BONE_ADDITIVE);
    CHECK_NEAR(ikOut[0].x,10.,1e-3); CHECK_NEAR(ikOut[0].y,5.,1e-3); CHECK_NEAR(ikOut[0].mix,.75,1e-5);
    // Switching IkMode0 to takeover emits absolute world target (60, 35).
    driven.ikMode=SA_BONE_TAKEOVER;
    auto pbTake=driven.playback(db);
    driven.enableControls(pbTake,db,{-10,-7,30,22},779);
    Timeline takeTl(dummyRig,pbTake);
    takeTl.controlsAt(0,ikOut,slOut,fOut,boneOut);
    CHECK(ikOut.size()==1 && ikOut[0].mode==SA_BONE_TAKEOVER);
    CHECK_NEAR(ikOut[0].x,60.,1e-3); CHECK_NEAR(ikOut[0].y,35.,1e-3); CHECK_NEAR(ikOut[0].mix,.75,1e-5);
    driven.target={0,0,-999999}; // missing null sentinel
    takeTl.controlsAt(0,ikOut,slOut,fOut,boneOut);
    CHECK(ikOut.empty());
}
void stable() {
    for (auto line:{Version::v42,Version::v43,Version::v50}) {
        auto asset=fixture();
        auto version=line==Version::v42?"4.2.43":line==Version::v43?"4.3.26":"5.0.0";
        std::string json=R"({"skeleton":{"spine":")"+std::string(version)+R"("},
          "bones":[{"name":"root"}],
          "slots":[{"name":"ribbon","bone":"root","attachment":"tile01","visible":false},
                   {"name":"sword","bone":"root","attachment":"tile02"}],
          "skins":[{"name":"default","attachments":{"ribbon":{"tile01":{"width":4,"height":4}},
                   "sword":{"tile02":{"width":4,"height":4}}}}]})";
        asset.header={line,version,false};
        asset.path=fs::current_path()/"slots.json";
        asset.bytes.assign(json.begin(),json.end());asset.bytes.push_back(0);
        auto rig=std::make_shared<Source>(std::move(asset));
        Binding imported;
        imported.attach(*rig,true);
        CHECK(imported.hiddenSlots==std::vector<std::string>{"ribbon"});
        imported.media="SpineAE/slots";
        CHECK(Binding::decode(imported.encode()).hiddenSlots==imported.hiddenSlots);
        auto playback=initialPlayback(*rig);
        auto player=rig->checkout();
        CHECK(player.sample(Timeline(rig->rig(),playback),0).draw_count==1);
        playback.hiddenSlots.clear();
        CHECK(player.sample(Timeline(rig->rig(),playback),0).draw_count==2);
        imported.hiddenSlots.clear();
        imported.attach(*rig,false);
        CHECK(imported.hiddenSlots.empty());
    }
    auto a=fixture();
    auto here=fs::current_path();
    a.path=here/L"素材"/L"角色.json";
    auto source=std::make_shared<Source>(a);
    Binding b;
    b.attach(*source,true);
    CHECK(Binding::decode(b.encode()).media.empty());
    b.media="SpineAE/rig";
    CHECK(b.action(1)=="idle");
    CHECK(b.id("move")==2);
    b.links.push_back({{"target","pin"},123,true,true,true});
    b.parts={{{"shape"},false,125,"头发"}};b.owner=124;b.output=1;
    b.skins={"blue","red"};
    b.shapes.push_back({{"curve","rail"},321,456});
    b.links.front().master=456;
    b.links.front().baked=UINT64_MAX;
    CHECK(b.skinId({"blue"})==1 && b.skinId({"red","blue"})==2 && b.skinId({"blue"})==1 && b.skinId({})==0);
    CHECK(b.hiddenId({"shape","a"})==1 && b.hiddenId({"a","shape"})==1 && b.hiddenId({})==0);
    b.soloSlots={"pin","shape"};
    b.hiddenSlots={"shape"};
    b.ikDrivers={{"arm_ik",44,0,12.5f,-7.25f},{"foot_ik",45,1,0.f,0.f}};
    b.sliderDrivers={{"mouth",1}};
    b.boneDrivers={{"joint",55,0,10.f,20.f,1.f,0.f,0.f,1.f}};
    CHECK(b.transition(0,1)==-1);
    b.range(2,0,{.5});
    b.range(1,1,{.6,1,0,.25,-1.5,.2});
    b.transition(0,1,0);b.transition(1,1,.32);
    b.keyedStart[1]=true;
    auto saved=b.encode();
    auto restored=Binding::decode(saved);
    CHECK(restored.encode()==saved);
    CHECK(restored.soloSlots==b.soloSlots);
    CHECK(restored.range(2,0)==ActionSpan{.5});
    {
        fs::path file=L"角色.json";
        Part cut{{"披风"}};
        CHECK(cut.layerName(file)=="角色_披风");
        cut.slots[0]="饰带";
        CHECK(cut.layerName(file)=="角色_饰带");
        Part group{{"披风","饰带","武器"},true};
        CHECK(group.layerName(file)=="角色_披风 +2");
        group.name="前景";
        CHECK(group.layerName(file)=="前景");
    }
    {
        Rig many;
        auto layers=restored;
        layers.parts.clear();
        for (int i=0;i<128;++i) {
            auto name="slot"+std::to_string(i);
            many.slots.push_back({name});
            layers.parts.push_back({{name},false,i+1});
        }
        layers.output=128;
        auto copy=Binding::decode(layers.encode());
        auto options=Values{}.options(0,copy,many);
        CHECK(copy.parts==layers.parts && options.band==128 && options.cuts.size()==128);
        CHECK(options.cuts.front()==0 && options.cuts.back()==127);
    }
    CHECK(restored.skinSets==b.skinSets && restored.hiddenSlots==b.hiddenSlots && restored.hiddenSets==b.hiddenSets);
    CHECK(restored.ikDrivers==b.ikDrivers && restored.sliderDrivers==b.sliderDrivers && restored.boneDrivers==b.boneDrivers);
    CHECK(restored.keyedStart[1] && !restored.keyedStart[2]);
    struct Delayed : Values {
        std::vector<double> times(Param) override {return {.25,1};}
    } delayed;
    CHECK(delayed.switches(restored,1).front().at==.25 && delayed.switches(restored,2).front().at==0);
    CHECK(restored.transition(0,1)==0 && restored.transition(1,1.000003)==.32 && restored.transition(2,1)<0);
    CHECK(restored.range(1,1.000003).length==.6 && restored.range(1,1).loop==1);
    CHECK_NEAR(restored.range(1,1).in,.25,1e-9);
    CHECK_NEAR(restored.range(1,1).rate,-1.5,1e-9);
    CHECK_NEAR(restored.range(1,1).fadeOut,.2,1e-9);
    {
        struct Constant : Values {
            double value(Param p,double) override { return parameters[p-1].value; }
            std::vector<double> times(Param) override { return {}; }
        } reader;
        Binding binding;
        binding.actions={"idle"};
        binding.durations["idle"]=2;
        Arrangement lane;
        lane.frame=1./30;
        auto change=[&](double rate) {
            auto clip=reader.switches(binding,0).front();
            auto span=clip.range;
            span.rate=rate;
            binding.range(0,0,lane.editedSpan(clip,span));
            return reader.switches(binding,0).front();
        };
        auto original=reader.switches(binding,0).front();
        CHECK(lane.editedSpan(original,original.range).length==2);
        auto slow=change(.5);
        CHECK(slow.natural && slow.range.length==4);
        auto playback=reader.playback(binding);
        playback.repeatSequence=true;
        CHECK(playback.sequenceDuration()==4 && playback.sequenceTime(3)==3 && playback.sequenceTime(4)==0);
        CHECK(change(-.5).range.length==4 && change(2).range.length==1 && change(1).range.length==2);
        binding.range(0,0,{2,1,2,.25,1,.3});
        auto trimmed=change(.5);
        CHECK(!trimmed.natural && trimmed.range.length==4 && trimmed.range.in==.25 &&
              trimmed.range.loop==1 && trimmed.range.flip==2 && trimmed.range.fadeOut==.3);
        CHECK(change(-1).range.length==2 && change(0).range.length==2);
    }
    // Verify skinSets and hiddenSlots update cleanly on asset reload.
    {
        struct KeyedSkins : Values {
            double value(Param p,double t) override {
                if (p==SkinId) return t<.5?1:2;
                if (p==VisId) return t<.5?0:1;
                return Values::value(p,t);
            }
            std::vector<double> times(Param p) override {
                if (p==SkinId || p==VisId) return {0,.5};
                return Values::times(p);
            }
        } ks;
        auto play=ks.playback(restored);
        CHECK(play.soloSlots==std::vector<std::string>({"pin","shape"}));
        std::vector<std::string> first{"blue"},second{"red","blue"};
        CHECK(play.skinKeys.size()==2 && play.skinKeys[0].skins==first && play.skinKeys[1].skins==second);
        CHECK(play.hiddenKeys.size()==2 && play.hiddenKeys[0].slots.empty() && play.hiddenKeys[1].slots.size()==2);
    }
    b.range(1,1,{});
    restored.transition(1,1,-1);
    CHECK(restored.transition(1,1)<0 && restored.transition(0,1)==0);
    b.transition(0,1,-1);b.transition(1,1,-1);
    CHECK(targetIndex(source->rig(),restored.links[0].target)==0);
    CHECK(targetIndex(source->rig(),{"joint",""})==1);
    CHECK(slotIndex(source->rig(),restored.parts[0].slots[0])==0);
    CHECK(restored.links.front().baked==UINT64_MAX && restored.links.front().master==456);
    {
        Link bakeLink{{"骨骼\"A\\B","插槽/1"},321,true,true,false,UINT64_MAX,456};
        auto tag=encodeBakeTag(bakeLink);
        CHECK(tag.rfind(bakeTagPrefix,0)==0);
        CHECK(std::all_of(tag.begin(),tag.end(),[](unsigned char c){return c>=0x20 && c<=0x7e;}));
        auto parsed=decodeBakeTag(tag);
        CHECK(parsed && parsed->target==bakeLink.target && parsed->layer==321 && parsed->master==456 &&
              parsed->rotate && parsed->scale && !parsed->threeD && parsed->baked==UINT64_MAX);
        CHECK(!decodeBakeTag("plain user comment"));
        CHECK(!decodeBakeTag("SpineAE bake/{bad"));
        ShapeLink shapeLink{{"路径\"1","裁剪\\槽"},654,456};
        auto shapeTag=encodeShapeTag(shapeLink);
        CHECK(shapeTag.rfind(shapeTagPrefix,0)==0);
        CHECK(std::all_of(shapeTag.begin(),shapeTag.end(),[](unsigned char c){return c>=0x20 && c<=0x7e;}));
        auto parsedShape=decodeShapeTag(shapeTag);
        CHECK(parsedShape && parsedShape->target==shapeLink.target && parsedShape->layer==654 && parsedShape->master==456);
        CHECK(!decodeShapeTag(tag));
    }
    auto other=source->rig();
    other.ik={{"arm_ik"},{"foot_ik"}};
    other.slider={{"mouth"}};
    CHECK(AssetUpdate(restored,{},other).rows.empty());
    other.points.clear();
    CHECK(!AssetUpdate(restored,{},other).rows.empty());
    expectError([&]{b.action(0);},"编号");
    CHECK(maxMix==60 && std::string(parameters[PositionGroup-1].label.zh)=="变换" &&
          std::string(parameters[PositionGroup-1].label.en)=="Transform");
    Values v;
    struct Preheat : Values {
        double stored=0;
        double value(Param p,double t) override {
            if (p==Warmup) return stored;
            return Values::value(p,t);
        }
    } preheat;
    CHECK(!restored.legacyWarmupCycles);
    auto legacy=b;
    legacy.legacyWarmupCycles=0;
    auto old=Binding::decode(legacy.encode());
    for (double seconds:{0.,.01,.35,1.,5.,60.}) {
        preheat.stored=seconds;
        auto play=preheat.playback(old);
        CHECK(play.warmup==0 && play.warmupCycles==(seconds?2:0));
    }
    legacy.legacyWarmupCycles=5;
    CHECK(preheat.playback(Binding::decode(legacy.encode())).warmupCycles==5);
    legacy.legacyWarmupCycles.reset();
    auto migrated=Binding::decode(legacy.encode());
    for (int n:{0,1,2,5,maxWarmupCycles}) {
        preheat.stored=n;
        CHECK(preheat.playback(migrated).warmupCycles==n);
    }
    CHECK(migrated.warmupCount(2.7)==3 && migrated.warmupCount(60)==maxWarmupCycles);
    CHECK(restored.continuousPhysics && v.playback(restored).continuousPhysics);
    auto alternate=b;
    alternate.continuousPhysics=false;
    auto authored=Binding::decode(alternate.encode());
    CHECK(!v.playback(authored).continuousPhysics);
    Timeline t(source->rig(),v.playback(b));
    CHECK(t.revision()!=Timeline(source->rig(),v.playback(authored)).revision());
    std::vector<SaKey> keys;
    t.resolve(.75,0,keys);
    CHECK(keys.size()==1 && keys[0].animation==1);
    CHECK_NEAR(keys[0].local,.75*.75*.75/3,1e-5);
    // Verify Reader::enableControls projects AE world basis vectors cleanly for takeover and additive bone controls.
    {
        struct BoneReader : Values {
            int mode=SA_BONE_TAKEOVER;
            Vector3 pos{20.,-40.,0.}, vx{0.,-3.,0.}, vy{-1.6,0.,0.};
            double value(Param p,double t) override {
                if (p==Scale) return 200.; // 2 AE pixels per Spine unit
                if (p==Align) return 1.;   // Anchor::origin
                if (p==boneMixParam(0)) return 100.;
                if (p==boneModeParam(0)) return mode;
                return Values::value(p,t);
            }
            Vector3 world(Param p,double) override {
                if (p==WorldCenter) return {0,0,0};
                if (p==WorldX) return {1,0,0};
                if (p==WorldY) return {0,1,0};
                if (p==bonePosParam(0)) return pos;
                if (p==boneXParam(0)) return vx;
                if (p==boneYParam(0)) return vy;
                return {};
            }
        } br;
        Binding bb=b;
        bb.owner=0;
        bb.ikDrivers.clear(); bb.sliderDrivers.clear();
        // Scale=200% -> 1 Spine unit = 2 AE pixels, Y flipped up -> (20, -40) AE == (10, 20) Spine!
        // vx=(0, -3) AE == (0, +1.5) Spine (rot +90 deg, sx=1.5); vy=(-1.6, 0) AE == (-0.8, 0) Spine (sy=0.8).
        bb.boneDrivers={{"joint",55,0,10.f,20.f,0.f,-0.8f,1.5f,0.f}};
        auto bp=br.playback(bb);
        br.enableControls(bp,bb,bb.reference,1);
        Timeline bt(source->rig(),bp);
        std::vector<SaIkTarget> iks;
        std::vector<SaSlider> sls;
        std::vector<SaBoneControl> bcs;
        SaForces forces{};
        bt.controlsAt(0,iks,sls,forces,bcs);
        CHECK(bcs.size()==1 && bcs[0].index==1 && bcs[0].mode==SA_BONE_TAKEOVER);
        CHECK_NEAR(bcs[0].x,10.,1e-4); CHECK_NEAR(bcs[0].y,20.,1e-4);
        CHECK_NEAR(bcs[0].a,0.,1e-4); CHECK_NEAR(bcs[0].c,1.5,1e-4);
        CHECK_NEAR(bcs[0].b,-0.8,1e-4); CHECK_NEAR(bcs[0].d,0.,1e-4);
        for (double sy:{.5,1./3,.25}) {
            br.pos=Vector3{10,-40*sy,-999999*sy}.fullResolution(.5,sy);
            bt.controlsAt(0,iks,sls,forces,bcs);
            CHECK(bcs.empty());
            br.pos=Vector3{10,-40*sy,0}.fullResolution(.5,sy);
            bt.controlsAt(0,iks,sls,forces,bcs);
            CHECK(bcs.size()==1);
            CHECK_NEAR(bcs[0].x,10.,1e-4); CHECK_NEAR(bcs[0].y,20.,1e-4);
        }
        auto sampleDrag=[&](BoneEdit change) {
            auto held=BonePreview::begin(bb,7,"joint",change);
            auto sample=BonePreview::current(bb,0);
            CHECK(held && sample && sample->revision==held->revision);
            CHECK(!BonePreview::current(bb,.1));
            CHECK(BonePreview::current(bb,-.009,-.01,.01));
            CHECK(BonePreview::current(bb,.009,.01,-.01));
            CHECK(!BonePreview::current(bb,.012,-.01,.01));
            Binding other=bb;
            other.owner=8;
            CHECK(!BonePreview::current(other,0));
            other.owner=7;
            CHECK(BonePreview::current(other,0).has_value());
            other.boneDrivers.front().layer++;
            CHECK(BonePreview::current(other,0));
            other.boneDrivers.front().slot++;
            CHECK(!BonePreview::current(other,0));
            auto p=br.playback(bb);
            br.enableControls(p,bb,bb.reference,sample->revision,&sample->change);
            held.reset();
            CHECK(!BonePreview::current(bb,0));
            Timeline(source->rig(),p).controlsAt(0,iks,sls,forces,bcs);
            CHECK(bcs.size()==1);
            return bcs.front();
        };
        auto moved=sampleDrag({Grip::move,55,0,{1,1},{11,5}});
        CHECK_NEAR(moved.x,15,1e-4);CHECK_NEAR(moved.y,18,1e-4);
        auto turned=sampleDrag({Grip::rotate,55,0,{1,0},{0,1}});
        CHECK_NEAR(turned.a,1.5,1e-4);CHECK_NEAR(turned.d,.8,1e-4);
        auto scaled=sampleDrag({Grip::scale,55,0,{1,0},{2,0}});
        CHECK_NEAR(scaled.b,-1.6,1e-4);CHECK_NEAR(scaled.c,3,1e-4);
        auto stretch=sampleDrag({Grip::scaleX,55,0,{1,0},{2,0}});
        CHECK_NEAR(stretch.b,-.8,1e-4);CHECK_NEAR(stretch.c,3,1e-4);
        auto squash=sampleDrag({Grip::scaleY,55,0,{1,0},{.5f,0}});
        CHECK_NEAR(squash.b,-.4,1e-4);CHECK_NEAR(squash.c,1.5,1e-4);
        // Neutral additive controls must leave the original constraint evaluation untouched.
        br.mode=SA_BONE_ADDITIVE;
        auto offset=sampleDrag({Grip::move,55,0,{0,0},{10,4}});
        CHECK_NEAR(offset.x,5,1e-4);CHECK_NEAR(offset.y,-2,1e-4);
        auto addX=sampleDrag({Grip::scaleX,55,0,{1,0},{2,0}});
        CHECK_NEAR(addX.b,2,1e-4);CHECK_NEAR(addX.c,1,1e-4);
        auto addY=sampleDrag({Grip::scaleY,55,0,{1,0},{.5f,0}});
        CHECK_NEAR(addY.b,1,1e-4);CHECK_NEAR(addY.c,.5,1e-4);
        auto bpAdd=br.playback(bb);
        br.enableControls(bpAdd,bb,bb.reference,2);
        Timeline btAdd(source->rig(),bpAdd);
        btAdd.controlsAt(0,iks,sls,forces,bcs);
        CHECK(bcs.empty());
        br.pos.x+=1e-5;
        btAdd.controlsAt(0,iks,sls,forces,bcs);
        CHECK(bcs.empty());
        // Move Null +10 AE px (+5 Spine X) and double X vector length -> dx=5, mulX=2.
        br.pos={30.,-40.,0.}; br.vx={0.,-6.,0.};
        btAdd.controlsAt(0,iks,sls,forces,bcs);
        CHECK(bcs.size()==1 && bcs[0].mode==SA_BONE_ADDITIVE);
        CHECK_NEAR(bcs[0].x,5.,1e-4); CHECK_NEAR(bcs[0].y,0.,1e-4);
        CHECK_NEAR(bcs[0].a,0.,1e-4); CHECK_NEAR(bcs[0].b,2.,1e-4); CHECK_NEAR(bcs[0].c,1.,1e-4);
        // AssetUpdate detects missing bone drivers and remaps them.
        auto renamed=source->rig();
        renamed.bones[1].name="joint_v2";
        AssetUpdate upd(bb,{},renamed);
        CHECK(upd.rows.size()==1 && upd.rows[0].kind==Change::bone && upd.rows[0].old.name=="joint");
        upd.rows[0].choice=1;
        Lanes emptyLanes{};
        Binding next=bb;
        upd.apply(bb,next,emptyLanes);
        CHECK(next.boneDrivers[0].bone=="joint_v2");
        auto rp=br.playback(next);
        br.enableControls(rp,next,next.reference,3);
        AssetUpdate::rebaseControls(bb,next,Timeline(renamed,rp),0);
        CHECK_NEAR(next.boneDrivers[0].refX,15,1e-4);
        CHECK_NEAR(next.boneDrivers[0].refC,3,1e-4);
        auto rebased=br.playback(next);
        br.enableControls(rebased,next,next.reference,4);
        Timeline(renamed,rebased).controlsAt(0,iks,sls,forces,bcs);
        CHECK(bcs.empty());
        Binding old;
        old.ikDrivers={{"lost",44,1}};
        old.pathDrivers={{"route",7}};
        old.transformDrivers={{"follow",7}};
        old.sliderDrivers={{"gone",3}};
        Rig changed;
        changed.ik={{"arm"}};
        changed.path={{"route2"}};
        changed.transform={{"follow2"}};
        changed.slider={{"smile"}};
        AssetUpdate fix(old,{},changed);
        CHECK(fix.rows.size()==4);
        auto cleared=old;
        fix.apply(old,cleared,emptyLanes);
        CHECK(cleared.pathDrivers.empty() && cleared.transformDrivers.empty());
        CHECK(cleared.ikDrivers.empty() && cleared.sliderDrivers.empty());
        for (auto& row:fix.rows) row.choice=0;
        auto kept=old;
        fix.apply(old,kept,emptyLanes);
        CHECK(kept.pathDrivers[0].constraint=="route2" && kept.transformDrivers[0].constraint=="follow2");
        CHECK(kept.ikDrivers[0].constraint=="arm" && kept.ikDrivers[0].layer==44);
        Playback controls;
        controls.iks.push_back({"arm",1,SA_BONE_ADDITIVE,[](const Timeline&,double at,int mode){
            CHECK(mode==SA_BONE_TAKEOVER);
            return std::make_pair(float(at),-4.f);
        }});
        AssetUpdate::rebaseControls(old,kept,Timeline(changed,controls),3);
        CHECK(kept.ikDrivers[0].refX==3 && kept.ikDrivers[0].refY==-4);
        CHECK(kept.sliderDrivers[0].constraint=="smile" && kept.sliderDrivers[0].slot==3);
    }
    t.resolve(1.04,1,keys);
    CHECK(keys.size()==1 && keys.back().animation==0 && keys.back().mix==0);
    auto signature=v.signature(b,t);
    v.x=34;
    CHECK(v.signature(b,t)!=signature);
    std::string json(reinterpret_cast<const char*>(a.bytes.data()));
    auto at=json.find("\"idle\"");
    json.replace(at,6,"\"rest\"");
    a.bytes.assign(json.begin(),json.end());a.bytes.push_back(0);
    auto replaced=std::make_shared<Source>(a);
    auto missing=AssetUpdate(b,{},replaced->rig());
    CHECK(missing.rows.size()==3 && missing.rows[0].kind==Change::ik &&
          missing.rows[1].kind==Change::ik && missing.rows[2].kind==Change::slider);
    for (bool replace:{true,false}) {
        b.attach(*replaced,replace);
        CHECK(b.action(1)=="idle" && b.id("move")==2 && b.id("rest")==3);
        CHECK(b.skins.size()==2);
        Timeline gap(replaced->rig(),v.playback(b));
        gap.resolve(.3,0,keys);
        CHECK(keys.empty());
        auto player=replaced->checkout();
        CHECK(player.sample(gap,.3,SA_POSE).bones);
        CHECK(player.sample(gap,1.1,SA_POSE).bones);
        gap.resolve(1.1,1,keys);
        CHECK(keys.size()==1);
        v.main=b.id("rest");
        CHECK(Timeline(replaced->rig(),v.playback(b)).skins().size()==2);
        v.main=1;
    }
}
}
static void picking() {
    Picker picker;
    picker.handles={{{"arm"},{10,10},{90,10}},{{"hand"},{90,10},{90,10}},
                    {{"point","weapon"},{90,10},{90,10}}};
    CHECK(picker.hits({40,17})==std::vector<int>{0});
    CHECK(picker.hits({40,18}).empty() && picker.hits({98,10}).empty());
    picker.dpi=2;
    CHECK(picker.hits({40,24})==std::vector<int>{0} && picker.hits({40,25}).empty());
    picker.dpi=1;
    CHECK(picker.cycle({90,10})==0 && picker.cycle({90,10})==1 && picker.cycle({90,10})==2);
    CHECK(picker.cycle({0,0})==-1 && picker.cycle({90,10})==0);
    CHECK(!picker.gizmo({{"arm"}}).control);
    picker.handles[0].control=17;
    picker.handles[0].axis={11,10};
    picker.handles[0].axisY={10,9};
    auto tool=picker.gizmo({{"arm"}});
    CHECK(tool.control==17 && tool.hit({10,10})==Grip::scale && tool.hit(tool.scalePoint())==Grip::scale);
    CHECK(tool.hit({22,-2})==Grip::move && tool.hit({31,-11})==Grip::rotate);
    CHECK(tool.hit({34,10})==Grip::moveX && tool.hit({10,-14})==Grip::moveY);
    CHECK(tool.hit({70,10})==Grip::moveX && tool.hit({10,-50})==Grip::moveY);
    CHECK(tool.hit({52,10})==Grip::scaleX && tool.hit({10,-32})==Grip::scaleY);
    CHECK(tool.hit({-15,10})==Grip::none && tool.hit({10,35})==Grip::none && tool.hit({-20,-20})==Grip::none);
    CHECK(!picker.gizmo({{"arm"},{"hand"}}).control);
    float arcStart=0,arcSweep=0;
    tool.arcSpan(arcStart,arcSweep);
    CHECK_NEAR(arcStart,270,1e-4);CHECK_NEAR(arcSweep,90,1e-4);
    CHECK(tool.constrain(Grip::moveX,{1,2},{5,6}).y==2);
    CHECK(tool.constrain(Grip::moveY,{1,2},{5,6}).x==1);
    picker.handles[0].axis={13,14};
    picker.handles[0].axisY={14,7};
    auto local=picker.gizmo({{"arm"}},true);
    auto world=picker.gizmo({{"arm"}},false);
    CHECK(world.hit({70,10})==Grip::moveX && world.hit({10,-50})==Grip::moveY);
    CHECK(world.hit({35.2f,43.6f})==Grip::scaleX && world.hit({43.6f,-15.2f})==Grip::scaleY);
    CHECK(local.hit({46,58})==Grip::moveX && local.hit({58,-26})==Grip::moveY);
    CHECK(local.hit({35.2f,43.6f})==Grip::scaleX && local.hit({43.6f,-15.2f})==Grip::scaleY);
    CHECK(local.hit({39.7f,14.2f})==Grip::rotate && local.hit({25.4f,12.2f})==Grip::move);
    auto slide=local.constrain(Grip::moveX,{5,6},{15,6});
    CHECK_NEAR(slide.x,8.6,1e-5);CHECK_NEAR(slide.y,10.8,1e-5);
    slide=local.constrain(Grip::moveY,{5,6},{15,6});
    CHECK_NEAR(slide.x,11.4,1e-5);CHECK_NEAR(slide.y,1.2,1e-5);
    picker.handles[0].axisY={6,13};
    auto flipped=picker.gizmo({{"arm"}},true);
    CHECK(flipped.hit({-38,46})==Grip::moveY && flipped.hit({-23.6f,35.2f})==Grip::scaleY);
    flipped.arcSpan(arcStart,arcSweep);
    CHECK_NEAR(arcSweep,90,1e-4);
    for (auto g:{tool,local,world,flipped}) for (auto part:{Grip::scaleX,Grip::scaleY}) {
        g.unit=1.5f;
        auto start=g.scalePoint(part);
        CHECK(g.hit(start)==part);
        CHECK_NEAR(g.scale(start,g.scalePoint(part,2),false,part),2,1e-5);
        CHECK_NEAR(g.scale(start,g.scalePoint(part,1.17f),true,part),1.2,1e-5);
        CHECK_NEAR(g.scale(start,g.scalePoint(part,-1),false,part),.01,1e-5);
        auto d=g.direction(part);
        CHECK_NEAR(g.scale(start,{start.x-d.y*80,start.y+d.x*80},false,part),1,1e-5);
    }
    auto handle=tool.scalePoint();
    CHECK_NEAR(tool.scale(handle,{handle.x+42*.70710678f,handle.y-42*.70710678f},false),2,1e-5);
    CHECK_NEAR(tool.scale(handle,{handle.x+42,handle.y+42},false),1,1e-5);
    CHECK_NEAR(tool.scale(handle,{handle.x+7,handle.y},true),1.1,1e-5);
    CHECK_NEAR(tool.scale(handle,{-100,100},false),.01,1e-5);
    tool.unit=2;
    CHECK(tool.hit({10+42.4f,10-42.4f})==Grip::rotate && tool.hit(tool.scalePoint())==Grip::scale);
    CHECK(tool.hit(tool.scalePoint(Grip::scaleX))==Grip::scaleX && tool.hit({10+124,10})==Grip::moveX);
    BoneEdit spin{Grip::rotate,17,0,{1,0},{1,0}};
    spin.rotateTo({0,1},false);spin.rotateTo({-1,0},false);spin.rotateTo({0,-1},false);
    CHECK_NEAR(spin.angle(),4.712389,1e-5);
    spin.rotateTo({1,0},false);
    CHECK_NEAR(spin.angle(),6.283185,1e-5);
    spin.rotateTo({1,.23f},true);
    CHECK_NEAR(spin.angle(),6.544985,1e-5);
    BoneEdit change{Grip::rotate,17,0,{1,0},{0,-2}};
    CHECK_NEAR(change.angle(),-1.5707963,1e-6);
    CHECK_NEAR(change.ratio(),2,1e-6);
    std::vector<Target> existing{{"arm"},{"hand"}};
    picker.beginBox({100,20},true,existing);
    picker.end={80,0};
    CHECK(picker.boxSelected(0) && !picker.boxSelected(1) && picker.boxSelected(2));
    picker.end={95,15};
    CHECK(picker.boxSelected(0) && picker.boxSelected(1) && !picker.boxSelected(2));
    picker.end={10,10};
    CHECK(!picker.boxSelected(0) && !picker.boxSelected(1) && picker.boxSelected(2));
    picker.beginBox({80,0},false,existing);
    picker.end={100,20};
    CHECK(!picker.boxSelected(0) && picker.boxSelected(1) && picker.boxSelected(2));
    auto box=picker.inside({100,20},{80,0});
    CHECK(box.size()==2 && box.back().slot=="weapon");

    // Bone gizmo scales as a whole when zoomed out and stays capped when zoomed in.
    auto full=BoneStyle::resolve(60.f,1.f,false);
    auto zoomedIn=BoneStyle::resolve(180.f,1.f,false);
    auto half=BoneStyle::resolve(30.f,1.f,false);
    auto quarter=BoneStyle::resolve(15.f,1.f,false);
    auto selectedStyle=BoneStyle::resolve(30.f,1.f,true);
    auto hidpi=BoneStyle::resolve(120.f,1.5f,false);
    CHECK_NEAR(full.scale,1.f,1e-5);
    CHECK_NEAR(zoomedIn.scale,1.f,1e-5);
    CHECK_NEAR(half.scale,.5f,1e-5);
    CHECK_NEAR(quarter.scale,.25f,1e-5);
    CHECK_NEAR(hidpi.scale,1.5f,1e-5);
    CHECK_NEAR(full.jointRadius(60.f,false),4.2f,1e-5);
    CHECK_NEAR(half.jointRadius(30.f,false),2.1f,1e-5);
    CHECK_NEAR(quarter.jointRadius(15.f,false),1.05f,1e-5);
    // Short bones shrink their joint proportionally instead of burying the shaft.
    CHECK_NEAR(full.jointRadius(10.f,false),1.4f,1e-5);
    CHECK(full.jointHole(4.2f)>0 && quarter.jointHole(quarter.jointRadius(15.f,false))==0);
    // Zero-length crosses and point diamonds shrink together with bone scale.
    float inFull=0,outFull=0,inHalf=0,outHalf=0,inQuarter=0,outQuarter=0;
    full.zeroTicks(full.jointRadius(0,true),inFull,outFull);
    half.zeroTicks(half.jointRadius(0,true),inHalf,outHalf);
    quarter.zeroTicks(quarter.jointRadius(0,true),inQuarter,outQuarter);
    CHECK(inFull>inHalf && inHalf>inQuarter && outFull>outHalf && outHalf>outQuarter);
    CHECK(full.pointRadius()>half.pointRadius() && half.pointRadius()>quarter.pointRadius());
    CHECK(selectedStyle.lineWidth>half.lineWidth && selectedStyle.tickWidth>half.tickWidth);
    for (auto style:{quarter,full,hidpi,selectedStyle}) for (float length:{5.f,60.f,800.f}) {
        float r=style.jointRadius(length,false);
        auto solid=style.body(length,r,false),outline=style.body(length,r,true);
        CHECK(solid && outline && (*outline)[1].y<(*solid)[1].y);
        for (auto& p:{*solid,*outline}) {
            CHECK(p[0].x>style.jointHole(r) && p[0].x<r);
            CHECK(p[1].x>r && p[1].x<length && p[1].y>p[0].y && p[0].y>0);
            CHECK(p[2].x==length && p[2].y==0);
            for (int i=0;i<2;++i) CHECK(p[i].x==p[4-i].x && p[i].y==-p[4-i].y);
        }
    }
    CHECK(full.jointHole(4.2f)>2.8f);
    CHECK(!quarter.body(1.f,quarter.jointRadius(1.f,false),false));
}

void reducedKeys() {
    using Frames=std::vector<size_t>;
    auto keys=[](const std::vector<double>& values,bool simplify=true,bool keepEnd=false) {
        return pinFrames(values.size(),simplify,keepEnd,[&](size_t i){return Vector3{0,0,values[i]};});
    };
    CHECK(keys({1})==Frames{0});
    CHECK(keys({1,1,1,1})==Frames{0});
    CHECK(keys({1,1,1,1},true,true)==Frames({0,3}));
    CHECK(keys({1,1,1,1},false)==Frames({0,1,2,3}));
    CHECK(keys({0,1,2,2,2,2,1,0})==Frames({0,2,5,7}));
    CHECK(keys({0,0,0,1,1,1})==Frames({0,2,3,5}));
    CHECK(keys({0,1,3,6,10})==Frames({0,1,2,3,4}));
    CHECK(keys({0,1,0})==Frames({0,1,2}));
    CHECK(keys({359,360,361})==Frames({0,2}));
    CHECK(keys({0,1,2.00001,3.00003})==Frames({0,3}));
    CHECK(keys({0,1,2.00004,3.0003})==Frames({0,2,3}));
    std::vector<double> fractional;
    for (int i=0;i<300;++i) fractional.push_back(float(200+i/3.));
    CHECK(keys(fractional)==Frames({0,299}));
    // The current slope must still fit early samples, even after a long gradual bend.
    for (int i=0;i<300;++i) fractional[i]=i+i*i*1e-7;
    auto segments=keys(fractional);
    CHECK(segments.size()>2);
    for (size_t j=1;j<segments.size();++j) {
        auto a=segments[j-1],b=segments[j];
        for (auto i=a+1;i<b;++i)
            CHECK_NEAR(fractional[i],fractional[a]+(fractional[b]-fractional[a])*(i-a)/(b-a),.0001);
    }
    auto corner=pinFrames(5,true,false,[](size_t i){
        return Vector3{std::min(2.,double(i)),std::max(0.,double(i)-2.),0};
    });
    CHECK(corner==Frames({0,2,4}));
}

int main() { return runTest([]{reducedKeys();picking();schema();fileManagement();updates();stable();worldMotion();arrangementEdits();}); }
