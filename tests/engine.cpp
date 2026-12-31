#include "check.h"
#include "sae/engine.h"
#include "sae/entrypoint.h"
#include "sae/geometry.h"
#include "fixture.h"
#include <algorithm>
#include <fstream>
#include <future>
#include <cstring>
#include <limits>

using namespace sae;
struct Capture {
    std::vector<uint8_t> bytes;
    template<class T> void append(const T* data,size_t n) {
        if (!n) return;
        auto start=reinterpret_cast<const uint8_t*>(data);
        bytes.insert(bytes.end(),start,start+sizeof(T)*n);
    }
    explicit Capture(const SaFrame& frame) {
        append(frame.bones,frame.bone_count);
        append(frame.points,frame.point_count);
        append(frame.vertices,frame.vertex_count);
        append(frame.indices,frame.index_count);
        append(frame.draws,frame.draw_count);
    }
};
static void exercise(const fs::path& file,Playback playback,int bones) {
    std::cout << file.u8string() << std::endl;
    auto source=openSource(file);
    CHECK(source==openSource(file));
    std::vector<std::future<std::shared_ptr<Source>>> opens;
    for (int i=0;i<12;++i) opens.push_back(std::async(std::launch::async,[&]{return openSource(file,2);}));
    auto simultaneous=opens.front().get();
    for (size_t i=1;i<opens.size();++i) CHECK(opens[i].get()==simultaneous);
    auto& rig=source->rig();
    CHECK(int(rig.bones.size())==bones);
    CHECK(rig.missing.empty());
    Timeline tl(rig,playback);
    auto player=source->checkout();
    constexpr double target=2.15;
    for (int i=0;i<65;++i) player.sample(tl,i/30.,SA_POSE);
    auto frame=player.sample(tl,target);
    CHECK(frame.draw_count>0 && frame.index_count>=3);
    CHECK(frame.bone_count==bones);
    auto expected=Capture(frame).bytes;
    auto check=[&] {
        auto p=source->checkout();
        CHECK(Capture(p.sample(tl,target)).bytes==expected);
        p.sample(tl,3.495);
        CHECK(Capture(p.sample(tl,target)).bytes==expected);
    };
    check();
    std::vector<std::future<void>> jobs;
    for (int i=0;i<4;++i) jobs.push_back(std::async(std::launch::async,check));
    for (auto& j : jobs) j.get();
    auto reloaded=openSource(file,1);
    CHECK(source!=reloaded);
    CHECK(Capture(reloaded->checkout().sample(tl,target)).bytes==expected);
}
// The same stepped root motion, authored once as a single animation and
// once as two clips. The spring must have the same world pose in both.
static void physicsCut(Version version,const std::string& tag) {
    auto asset=fixture();
    asset.header={version,tag,false};
    auto json=springJson(version,tag);
    asset.bytes.assign(json.begin(),json.end());
    asset.bytes.push_back(0);
    auto source=std::make_shared<Source>(std::move(asset));
    CHECK(source->rig().physics.size()==1);
    Playback play;
    play.warmup=.1;
    auto& lane=play.tracks[0];
    lane.actions={{0,"through",-1,{1.5,0}}};
    Timeline uninterrupted(source->rig(),play);
    lane.actions={{0,"travel",-1,{.5,0}},{.5,"shift",-1,{1,0}}};
    Timeline splice(source->rig(),play);
    auto one=source->runtimeBytes();
    auto baseline=source->checkout(),edited=source->checkout();
    CHECK(one>0 && source->runtimeBytes()==one*2);
    for (double time:{.48,.5,.503,.55,.72,1.1,.5,.6}) {
        auto ref=baseline.sample(uninterrupted,time,SA_POSE);
        auto cut=edited.sample(splice,time,SA_POSE);
        CHECK_NEAR(ref.bones[0].x,cut.bones[0].x,.001);
        CHECK_NEAR(ref.bones[1].x,cut.bones[1].x,.001);
        if (time==.5) CHECK(cut.bones[0].x-cut.bones[1].x>30);
    }
    auto exact=baseline.sample(uninterrupted,1,SA_POSE);
    auto position=exact.bones[1].x;
    auto cached=baseline.sample(uninterrupted,1,SA_POSE);
    CHECK(cached.simulated_steps==0 && cached.restored_tick==66);
    CHECK_NEAR(position,cached.bones[1].x,.0001);
    baseline.sample(uninterrupted,240,SA_POSE);
    auto back=baseline.sample(uninterrupted,32,SA_POSE);
    CHECK(back.restored_tick>0 && back.simulated_steps<10*SA_PHYSICS_HZ);
    auto slowed=play;
    slowed.tracks[0].rate=.5;
    auto invalidated=baseline.sample(Timeline(source->rig(),slowed),1,SA_POSE);
    CHECK(invalidated.restored_tick==-1);
    play.physics=false;
    auto off=edited.sample(Timeline(source->rig(),play),.5,SA_POSE);
    CHECK_NEAR(off.bones[1].x,off.bones[0].x,.001);

    play.physics=true;
    play.repeatSequence=true;
    lane.actions={{0,"jump",-1,{1,0}}};
    auto& overlay=play.tracks[1];
    overlay.actions={{.207,"jump",-1,{.3,0}}};
    overlay.additive=1;
    Timeline layered(source->rig(),play);
    for (double time:{.2,.207,.21,.3,.507,.51,.6,1.21,1.6,.21}) {
        auto frame=edited.sample(layered,time,SA_POSE);
        double local=play.sequenceTime(time);
        double x=local>=.207 && local<.507?120:60;
        CHECK_NEAR(frame.bones[0].x,x,.001);
        if (time==.21 || time==1.21) CHECK(frame.bones[1].x<x-10);
        if (time==.51) CHECK(frame.bones[1].x>x+10);
    }
    overlay.actions.front().mix=.2;
    auto mixed=edited.sample(Timeline(source->rig(),play),.3,SA_POSE);
    CHECK(std::abs(mixed.bones[1].x-mixed.bones[0].x)>.1);
}

static void cycleWarmup(Version version,const std::string& tag) {
    auto asset=fixture();
    asset.header={version,tag,false};
    auto json=springJson(version,tag);
    asset.bytes.assign(json.begin(),json.end());
    asset.bytes.push_back(0);
    auto source=std::make_shared<Source>(std::move(asset));
    // The overlay ends last, half a solver step off the grid.
    Playback play;
    play.repeatSequence=true;
    play.tracks[0].actions={{0,"travel",-1,{.4,0}},{.4,"shift",-1,{.5,0}}};
    play.tracks[1].actions={{.5,"turn",-1,{.425,0}}};
    auto ref=source->checkout(),player=source->checkout();
    play.warmupCycles=1;
    Timeline first(source->rig(),play);
    auto start=ref.sample(first,0,SA_POSE);
    CHECK(start.simulated_steps==57);
    CHECK_NEAR(start.bones[0].x,0,.001);
    CHECK(std::abs(start.bones[1].x)>1);
    play.warmup=.35; // The inactive seconds value must not add any extra steps.
    // Two laps advance exactly 111 ticks. A fresh pre-roll must match the
    // same solver running continuously, including on out-of-order seeks.
    for (int count:{3,5,1}) {
        play.warmupCycles=count;
        Timeline warmed(source->rig(),play);
        double lead=count*.925;
        CHECK_NEAR(warmed.cycleWarmup(),lead,1e-10);
        CHECK(warmed.markerRevision(0,2)==first.markerRevision(0,2));
        for (double time:{0.,1./60,.3,.925,.43,0.}) {
            auto expected=ref.sample(first,(count-1)*.925+time,SA_POSE).bones[1];
            auto actual=player.sample(warmed,time,SA_POSE).bones[1];
            CHECK_NEAR(actual.x,expected.x,.001);
            CHECK_NEAR(actual.y,expected.y,.001);
            CHECK_NEAR(actual.c,expected.c,.001);
        }
    }
    // The 120 Hz spring settles into a periodic orbit. Float subtraction
    // of absolute timestamps can miss a step and visibly break this seam.
    Playback loop;
    loop.repeatSequence=true;
    loop.tracks[0].actions={{0,"travel",-1,{2,0}}};
    loop.warmupCycles=5;
    Timeline settled(source->rig(),loop);
    for (double t:{0.,1./60}) {
        auto a=player.sample(settled,t,SA_POSE).bones[1];
        auto b=player.sample(settled,t+2,SA_POSE).bones[1];
        CHECK_NEAR(a.x,b.x,.001);
        CHECK_NEAR(a.c,b.c,.001);
    }
    // Layer controls keep their own time. The two warm-up laps must not
    // consume any AE motion or move the user's controller keys.
    play.warmupCycles=2;
    double last=0;
    play.motion=[&](const Timeline&,double a,double b) {
        CHECK_NEAR(a,last,1e-8);
        CHECK(b>a && b<=.1+1e-8);
        last=b;
        return SaMotion{};
    };
    play.bones={{"root",Curve(1),Curve(SA_BONE_ADDITIVE),[](const Timeline&,double t,int mode) {
        CHECK(t>=0 && t<=.1+1e-8);
        return SaBoneControl{0,mode,float(t*10),0,0,1,1,0,0};
    }}};
    auto frame=player.sample(Timeline(source->rig(),play),.1,SA_POSE);
    CHECK_NEAR(last,.1,1e-8);
    CHECK_NEAR(frame.bones[0].x,7,.001);
    play.repeatSequence=false;
    CHECK(Timeline(source->rig(),play).cycleWarmup()==0);
    play.repeatSequence=true;
    play.physics=false;
    CHECK(Timeline(source->rig(),play).cycleWarmup()==0);
}

static void dormantSpring(Version version,const std::string& tag,int cycles) {
    auto asset=fixture();
    asset.header={version,tag,false};
    auto json=springJson(version,tag);
    const std::string key="\"jump\":{";
    json.insert(json.find(key)+key.size(),R"("physics":{"follow":{"mix":[{"value":0}]}},)");
    asset.bytes.assign(json.begin(),json.end());
    asset.bytes.push_back(0);
    auto source=std::make_shared<Source>(std::move(asset));
    Playback play;
    play.repeatSequence=true;
    play.warmupCycles=cycles;
    play.continuousPhysics=false;
    play.tracks[0].actions={{0,"jump",-1,{.5,0}},{.5,"travel",-1,{.5,0}}};
    Timeline tl(source->rig(),play);
    auto player=source->checkout();
    auto first=player.sample(tl,.5,SA_POSE);
    CHECK_NEAR(first.bones[1].x,first.bones[0].x,.001);
    auto expected=Capture(player.sample(tl,.65,SA_POSE)).bytes;
    auto moving=player.sample(tl,.8,SA_POSE);
    CHECK(std::abs(moving.bones[1].x-moving.bones[0].x)>1);
    // Stay disabled across the loop boundary. The next activation has
    // no previous world position, even when restoring a snapshot.
    auto again=player.sample(tl,1.5,SA_POSE);
    CHECK_NEAR(again.bones[1].x,again.bones[0].x,.001);
    player.sample(tl,1.83,SA_POSE);
    player.sample(tl,0,SA_POSE);
    CHECK(Capture(player.sample(tl,.65,SA_POSE)).bytes==expected);
    auto worker=source->checkout();
    CHECK(Capture(worker.sample(tl,.65,SA_POSE)).bytes==expected);
}

static void additive(Version version,const std::string& tag) {
    Asset asset;
    asset.header={version,tag,false};
    std::string json=R"({"skeleton":{"spine":")"+tag+R"("},"bones":[{"name":"root","x":10,"scaleX":2}],
      "animations":{
        "base":{"bones":{"root":{"translate":[{"x":6}],"scale":[{"x":1.5,"y":1}],"rotate":[{"angle":20}]}}},
        "plus":{"bones":{"root":{"translate":[{"x":4}],"scale":[{"x":2,"y":1}],"rotate":[{"angle":30}]}}},
        "minus":{"bones":{"root":{"translate":[{"x":-4}]}}}
      }})";
    asset.bytes.assign(json.begin(),json.end());
    asset.bytes.push_back(0);
    auto source=std::make_shared<Source>(std::move(asset));
    auto p=source->checkout();
    Playback playback;
    playback.tracks[0].actions={{0,"base"}};
    auto& t=playback.tracks[1];
    t.actions={{0,"plus"},{1,"minus"}};
    t.mix=.5;
    t.weight=.5;
    t.additive=1;
    auto sample=[&](double at){ return p.sample(Timeline(source->rig(),playback),at,SA_POSE).bones[0]; };
    auto m=sample(.5);
    CHECK_NEAR(m.x,18,1e-5);
    CHECK_NEAR(m.a,4*std::cos(35*.01745329252),1e-4);
    CHECK_NEAR(m.c,4*std::sin(35*.01745329252),1e-4);
    CHECK_NEAR(sample(1.25).x,16,1e-5);
    CHECK_NEAR(sample(2).x,14,1e-5);
    CHECK_NEAR(sample(.5).x,18,1e-5);
    playback.tracks[2]=t;
    CHECK_NEAR(sample(.5).x,20,1e-5);
    t.weight=0;
    CHECK_NEAR(sample(.5).x,18,1e-5);
    t.additive=0;
    t.weight=1;
    CHECK_NEAR(sample(.5).x,16,1e-5);
}

static void additiveMesh(Version version,const std::string& tag,bool weighted) {
    Asset asset;
    asset.header={version,tag,false};
    std::string vertices=weighted?"1,0,2,3,1,1,0,4,3,1,1,0,2,5,1":"2,3,4,3,2,5";
    std::string json=R"({"skeleton":{"spine":")"+tag+R"("},"bones":[{"name":"root"}],
      "slots":[{"name":"slot","bone":"root","attachment":"tile"}],
      "skins":{"default":{"slot":{"tile":{"type":"mesh","uvs":[0,0,1,0,0,1],
        "triangles":[0,1,2],"vertices":[)"+vertices+R"(]}}}},
      "animations":{
        "base":{"deform":{"default":{"slot":{"tile":[{"vertices":[6,2]}]}}}},
        "plus":{"deform":{"default":{"slot":{"tile":[{"vertices":[4,6]}]}}}}
      }})";
    asset.bytes.assign(json.begin(),json.end());
    asset.bytes.push_back(0);
    asset.regions={{"tile",0,0,0,1,1,1,1}};
    asset.textures.push_back({{},1,1,false,{255,255,255,255}});
    auto source=std::make_shared<Source>(std::move(asset));
    auto p=source->checkout();
    Playback playback;
    playback.tracks[0].actions={{0,"base"}};
    auto& t=playback.tracks[1];
    t.actions={{0,"plus"}};
    t.weight=.5;
    t.additive=1;
    Timeline timeline(source->rig(),playback);
    for (double time:{0.,.5,0.}) {
        auto f=p.sample(timeline,time);
        CHECK(f.vertex_count==3);
        CHECK_NEAR(f.vertices[0].x,10,1e-5);
        CHECK_NEAR(f.vertices[0].y,8,1e-5);
    }
}

static void atlasRotation(Version version,const std::string& tag) {
    for (bool trim:{false,true}) for (int degrees:{0,90,180,270}) {
        Asset asset;
        asset.header={version,tag,false};
        // The quad and mesh share three corners of a 16x8 image with asymmetric margins.
        std::string shape=trim?
            R"("uvs":[0.125,0.375,0.75,0.375,0.125,0.875],"vertices":[-6,1,4,1,-6,-3])":
            R"("uvs":[0,0,1,0,0,1],"vertices":[-8,4,8,4,-8,-4])";
        std::string slots=R"({"quad":{"tile":{"width":16,"height":8}},
          "mesh":{"tile":{"type":"mesh","triangles":[0,1,2],"hull":3,"width":16,"height":8,)"+shape+"}}}";
        auto skins=version<Version::v38?"{\"default\":"+slots+"}":
            "[{\"name\":\"default\",\"attachments\":"+slots+"}]";
        std::string json=R"({"skeleton":{"spine":")"+tag+R"("},"bones":[{"name":"root"}],
          "slots":[{"name":"quad","bone":"root","attachment":"tile"},
                   {"name":"mesh","bone":"root","attachment":"tile"}],"skins":)"+skins+"}";
        asset.bytes.assign(json.begin(),json.end());
        asset.bytes.push_back(0);
        int w=trim?10:16,h=trim?4:8,left=trim?2:0,top=trim?3:0;
        asset.regions={{"tile",0,17,5,w,h,16,8,left,8-h-top,degrees}};
        asset.textures.push_back({{},64,32,false,std::vector<uint8_t>(64*32*4,255)});
        auto source=std::make_shared<Source>(std::move(asset));
        auto player=source->checkout();
        auto frame=player.sample(Timeline(source->rig(),{}),0);
        CHECK(frame.draw_count==2 && frame.vertex_count==7);
        for (unsigned i=0;i<frame.draw_count;++i) {
            auto& draw=frame.draws[i];
            auto& map=draw.uv_map;
            bool turn=degrees==90 || degrees==270;
            CHECK(draw.patch.w==(turn?h:w) && draw.patch.h==(turn?w:h));
            for (unsigned j=draw.start;j<draw.start+draw.count;++j) {
                auto v=frame.vertices[frame.indices[j]];
                float x=v.x+8-left,y=4-v.y-top;
                CHECK(std::min(std::abs(x),std::abs(w-x))<1e-4);
                CHECK(std::min(std::abs(y),std::abs(h-y))<1e-4);
                Vec2 packed[]={{x,y},{y,w-x},{w-x,h-y},{h-y,x}};
                auto expected=packed[degrees/90];
                CHECK_NEAR(v.u*64,17+expected.x,1e-4);
                CHECK_NEAR(v.v*32,5+expected.y,1e-4);
                // Replacement textures map back into the original untrimmed image.
                CHECK_NEAR((map.ua*v.u+map.ub*v.v+map.uc)*16,v.x+8,1e-4);
                CHECK_NEAR((map.va*v.u+map.vb*v.v+map.vc)*8,4-v.y,1e-4);
            }
        }
    }
}

static void sequenceAndPoints() {
    auto source=std::make_shared<Source>(fixture());
    auto& rig=source->rig();
    CHECK(rig.points.size()==1 && rig.points[0].name=="target");
    CHECK(rig.actions[0].events.size()==1);
    auto marks=Timeline(rig,{}).markers(0,2);
    CHECK(!marks.empty());
    auto& payload=marks.back().values;
    CHECK(payload.integer==-7 && payload.number==.125f && payload.text=="鼓");
    CHECK(payload.audio=="sfx/beat.wav" && payload.volume==.75f && payload.balance==-.5f);
    Timeline tl(rig,{});
    auto p=source->checkout();
    auto frame=p.sample(tl,.25);
    CHECK(frame.vertex_count==4 && frame.points[0].active);
    CHECK_NEAR(frame.points[0].x,10.5,1e-5);
    CHECK_NEAR(frame.points[0].y,6,1e-5);
    float u=frame.vertices[0].u;
    CHECK_NEAR(p.sample(tl,.75).vertices[0].u-u,.5f,1e-6f);
    std::vector<std::future<void>> jobs;
    for (int i=0;i<6;++i) jobs.push_back(std::async(std::launch::async,[&,i] {
        auto lease=source->checkout();
        for (int j=0;j<200;++j) {
            bool second=(i+j)%2;
            auto view=lease.sample(tl,second?.7:.2);
            CHECK_NEAR(view.vertices[0].u-u,second?.5f:0.f,1e-6f);
        }
    }));
    for (auto& job:jobs) job.get();
    Playback settings;
    settings.skins={"red","blue"};
    CHECK(p.sample(Timeline(rig,settings),0).draws[0].light.r==0);
    settings.skins={"blue","red"};
    CHECK(p.sample(Timeline(rig,settings),0).draws[0].light.b==0);
    auto missing=fixture();
    missing.regions.pop_back();
    auto partial=std::make_shared<Source>(std::move(missing));
    CHECK(partial->rig().missing.size()==1 && partial->rig().missing[0]=="tile02");
    CHECK(partial->rig().slots[0].missingImage && !partial->rig().slots[1].missingImage);
    CHECK(partial->checkout().sample(tl,.25).draw_count==1);
    CHECK(partial->checkout().sample(tl,.75).draw_count==0);
}

static void guidePaths(Version version,const std::string& tag,bool closed) {
    Asset asset;
    asset.header={version,tag,false};
    std::string slot=R"({"slot":{"curve":{"type":"path","closed":)"+
        std::string(closed?R"(true,"color":"2380c4af")":"false")+R"(,"vertexCount":6,"lengths":[3,6],
        "vertices":[0,0,1,1,2,2,3,3,4,4,5,5]}}})";
    auto skins=version<Version::v38?"{\"default\":"+slot+"}":
        "[{\"name\":\"default\",\"attachments\":"+slot+"}]";
    std::string json=R"({"skeleton":{"spine":")"+tag+R"("},"bones":[{"name":"root","x":10}],
        "slots":[{"name":"slot","bone":"root","attachment":"curve"}],"skins":)"+skins+"}";
    asset.bytes.assign(json.begin(),json.end());
    asset.bytes.push_back(0);
    auto source=std::make_shared<Source>(std::move(asset));
    auto player=source->checkout();
    Timeline timeline(source->rig(),{});
    auto v=player.sample(timeline,0,SA_GUIDES);
    CHECK(source->rig().slots.at(0).hasPath);
    CHECK(v.path_count==(closed?2u:1u));
    for (unsigned i=0;i<v.path_count;++i) for (unsigned j=0;j<4;++j) {
        CHECK(v.paths[i].rgba==(closed?0x2380c4afu:0xff7f00ffu));
        CHECK(v.paths[i].first==(i==0));
        auto k=(1+3*i+j)%6;
        CHECK_NEAR(v.paths[i].x[j],10.f+k,.001);
        CHECK_NEAR(v.paths[i].y[j],float(k),.001);
    }
    auto bake=player.sample(timeline,0,SA_OUTLINES);
    CHECK(bake.outline_count==1 && !bake.draw_count);
    auto& outline=bake.outlines[0];
    CHECK(!outline.clip && outline.slot==0 && std::string(outline.name)=="curve");
    CHECK(outline.first==0 && bool(outline.closed)==closed && outline.count==(closed?2u:1u));
    CHECK(!player.sample(timeline,0,SA_DRAW).path_count);
}

static void sliderSource(Version version,const std::string& tag,bool vertices) {
    Asset asset;
    asset.header={version,tag,false};
    std::string source=vertices
        ? R"("vertices":{"slot":"s","attachment":"box","indices":[0,1,2],"weights":[0,0],"reference":[1,0,0,1]})"
        : R"("bone":"source")";
    auto json=R"({"skeleton":{"spine":")"+tag+R"("},
        "bones":[{"name":"root"},{"name":"source","parent":"root","x":25},{"name":"face","parent":"root"}],
        "slots":[{"name":"s","bone":"source","attachment":"box"}],
        "constraints":[{"type":"slider","name":"drive","animation":"shape","property":"x","scale":0.01,)"+source+R"(}],
        "skins":[{"name":"default","attachments":{"s":{"box":{"type":"boundingbox","vertexCount":3,"vertices":[0,0,1,0,0,1]}}}}],
        "animations":{"shape":{"bones":{"face":{"translate":[{"x":0},{"time":1,"x":40}]}}}}})";
    asset.bytes.assign(json.begin(),json.end());
    asset.bytes.push_back(0);
    auto rig=std::make_shared<Source>(std::move(asset));
    CHECK(rig->rig().slider.at(0).target==1);
    auto player=rig->checkout();
    Playback play;
    auto sample=[&] {return player.sample(Timeline(rig->rig(),play),0,SA_POSE).bones[2].x;};
    float original=sample();
    if (!vertices) CHECK_NEAR(original,10,.001);
    play.sliders={{"drive",0,1,SA_BONE_ADDITIVE}};
    CHECK_NEAR(sample(),original,.001);
    play.sliders[0].value=.25;
    CHECK_NEAR(sample(),original+10,.001);
    play.sliders[0].mode=SA_BONE_TAKEOVER;
    play.sliders[0].value=.75;
    CHECK_NEAR(sample(),30,.001);
    play.sliders[0].mix=.5;
    CHECK_NEAR(sample(),(original+30)/2,.001);
    play.sliders[0].mix=0;
    CHECK_NEAR(sample(),original,.001);
}

static void dynamicControls(Version version,const std::string& tag) {
    Asset asset;
    asset.header={version,tag,false};
    std::string sliderConstraint=version>=Version::v43
        ? R"(,{"name":"morph","type":"slider","animation":"morph_anim","mix":0})"
        : "";
    std::string constraints=version>=Version::v43
        ? R"("constraints":[{"name":"arm_ik","type":"ik","bones":["arm"],"target":"target","mix":0})" + sliderConstraint + "]"
        : R"("ik":[{"name":"arm_ik","bones":["arm"],"target":"target","mix":0}])";
    std::string json=R"({"skeleton":{"spine":")"+tag+R"("},
      "bones":[{"name":"root"},{"name":"arm","parent":"root","length":20},
               {"name":"target","parent":"root","x":20,"y":0},{"name":"face","parent":"root"}],
      "slots":[{"name":"s0","bone":"root","attachment":"tile"},{"name":"s1","bone":"root","attachment":"tile"}],
      )"+constraints+R"(,
      "skins":[{"name":"default","attachments":{}},
               {"name":"full","attachments":{"s0":{"tile":{"width":4,"height":4}},"s1":{"tile":{"width":4,"height":4}}}},
               {"name":"alt","attachments":{"s0":{"tile":{"width":4,"height":4}}}}],
      "animations":{
        "idle":{},
        "morph_anim":{"bones":{"face":{"translate":[{"time":0,"x":0},{"time":1,"x":40}]}}}
      }})";
    if (version>=Version::v43)
        json.insert(json.find(R"("idle":{})"),R"("keyed":{"slider":{"morph":{"time":[{"value":0},{"time":1,"value":1}],"mix":[{"value":0.5}]}}},)");
    asset.bytes.assign(json.begin(),json.end());
    asset.bytes.push_back(0);
    asset.regions={{"tile",0,0,0,4,4,4,4}};
    asset.textures.push_back({{},4,4,false,std::vector<uint8_t>(64,255)});
    auto source=std::make_shared<Source>(std::move(asset));
    auto& rig=source->rig();
    CHECK(rig.ik.size()==1 && rig.ik[0].target==2);
    if (version>=Version::v43) {
        CHECK(rig.slider.size()==1 && rig.slider[0].name=="morph");
        CHECK(rig.slider[0].bones==std::vector<int>{3});
        CHECK_NEAR(rig.slider[0].step,1.f,1e-5);
    }
    auto player=source->checkout();
    Playback play;
    play.tracks[0].actions={{0,"idle"}};
    play.skinKeys={{0,{"full"}},{.5,{"alt"}}};
    play.hiddenKeys={{0,{}},{.25,{"s0"}}};
    play.iks={{"arm_ik",Curve({{0,0},{1,1}}),Curve(SA_BONE_TAKEOVER),
        [](const Timeline&,double,int){return std::make_pair(0.f,20.f);}}};
    if (version>=Version::v43) play.sliders={{"morph",Curve({{0,0},{1,1}}),1.}};
    Timeline tl(rig,play);
    auto f0=player.sample(tl,0);
    CHECK(f0.draw_count==2);
    CHECK_NEAR(f0.bones[1].a,1.,1e-4); // arm points +X at mix 0
    auto f1=player.sample(tl,.3);
    CHECK(f1.draw_count==1 && f1.draws[0].slot==1); // s0 hidden
    auto f2=player.sample(tl,.6);
    CHECK(f2.draw_count==0); // alt only has s0, and s0 is hidden
    auto f3=player.sample(tl,1.0,SA_POSE);
    CHECK_NEAR(f3.bones[1].c,1.,1e-3); // arm points +Y at mix 1
    if (version>=Version::v43) {
        CHECK_NEAR(f3.bones[3].x,40.,1e-3);
        CHECK_NEAR(player.sample(tl,.5,SA_POSE).bones[3].x,20.,1e-3);
        play.tracks[0].actions={{0,"keyed"}};
        play.sliders={{"morph",0,1,SA_BONE_ADDITIVE}};
        Timeline bound(rig,play);
        CHECK_NEAR(player.sample(bound,.25,SA_POSE).bones[3].x,5.,1e-3);
        CHECK_NEAR(player.sample(bound,.75,SA_POSE).bones[3].x,15.,1e-3);
        play.sliders[0].value=.25;
        play.sliders[0].mix=Curve({{0,0},{1,1}});
        CHECK_NEAR(player.sample(Timeline(rig,play),.5,SA_POSE).bones[3].x,12.5,1e-3);
    }
}

static void transformMix() {
    Asset asset;
    asset.header={Version::v42,"4.2.43",false};
    std::string json=R"({"skeleton":{"spine":"4.2.43"},
      "bones":[{"name":"root"},{"name":"a","parent":"root"},{"name":"target","parent":"root","x":40}],
      "transform":[{"name":"lock","target":"target","bones":["a"],"mixX":0,"mixY":0}]})";
    asset.bytes.assign(json.begin(),json.end());
    asset.bytes.push_back(0);
    auto source=std::make_shared<Source>(std::move(asset));
    auto player=source->checkout();
    Playback play;
    play.constraints={{"lock",false,.5}};
    auto x=[&]{return player.sample(Timeline(source->rig(),play),0,SA_POSE).bones[1].x;};
    CHECK_NEAR(x(),0,.001);
    play.constraints[0].takeover=1;
    CHECK_NEAR(x(),20,.001);
    play.constraints[0].mix=1;
    CHECK_NEAR(x(),40,.001);
}

static void pathDrive(Version version,const std::string& tag) {
    Asset asset;
    asset.header={version,tag,false};
    guidePaths(version,tag,false);
    guidePaths(version,tag,true);
    std::string slot=R"({"rail":{"curve":{"type":"path","closed":false,"constantSpeed":true,
        "vertexCount":6,"lengths":[90,90],"vertices":[0,0,0,0,30,0,60,0,90,0,90,0]}}})";
    auto skins=version<Version::v38?"{\"default\":"+slot+"}":
        "[{\"name\":\"default\",\"attachments\":"+slot+"}]";
    auto json=R"({"skeleton":{"spine":")"+tag+R"("},
        "bones":[{"name":"root"},{"name":"a","parent":"root","length":10},{"name":"b","parent":"root","length":10}],
        "slots":[{"name":"rail","bone":"root","attachment":"curve"}],)"+
        (version>=Version::v43?R"("constraints":[{"type":"path","slot":"rail",)":R"("path":[{"target":"rail",)")+
        R"("name":"follow","bones":["a","b"],"positionMode":"fixed","spacingMode":"fixed","spacing":5}],
        "skins":)"+skins+R"(,"events":{"ping":{}},"animations":{"idle":{
            "events":[{"name":"ping","time":0.1,"int":-2,"float":0.125,"string":"tick"}]}}})";
    asset.bytes.assign(json.begin(),json.end());
    asset.bytes.push_back(0);
    auto source=std::make_shared<Source>(std::move(asset));
    auto player=source->checkout();
    Timeline base(source->rig(),{});
    CHECK(source->rig().path.at(0).bones==std::vector<int>({1,2}));
    CHECK(source->rig().path.at(0).target==0 && source->rig().slots.at(0).name=="rail");
    auto& e=source->rig().actions.at(0).events.at(0).values;
    CHECK(e.integer==-2 && e.number==.125f && e.text=="tick" && e.audio.empty());
    CHECK_NEAR(player.sample(base,0,SA_POSE).bones[2].x,5,.05);
    Playback play;
    play.constraints={{"follow",true,1,10,5,[](const Timeline&,double time){
        float x=float(20+time*10);
        return CubicPath{{x,0,x,30,x,60,x,90}};
    }}};
    Timeline controlled(source->rig(),play);
    auto frame=player.sample(controlled,0,SA_POSE);
    CHECK_NEAR(frame.bones[1].x,20,.05);CHECK_NEAR(frame.bones[1].y,10,.05);
    CHECK_NEAR(frame.bones[2].y,20,.05);
    CHECK_NEAR(player.sample(controlled,1,SA_POSE).bones[1].x,30,.05);
    std::vector<SaConstraintControl> controls;
    std::vector<CubicPath> paths;
    controlled.constraintsAt(1,controls,paths);
    CHECK(controls.at(0).count==8);
    Playback unmasked;
    unmasked.constraints={{"follow",true}};
    Timeline(source->rig(),unmasked).constraintsAt(1,controls,paths);
    CHECK(controls.at(0).count==0);
    auto guide=player.sample(controlled,1,SA_GUIDES);
    CHECK(guide.path_count==1 && guide.paths[0].first && (guide.paths[0].rgba&255));
    CHECK_NEAR(guide.paths[0].x[0],30,.01);
    CHECK_NEAR(guide.paths[0].y[3],90,.01);
    auto original=player.sample(controlled,1,SA_OUTLINES);
    CHECK(original.outline_count==1 && original.path_count==1);
    CHECK_NEAR(original.paths[0].y[3],0,.01);
    // Missing attachment and authored zero mix are independent of the AE path.
    json.erase(json.find(R"(,"attachment":"curve")"),std::string(R"(,"attachment":"curve")").size());
    json.insert(json.find(R"("spacing":5)"),R"("mixX":0,"mixY":0,"mixRotate":0,"translateMix":0,"rotateMix":0,)");
    Asset empty;
    empty.header={version,tag,false};
    empty.bytes.assign(json.begin(),json.end());
    empty.bytes.push_back(0);
    auto bare=std::make_shared<Source>(std::move(empty));
    auto solver=bare->checkout();
    CHECK_NEAR(solver.sample(Timeline(bare->rig(),play),0,SA_POSE).bones[1].x,0,.05);
    play.constraints[0].takeover=1;
    auto replaced=solver.sample(Timeline(bare->rig(),play),0,SA_GUIDES);
    CHECK(replaced.path_count==1);
    CHECK_NEAR(replaced.bones[1].x,20,.05);
    CHECK_NEAR(replaced.bones[1].y,10,.05);
    CHECK(!solver.sample(Timeline(bare->rig(),play),0,SA_OUTLINES).outline_count);
    play.constraints[0].mask=[](const Timeline&,double){
        return CubicPath{{20,0,20,30,20,60,20,90,20,60,20,30,20,0},true};
    };
    play.constraints[0].position=190;
    auto point=player.sample(Timeline(source->rig(),play),0,SA_POSE).bones[1];
    CHECK_NEAR(point.y,10,.05);
    play.constraints[0].mix=0;
    CHECK_NEAR(player.sample(Timeline(source->rig(),play),0,SA_POSE).bones[1].x,0,.05);
    CHECK_NEAR(player.sample(base,0,SA_POSE).bones[2].x,5,.05);
}
static void arbitraryBoneControl(Version version,const std::string& tag) {
    pathDrive(version,tag);
    Asset asset;
    asset.header={version,tag,false};
    std::string constraints=version>=Version::v43
        ? R"("constraints":[{"name":"arm_ik","type":"ik","bones":["arm"],"target":"target","mix":1}])"
        : R"("ik":[{"name":"arm_ik","bones":["arm"],"target":"target","mix":1}])";
    std::string skins=version<Version::v38 ? R"({"default":{}})" : R"([{"name":"default","attachments":{}}])";
    std::string json=R"({"skeleton":{"spine":")"+tag+R"("},
      "bones":[
        {"name":"root"},
        {"name":"arm","parent":"root","x":10,"y":0,"length":20},
        {"name":"hand","parent":"arm","x":20,"y":0,"length":10},
        {"name":"target","parent":"root","x":30,"y":0},
        {"name":"head","parent":"root","x":0,"y":30}
      ],
      )"+constraints+R"(,
      "skins":)"+skins+R"(,
      "animations":{
        "move":{"bones":{"head":{"translate":[{"time":0,"x":0,"y":0},{"time":1,"x":20,"y":0}],
                                 "rotate":[{"time":0,"angle":0},{"time":1,"angle":30}]}}}
      }})";
    // Spine 4.0+ uses "value" instead of "angle" on rotate timelines.
    if (version>=Version::v40) {
        auto pos=json.find(R"("angle":0)");
        if (pos!=std::string::npos) json.replace(pos,9,R"("value":0)");
        pos=json.find(R"("angle":30)");
        if (pos!=std::string::npos) json.replace(pos,10,R"("value":30)");
    }
    asset.bytes.assign(json.begin(),json.end());
    asset.bytes.push_back(0);
    auto source=std::make_shared<Source>(std::move(asset));
    auto& rig=source->rig();
    auto player=source->checkout();
    // 1) Takeover on "head" (position + 90 deg rotation + scale 1.5x/0.8x) and smooth mix=0.5.
    {
        Playback play;
        play.tracks[0].actions={{0,"move"}};
        play.tracks[0].loop=0;
        play.bones={{"head",Curve({{0,1},{1,.5}}),Curve(SA_BONE_TAKEOVER),
            [](const Timeline&,double,int m){
                // Target world pose: pos (100, 50), rotated 90 deg, scaleX=1.5, scaleY=0.8 -> a=0, c=1.5, b=-0.8, d=0
                return SaBoneControl{0,m,100.f,50.f,0.f,-0.8f,1.5f,0.f,0.f};
            }}};
        Timeline tl(rig,play);
        auto f=player.sample(tl,0,SA_POSE);
        CHECK_NEAR(f.bones[4].x,100.,1e-3); CHECK_NEAR(f.bones[4].y,50.,1e-3);
        CHECK_NEAR(f.bones[4].a,0.,1e-3); CHECK_NEAR(f.bones[4].c,1.5,1e-3);
        CHECK_NEAR(f.bones[4].b,-0.8,1e-3); CHECK_NEAR(f.bones[4].d,0.,1e-3);
        auto fHalf=player.sample(tl,1.0,SA_POSE);
        // At t=1 animation puts head at (20, 30) rot 30; mix=0.5 blends halfway to (100, 50) rot 90 -> (60, 40) rot 60.
        CHECK_NEAR(fHalf.bones[4].x,60.,1e-2); CHECK_NEAR(fHalf.bones[4].y,40.,1e-2);
    }
    // 2) Additive mode preserves animation and adds offset/rotation/scale cleanly.
    {
        Playback play;
        play.tracks[0].actions={{0,"move"}};
        play.tracks[0].loop=0;
        play.bones={{"head",Curve(1),Curve(SA_BONE_ADDITIVE),
            [](const Timeline&,double t,int m){
                return t<.5?SaBoneControl{0,m,0,0,0,1,1,0,0}:SaBoneControl{0,m,5,-10,15,2,0.5f,0,0};
            }}};
        Timeline tl(rig,play);
        auto f0=player.sample(tl,0,SA_POSE);
        CHECK_NEAR(f0.bones[4].x,0.,1e-3); CHECK_NEAR(f0.bones[4].y,30.,1e-3);
        CHECK_NEAR(f0.bones[4].a,1.,1e-3); CHECK_NEAR(f0.bones[4].d,1.,1e-3);
        auto f1=player.sample(tl,1.0,SA_POSE);
        // Animation at t=1: x=20, y=30, rot=30; plus dx=5, dy=-10, drot=15 -> (25, 20), rot=45, sx=2, sy=0.5.
        CHECK_NEAR(f1.bones[4].x,25.,1e-3); CHECK_NEAR(f1.bones[4].y,20.,1e-3);
        float c45=std::cos(45.f*0.0174532925f),s45=std::sin(45.f*0.0174532925f);
        CHECK_NEAR(f1.bones[4].a,c45*2.f,1e-3); CHECK_NEAR(f1.bones[4].c,s45*2.f,1e-3);
        CHECK_NEAR(f1.bones[4].b,-s45*0.5f,1e-3); CHECK_NEAR(f1.bones[4].d,c45*0.5f,1e-3);
    }
    // 3) Post-constraint override beats active IK on "arm" AND propagates to child "hand",
    //    plus simultaneous parent+child control hits both exact world targets.
    {
        Playback play;
        play.tracks[0].actions={{0,"move"}};
        // Move "arm" (constrained by arm_ik to point +X toward target=(30,0)) up to (10,20) rotated +90 deg.
        play.bones={{"arm",Curve(1),Curve(SA_BONE_TAKEOVER),
            [](const Timeline&,double,int m){return SaBoneControl{0,m,10.f,20.f,0.f,-1.f,1.f,0.f,0.f};}}};
        Timeline tl(rig,play);
        auto f=player.sample(tl,0,SA_POSE);
        CHECK_NEAR(f.bones[1].x,10.,1e-3); CHECK_NEAR(f.bones[1].y,20.,1e-3);
        CHECK_NEAR(f.bones[1].a,0.,1e-3); CHECK_NEAR(f.bones[1].c,1.,1e-3);
        // Child "hand" has local x=20, so with arm rotated 90 deg at (10,20), hand MUST be at (10, 40)!
        CHECK_NEAR(f.bones[2].x,10.,1e-3); CHECK_NEAR(f.bones[2].y,40.,1e-3);
        // Now also override child "hand" directly to world (50, 60) unrotated!
        play.bones.push_back({"hand",Curve(1),Curve(SA_BONE_TAKEOVER),
            [](const Timeline&,double,int m){return SaBoneControl{0,m,50.f,60.f,1.f,0.f,0.f,1.f,0.f};}});
        Timeline tl2(rig,play);
        auto f2=player.sample(tl2,0,SA_POSE);
        CHECK_NEAR(f2.bones[1].x,10.,1e-3); CHECK_NEAR(f2.bones[1].y,20.,1e-3);
        CHECK_NEAR(f2.bones[2].x,50.,1e-3); CHECK_NEAR(f2.bones[2].y,60.,1e-3);
        CHECK_NEAR(f2.bones[2].a,1.,1e-3); CHECK_NEAR(f2.bones[2].d,1.,1e-3);
        // A collapsed parent has no inverse. A fully controlled child still has its own world pose.
        play.bones[0].pose=[](const Timeline&,double,int m){return SaBoneControl{0,m,10,20,0,0,0,1,0};};
        std::reverse(play.bones.begin(),play.bones.end());
        auto collapsed=player.sample(Timeline(rig,play),.5,SA_POSE);
        CHECK_NEAR(collapsed.bones[2].x,50.,1e-3); CHECK_NEAR(collapsed.bones[2].y,60.,1e-3);
        CHECK_NEAR(collapsed.bones[2].a,1.,1e-3); CHECK_NEAR(collapsed.bones[2].d,1.,1e-3);
    }
    // 4) Additive IK preserves neutral animation, smoothly drives both active and mix=0 constraints,
    //    propagates nested targets, survives TransformConstraint-locked targets, and supports takeover.
    {
        Asset ikAsset;
        ikAsset.header={version,tag,false};
        std::string constraints=version>=Version::v43
            ? R"("constraints":[
                {"name":"leg_ik","type":"ik","order":0,"bones":["thigh","shin"],"target":"leg_target","mix":1},
                {"name":"foot_ik","type":"ik","order":1,"bones":["foot"],"target":"foot_target","mix":1},
                {"name":"aim_ik","type":"ik","order":2,"bones":["arm"],"target":"aim_target","mix":0},
                {"name":"lock_tc","type":"transform","order":3,"bones":["tc_target"],"source":"tc_anchor",
                 "properties":{"x":{"to":{"x":{"max":100}}},"y":{"to":{"y":{"max":100}}}},"mixX":1,"mixY":1},
                {"name":"tc_ik","type":"ik","order":4,"bones":["tc_bone"],"target":"tc_target","mix":1}
              ])"
            : std::string(R"("ik":[
                {"name":"leg_ik","order":0,"bones":["thigh","shin"],"target":"leg_target","mix":1},
                {"name":"foot_ik","order":1,"bones":["foot"],"target":"foot_target","mix":1},
                {"name":"aim_ik","order":2,"bones":["arm"],"target":"aim_target","mix":0},
                {"name":"tc_ik","order":4,"bones":["tc_bone"],"target":"tc_target","mix":1}
              ],"transform":[)")+(version>=Version::v40
                ? R"({"name":"lock_tc","order":3,"bones":["tc_target"],"target":"tc_anchor","mixX":1,"mixY":1,"mixRotate":0,"mixScaleX":0,"mixShearY":0}])"
                : R"({"name":"lock_tc","order":3,"bones":["tc_target"],"target":"tc_anchor","translateMix":1,"rotateMix":0,"scaleMix":0,"shearMix":0}])");
        std::string ikJson=R"({"skeleton":{"spine":")"+tag+R"("},
          "bones":[
            {"name":"root"},
            {"name":"thigh","parent":"root","x":0,"y":40,"length":25},
            {"name":"shin","parent":"thigh","x":25,"y":0,"length":25},
            {"name":"foot","parent":"shin","x":25,"y":0,"length":10},
            {"name":"leg_target","parent":"root","x":0,"y":10},
            {"name":"foot_target","parent":"leg_target","x":10,"y":0},
            {"name":"arm","parent":"root","x":0,"y":60,"length":20},
            {"name":"aim_target","parent":"root","x":0,"y":90},
            {"name":"tc_anchor","parent":"root","x":30,"y":0},
            {"name":"tc_target","parent":"root","x":0,"y":0},
            {"name":"tc_bone","parent":"root","x":0,"y":0,"length":20},
            {"name":"tc_child","parent":"tc_bone","x":20,"y":0}
          ],
          )"+constraints+R"(,
          "skins":)"+skins+R"(,
          "animations":{
            "walk":{"bones":{"leg_target":{"translate":[{"time":0,"x":0,"y":0},{"time":1,"x":20,"y":10}]}}}
          }})";
        ikAsset.bytes.assign(ikJson.begin(),ikJson.end());
        ikAsset.bytes.push_back(0);
        auto ikSrc=std::make_shared<Source>(std::move(ikAsset));
        auto& ikRig=ikSrc->rig();
        CHECK(ikRig.ik.front().bones==std::vector<int>({1,2}));
        CHECK(ikRig.transform.front().bones==std::vector<int>{9});
        auto ikPlayer=ikSrc->checkout();
        Playback basePlay;
        basePlay.tracks[0].actions={{0,"walk"}};
        basePlay.tracks[0].loop=0;
        Timeline baseTl(ikRig,basePlay);
        auto base1=ikPlayer.sample(baseTl,1.0,SA_POSE);
        float baseArm1A=base1.bones[6].a, baseArm1C=base1.bones[6].c;
        float baseLegX=base1.bones[4].x, baseLegY=base1.bones[4].y;
        float baseFootX=base1.bones[5].x, baseFootY=base1.bones[5].y;
        // Baseline: lock_tc pins tc_target to (30,0), so tc_bone points +X and tc_child is at (20,0).
        CHECK_NEAR(base1.bones[9].x,30.f,1e-3); CHECK_NEAR(base1.bones[9].y,0.f,1e-3);
        CHECK_NEAR(base1.bones[10].a,1.f,1e-3); CHECK_NEAR(base1.bones[10].c,0.f,1e-3);
        CHECK_NEAR(base1.bones[11].x,20.f,1e-3); CHECK_NEAR(base1.bones[11].y,0.f,1e-3);
        auto controlled=basePlay;
        controlled.constraints={{"lock_tc",false,Curve({{0,0},{1,1}})}};
        Timeline weighted(ikRig,controlled);
        CHECK_NEAR(ikPlayer.sample(weighted,.5,SA_POSE).bones[9].x,15.f,1e-3);
        CHECK_NEAR(ikPlayer.sample(weighted,0,SA_POSE).bones[9].x,0.f,1e-3);
        base1=ikPlayer.sample(baseTl,1,SA_POSE);
        CHECK_NEAR(base1.bones[9].x,30.f,1e-3);
        // Bind all IKs in additive mode with neutral (NaN) -> pose at every frame is identical.
        auto nan=std::numeric_limits<float>::quiet_NaN();
        Playback addNeutral=basePlay;
        addNeutral.iks={
            {"leg_ik",Curve(1),Curve(SA_BONE_ADDITIVE),[nan](const Timeline&,double,int){return std::make_pair(nan,nan);}},
            {"foot_ik",Curve(1),Curve(SA_BONE_ADDITIVE),[nan](const Timeline&,double,int){return std::make_pair(nan,nan);}},
            {"aim_ik",Curve(1),Curve(SA_BONE_ADDITIVE),[nan](const Timeline&,double,int){return std::make_pair(nan,nan);}},
            {"tc_ik",Curve(1),Curve(SA_BONE_ADDITIVE),[nan](const Timeline&,double,int){return std::make_pair(nan,nan);}}
        };
        auto fNeutral1=ikPlayer.sample(Timeline(ikRig,addNeutral),1.0,SA_POSE);
        CHECK_NEAR(fNeutral1.bones[4].x,baseLegX,1e-4); CHECK_NEAR(fNeutral1.bones[4].y,baseLegY,1e-4);
        CHECK_NEAR(fNeutral1.bones[6].a,baseArm1A,1e-4); CHECK_NEAR(fNeutral1.bones[6].c,baseArm1C,1e-4);
        CHECK_NEAR(fNeutral1.bones[10].a,1.f,1e-4); CHECK_NEAR(fNeutral1.bones[10].c,0.f,1e-4);
        // Move active leg_ik + nested foot_ik, mix=0 aim_ik, and TransformConstraint-locked tc_ik in additive mode.
        Playback addMoved=basePlay;
        addMoved.iks={
            {"foot_ik",Curve(1),Curve(SA_BONE_ADDITIVE),[](const Timeline&,double,int){return std::make_pair(2.f,4.f);}},
            {"leg_ik",Curve(1),Curve(SA_BONE_ADDITIVE),[](const Timeline&,double,int){return std::make_pair(5.f,-3.f);}},
            {"aim_ik",Curve(1),Curve(SA_BONE_ADDITIVE),[](const Timeline&,double,int){return std::make_pair(0.f,20.f);}},
            {"tc_ik",Curve(1),Curve(SA_BONE_ADDITIVE),[](const Timeline&,double,int){return std::make_pair(-30.f,30.f);}}
        };
        auto fMoved1=ikPlayer.sample(Timeline(ikRig,addMoved),1.0,SA_POSE);
        // leg_target = animated (20, 20) + (5, -3) = (25, 17).
        CHECK_NEAR(fMoved1.bones[4].x,baseLegX+5.f,1e-3); CHECK_NEAR(fMoved1.bones[4].y,baseLegY-3.f,1e-3);
        // foot_target = animated (30, 20) + parent delta (5, -3) + own delta (2, 4) = (37, 21)!
        CHECK_NEAR(fMoved1.bones[5].x,baseFootX+7.f,1e-3); CHECK_NEAR(fMoved1.bones[5].y,baseFootY+1.f,1e-3);
        // mix=0 aim_ik starts from arm's animated tip (20, 60) + (0, 20) = (20, 80) -> arm rotates smoothly to +45 deg!
        CHECK_NEAR(fMoved1.bones[6].a,0.707107f,1e-3); CHECK_NEAR(fMoved1.bones[6].c,0.707107f,1e-3);
        // tc_ik's target was locked by lock_tc to (30,0), post-pass moves it to (0,30) -> tc_bone points +Y, tc_child=(0,20)!
        CHECK_NEAR(fMoved1.bones[9].x,0.f,1e-3); CHECK_NEAR(fMoved1.bones[9].y,30.f,1e-3);
        CHECK_NEAR(fMoved1.bones[10].a,0.f,1e-3); CHECK_NEAR(fMoved1.bones[10].c,1.f,1e-3);
        CHECK_NEAR(fMoved1.bones[11].x,0.f,1e-3); CHECK_NEAR(fMoved1.bones[11].y,20.f,1e-3);
        // Partial weight (50%) on mix=0 aim_ik additive blends cleanly to +22.5 deg.
        Playback addHalf=basePlay;
        addHalf.iks={{"aim_ik",Curve(.5),Curve(SA_BONE_ADDITIVE),[](const Timeline&,double,int){return std::make_pair(0.f,20.f);}}};
        auto fHalf=ikPlayer.sample(Timeline(ikRig,addHalf),0,SA_POSE);
        CHECK_NEAR(fHalf.bones[6].a,std::cos(22.5*3.14159265358979/180.),1e-3);
        CHECK_NEAR(fHalf.bones[6].c,std::sin(22.5*3.14159265358979/180.),1e-3);
        // Switch aim_ik to takeover toward (0, 90): 50% -> +45 deg, 100% -> +90 deg.
        Playback takeAim=basePlay;
        takeAim.iks={
            {"aim_ik",Curve(.5),Curve(SA_BONE_TAKEOVER),[](const Timeline&,double,int){return std::make_pair(0.f,90.f);}}
        };
        auto fAimHalf=ikPlayer.sample(Timeline(ikRig,takeAim),0,SA_POSE);
        CHECK_NEAR(fAimHalf.bones[6].a,0.707107f,1e-3); CHECK_NEAR(fAimHalf.bones[6].c,0.707107f,1e-3);
        takeAim.iks[0].mix=Curve(1);
        auto fAim=ikPlayer.sample(Timeline(ikRig,takeAim),0,SA_POSE);
        CHECK_NEAR(fAim.bones[6].a,0.f,1e-3); CHECK_NEAR(fAim.bones[6].c,1.f,1e-3);
    }
}

static void betaJsonFields() {
    auto load=[](const std::string& json) {
        auto asset=fixture();
        asset.bytes.assign(json.begin(),json.end());
        asset.header=identify(asset.bytes.data(),asset.bytes.size());
        asset.bytes.push_back(0);
        return std::make_shared<Source>(std::move(asset));
    };
    auto tint=load(R"({"skeleton":{"spine":"4.0.05-beta"},"bones":[{"name":"root"}],
        "slots":[{"name":"slot","bone":"root","attachment":"tile01"}],
        "skins":[{"name":"default","attachments":{"slot":{"tile01":{"width":8,"height":8}}}}],
        "animations":{"tint":{"slots":{"slot":{"color":[{"color":"ff0000ff"},{"time":1,"color":"ffffffff"}]}}}}})");
    Playback play;
    play.tracks[0].actions={{0,"tint"}};
    auto player=tint->checkout();
    auto frame=player.sample(Timeline(tint->rig(),play),0);
    CHECK(frame.draw_count==1 && frame.draws[0].light.g==0);

    auto shared=load(R"({"skeleton":{"spine":"4.0.05-beta"},
        "bones":[{"name":"root"},{"name":"tip","parent":"root"}],
        "transform":[{"name":"follow","bones":["tip"],"target":"root","x":20,"y":40,"translateMix":0.25}]})");
    auto sharedPlayer=shared->checkout();
    auto base=sharedPlayer.sample(Timeline(shared->rig(),{}),0,SA_POSE);
    CHECK_NEAR(base.bones[1].x,5,1e-5);
    CHECK_NEAR(base.bones[1].y,10,1e-5);

    auto inherit=load(R"({"skeleton":{"spine":"4.2.32-beta"},"bones":[{"name":"root","scaleX":2},
        {"name":"child","parent":"root","transform":"onlyTranslation"}],
        "slots":[{"name":"folder/slot","bone":"child"}],
        "skins":[{"name":"default","attachments":{"slot":{"tile01":{"width":8,"height":8}}}}],
        "animations":{"show":{"slots":{"slot":{"attachment":[{"name":"tile01"},{"time":1}]}}}}})");
    play.tracks[0].actions={{0,"show"}};
    auto child=inherit->checkout();
    auto shown=child.sample(Timeline(inherit->rig(),play),0);
    CHECK(shown.draw_count==1 && shown.bone_count==2);
    CHECK_NEAR(shown.bones[1].a,1,1e-5);
    expectError([&]{
        load(R"({"skeleton":{"spine":"4.2.32-beta"},"bones":[{"name":"root"}],
            "slots":[{"name":"a/slot","bone":"root"},{"name":"b/slot","bone":"root"}],
            "skins":[{"name":"default","attachments":{"slot":{"tile01":{"width":8,"height":8}}}}]})");
    },"Slot not found");

    auto linked=load(R"({"skeleton":{"spine":"4.3.29-beta"},"bones":[{"name":"root"}],
        "slots":[{"name":"slot","bone":"root","attachment":"tile02"}],
        "skins":[{"name":"default","attachments":{"slot":{
          "tile01":{"type":"mesh","uvs":[0,0,1,0,0,1],"triangles":[0,1,2],"vertices":[0,0,8,0,0,8],"hull":3},
          "tile02":{"type":"linkedmesh","parent":"tile01"}}}}]})");
    CHECK(linked->checkout().sample(Timeline(linked->rig(),{}),0).vertex_count==3);
}

int SAE_MAIN {
    return runTest([&]{
        betaJsonFields();
        dynamicControls(Version::v38,"3.8.99");
        dynamicControls(Version::v42,"4.2.43");
        sliderSource(Version::v43,"4.3.0",false);
        sliderSource(Version::v50,"5.0.0",false);
        sliderSource(Version::v50,"5.0.0",true);
        dynamicControls(Version::v43,"4.3.0");
        dynamicControls(Version::v50,"5.0.0");
        transformMix();
        arbitraryBoneControl(Version::v35,"3.5.51");
        arbitraryBoneControl(Version::v36,"3.6.32");
        arbitraryBoneControl(Version::v37,"3.7.90");
        arbitraryBoneControl(Version::v38,"3.8.99");
        arbitraryBoneControl(Version::v40,"4.0.31");
        arbitraryBoneControl(Version::v41,"4.1.17");
        arbitraryBoneControl(Version::v42,"4.2.43");
        arbitraryBoneControl(Version::v43,"4.3.0");
        arbitraryBoneControl(Version::v50,"5.0.0");
        additive(Version::v35,"3.5.51");
        additive(Version::v36,"3.6.32");
        additive(Version::v38,"3.8.99");
        for (bool weighted:{false,true}) {
            additiveMesh(Version::v35,"3.5.51",weighted);
            additiveMesh(Version::v36,"3.6.32",weighted);
        }
        physicsCut(Version::v42,"4.2.43");
        physicsCut(Version::v43,"4.3.0");
        physicsCut(Version::v50,"5.0.0");
        cycleWarmup(Version::v42,"4.2.43");
        cycleWarmup(Version::v43,"4.3.0");
        cycleWarmup(Version::v50,"5.0.0");
        for (int cycles:{0,2}) {
            dormantSpring(Version::v42,"4.2.43",cycles);
            dormantSpring(Version::v43,"4.3.0",cycles);
            dormantSpring(Version::v50,"5.0.0",cycles);
        }
#define SAE_LINE(id, line) atlasRotation(Version::v##id,line ".0");
#include "sae/versions.inc"
#undef SAE_LINE
        sequenceAndPoints();
        Asset legacy;
        legacy.header={Version::v38,"3.8.99",false};
        const char json[]=R"({"skeleton":{"spine":"3.8.99"},
            "bones":[{"name":"root","skin":false},{"name":"sword","parent":"root","skin":true}],
            "skins":[{"name":"default"},{"name":"weapon","bones":["sword"]}]})";
        legacy.bytes.assign(json,json+sizeof(json));
        auto emptySkin=std::make_shared<Source>(std::move(legacy));
        CHECK(emptySkin->rig().skins.at(0)=="default");
        {
            auto player=emptySkin->checkout();
            Playback play;
            auto base=player.sample(Timeline(emptySkin->rig(),play),0,SA_POSE);
            CHECK(base.bone_count==2 && base.bones[0].active && !base.bones[1].active);
            play.skins={"weapon"};
            CHECK(player.sample(Timeline(emptySkin->rig(),play),0,SA_POSE).bones[1].active);
        }
        {
            // Spine 3.8.75 uses the same JSON/binary format as other 3.8 exports.
            const char json75[]=R"({"skeleton":{"spine":"3.8.75"},"bones":[{"name":"root"}],"skins":[{"name":"default"}]})";
            Asset a75Json;
            a75Json.header=identify(reinterpret_cast<const uint8_t*>(json75),sizeof(json75)-1);
            CHECK(a75Json.header.version==Version::v38 && a75Json.header.tag=="3.8.75" && !a75Json.header.binary);
            a75Json.bytes.assign(json75,json75+sizeof(json75));
            auto s75Json=std::make_shared<Source>(std::move(a75Json));
            CHECK(s75Json->rig().bones.size()==1 && s75Json->rig().bones[0].name=="root");

            std::vector<uint8_t> bin75{
                0x01,0x07,'3','.','8','.','7','5', // hash="", version="3.8.75"
                0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, // x,y,width,height
                0,0, // nonessential=false, numStrings=0
                1,5,'r','o','o','t', // 1 root bone
                0,0,0,0, 0,0,0,0, 0,0,0,0, 0x3f,0x80,0,0, 0x3f,0x80,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, // transforms
                0,0, // transformMode=Normal, skinRequired=false
                0,0,0,0, 0,0, 0,0 // slots, ik, transform, path, defaultSkin, skins, events, animations
            };
            Asset a75Bin;
            a75Bin.header=identify(bin75.data(),bin75.size());
            CHECK(a75Bin.header.version==Version::v38 && a75Bin.header.tag=="3.8.75" && a75Bin.header.binary);
            bin75.push_back(0);
            a75Bin.bytes=std::move(bin75);
            auto s75Bin=std::make_shared<Source>(std::move(a75Bin));
            CHECK(s75Bin->rig().bones.size()==1 && s75Bin->rig().bones[0].name=="root");
            // Every supported major.minor line accepts arbitrary patch tags (X.Y, X.Y.0, X.Y.1, X.Y-beta).
            for (const char* line:{"3.5","3.6","3.7","3.8","4.0","4.1","4.2","4.3","5.0"}) {
                for (std::string suffix:{"",".0",".1","-beta"}) {
                    std::string tag=std::string(line)+suffix;
                    std::string text=R"({"skeleton":{"spine":")"+tag+R"("},"bones":[{"name":"root"}]})";
                    Asset a;
                    a.header=identify(reinterpret_cast<const uint8_t*>(text.data()),text.size());
                    CHECK(a.header.line()==line && a.header.tag==tag && !a.header.binary);
                    a.bytes.assign(text.begin(),text.end());
                    a.bytes.push_back(0);
                    auto s=std::make_shared<Source>(std::move(a));
                    CHECK(s->rig().bones.size()==1 && s->rig().bones[0].name=="root");
                }
            }
        }
        {
            // Verify openSource reuses auto-paired cache entries for explicit AE links,
            // respects replaced/missing links, and deduplicates concurrent cold loads.
            purgeSources();
            auto dir=fs::temp_directory_path()/L"sae_test_engine_cache";
            fs::remove_all(dir);
            fs::create_directories(dir);
            std::vector<uint8_t> red{255,0,0,255},blue{0,0,255,255};
            auto png=dir/L"tile.png",altPng=dir/L"alt.png";
            writePng(png,1,1,red.data());
            writePng(altPng,1,1,blue.data());
            auto atlas=dir/L"rig.atlas";
            std::ofstream(atlas,std::ios::binary)
                << "\ntile.png\nsize: 1,1\nformat: RGBA8888\nfilter: Linear,Linear\nrepeat: none\n"
                   "tile\n  rotate: false\n  xy: 0, 0\n  size: 1, 1\n  orig: 1, 1\n  offset: 0, 0\n  index: -1\n";
            auto rigFile=dir/L"rig.json";
            std::ofstream(rigFile,std::ios::binary)
                << R"({"skeleton":{"spine":"3.8.99"},"bones":[{"name":"root"}],)"
                   R"("slots":[{"name":"s","bone":"root","attachment":"tile"}],)"
                   R"("skins":[{"name":"default","attachments":{"s":{"tile":{"width":1,"height":1}}}}]})";
            auto s1=openSource(rigFile,1);
            size_t mem1=cachedBytes();
            AssetLinks explicitLinks{atlas,{{"tile.png",png}}};
            auto s2=openSource(rigFile,1,explicitLinks);
            CHECK(s1==s2 && cachedBytes()==mem1);
#ifdef _WIN32
            // Case-insensitive path match on Windows.
            auto upperPath=rigFile.wstring();
            for (auto& c : upperPath) if (c>=L'a' && c<=L'z') c-=32;
            CHECK(openSource(fs::path(upperPath),1,explicitLinks)==s1);
#else
            // Case-sensitive APFS volumes can contain both names.
            auto upperPath=dir/"RIG.JSON";
            if (!fs::exists(upperPath)) {
                fs::copy_file(rigFile,upperPath);
                CHECK(openSource(upperPath,1,explicitLinks)!=s1);
            }
#endif
            // Replacing a linked texture must miss and load the new pixels.
            AssetLinks replaced{atlas,{{"tile.png",altPng}}};
            auto s3=openSource(rigFile,1,replaced);
            CHECK(s3!=s1 && s3->asset().textures[0].rgba==blue);
            // Missing linked texture still caches cleanly without per-frame reloads.
            AssetLinks missing{atlas,{{"tile.png",dir/L"gone.png"}}};
            auto s4=openSource(rigFile,1,missing);
            CHECK(s4==openSource(rigFile,1,missing) && !s4->asset().missing.empty());
            CHECK(s4->rig().slots[0].missingImage);
            CHECK(s4->checkout().sample(Timeline(s4->rig(),{}),0).draw_count==0);
            writePng(dir/L"gone.png",1,1,red.data());
            auto restored=openSource(rigFile,2,missing);
            CHECK(!restored->rig().slots[0].missingImage && restored->rig().missing.empty());
            CHECK(restored->checkout().sample(Timeline(restored->rig(),{}),0).draw_count==1);
            // Concurrent cold loads of the same key return the exact same Source.
            purgeSources();
            std::vector<std::future<std::shared_ptr<Source>>> futs;
            for (int i=0;i<6;++i)
                futs.push_back(std::async(std::launch::async,[&]{ return openSource(rigFile,1,explicitLinks); }));
            auto first=futs[0].get();
            for (size_t i=1;i<futs.size();++i) CHECK(futs[i].get()==first);
            auto projects=fs::path(__FILE__).parent_path()/"projects";
            // Early 4.0 betas store four controls per curve and a single
            // translation mix for both axes. The fixture uses mix = t^3.
            auto beta=openSource(projects/"compat"/"4.0-beta-mix.spine");
            Playback follow;
            follow.tracks[0].actions={{0,"follow"}};
            auto betaPlayer=beta->checkout();
            auto pose=betaPlayer.sample(Timeline(beta->rig(),follow),.5,SA_POSE);
            CHECK(pose.bone_count==2 && beta->rig().bones[1].name=="tip");
            CHECK_NEAR(pose.bones[1].x,4.f,.001f);
            CHECK_NEAR(pose.bones[1].y,9.f,.001f);
            auto pair=projects/"multi"/"pair.spine";
            CHECK(projectSkeletons(pair)==std::vector<std::string>({"kite","星星"}));
            AssetLinks kite,star;
            kite.skeleton="kite";
            star.skeleton="星星";
            auto other=std::async(std::launch::async,[&]{return openSource(pair,1,star);});
            auto a=openSource(pair,1,kite);
            auto b=other.get();
            CHECK(a!=b && a->asset().revision!=b->asset().revision);
            CHECK(openSource(pair,1,kite)==a && openSource(pair,1,star)==b);
            CHECK(a->rig().actions.at(0).name=="glide" && b->rig().actions.at(0).name=="旋转");
            CHECK(a->rig().missing.empty() && b->rig().missing.empty());
            for (auto& tex:a->asset().textures) kite.images[tex.key]=tex.path;
            CHECK(openSource(pair,1,kite)==a);
            auto named=dir/"kite.spine";
            fs::copy_file(pair,named);
            auto implicit=openSource(named);
            CHECK(implicit->asset().skeleton=="kite" && openSource(named)==implicit);
            auto priorStar=openSource(named,1,star);
            fs::copy_file(projects/"multi"/"reverse.spine",named,fs::copy_options::overwrite_existing);
            CHECK(projectSkeletons(named)==std::vector<std::string>({"星星","kite"}));
            auto reordered=openSource(named,1,star);
            CHECK(reordered!=priorStar && reordered->rig().actions.at(0).name=="旋转");
            CHECK(openSource(named)->rig().actions.at(0).name=="glide");
            fs::copy_file(projects/"3.7-anim.spine",named,fs::copy_options::overwrite_existing);
            expectError([&]{openSource(named,1,star);},"星星");
            // Save a different editor project to the same path without purging
            // the cache. Existing players must retain the old graph.
            fs::copy(projects/"images",dir/"images",fs::copy_options::recursive);
            auto project=dir/L"rig.spine";
            fs::copy_file(projects/"3.7-anim.spine",project);
            auto old=openSource(project);
            CHECK(old->rig().slots.size()==1 && openSource(project)==old);
            auto player=old->checkout();
            Playback motion;
            motion.tracks[0].actions={{0,"slide"}};
            Timeline tl(old->rig(),motion);
            CHECK_NEAR(player.sample(tl,0.5).bones[1].x,55.5f,.001);
            fs::copy_file(projects/"4.3-multi.spine",project,fs::copy_options::overwrite_existing);
            auto saved=openSource(project);
            CHECK(saved!=old && saved->rig().slots.size()==2 && saved->rig().missing.empty());
            CHECK_NEAR(player.sample(tl,0.25).bones[1].x,30.75f,.001);
            purgeSources();
            fs::remove_all(dir);
        }
        if (argc<2) return;
        auto root=fs::path(argv[1]);
        // The binary and JSON loaders store edge offsets differently on legacy lines.
        auto meshEdges=[](const fs::path& file) {
            auto src=openSource(file);
            auto player=src->checkout();
            auto pose=player.sample(Timeline(src->rig(),Playback{}),0,SA_MESH_GUIDES);
            std::vector<std::pair<uint32_t,uint32_t>> edges;
            for (uint32_t i=0;i<pose.mesh_edge_count;++i) {
                auto e=pose.mesh_edges[i];
                edges.emplace_back(e.a,e.b);
            }
            return edges;
        };
        for (auto line:{"3.5","3.6","3.7","3.8","4.0","4.1","4.2","4.3","5.0"}) {
            auto file=root/line/"spineboy__export"/(std::string(line)=="3.5"?"spineboy-mesh":"spineboy-pro");
            auto jsonEdges=meshEdges(file.replace_extension(".json"));
            CHECK(!jsonEdges.empty() && jsonEdges==meshEdges(file.replace_extension(".skel")));
        }
        Playback playback;
        playback.tracks[0].actions={{0,"idle"},{.1,"walk"},{.2,"run"}};
        playback.tracks[1].actions={{1,"shoot"}};
        playback.tracks[1].weight=.4;
        auto boy=root/L"3.8/spineboy__export/spineboy-pro.json";
        exercise(boy,playback,64);
        auto source=openSource(boy);
        auto& rig=source->rig();
        CHECK(!rig.bones[0].rgba && rig.bones[2].rgba==0xff3f00ff);
        auto binary=openSource(root/L"3.8/spineboy__export/spineboy-pro.skel");
        CHECK(binary->rig().bones[2].rgba==rig.bones[2].rgba);
        {
            // Full 3.8 binary skeleton tagged 3.8.75 must load and sample identically.
            auto asset75=binary->asset();
            const std::string from="3.8.55",to="3.8.75";
            auto it=std::search(asset75.bytes.begin(),asset75.bytes.end(),from.begin(),from.end());
            CHECK(it!=asset75.bytes.end());
            std::copy(to.begin(),to.end(),it);
            asset75.header=identify(asset75.bytes.data(),asset75.bytes.size()-1);
            CHECK(asset75.header.version==Version::v38 && asset75.header.tag=="3.8.75" && asset75.header.binary);
            auto src75=std::make_shared<Source>(std::move(asset75));
            CHECK(src75->rig().bones.size()==binary->rig().bones.size() &&
                  src75->rig().actions.size()==binary->rig().actions.size());
            auto fOrig=binary->checkout().sample(Timeline(binary->rig(),playback),.35);
            auto f75=src75->checkout().sample(Timeline(src75->rig(),playback),.35);
            CHECK(f75.draw_count>0 && f75.draw_count==fOrig.draw_count && f75.vertex_count==fOrig.vertex_count);
        }
        CHECK(rig.ik.size()==7 && rig.transform.size()==7 && rig.physics.empty());
        CHECK(std::find(rig.events.begin(),rig.events.end(),"footstep")!=rig.events.end());
        Playback footstep;
        footstep.tracks[0].rate=1.2;
        footstep.tracks[0].actions={{0,"walk"},{.5,"run"}};
        auto hits=Timeline(rig,footstep).markers(0,2);
        CHECK(hits.size()>=6 && hits[0].name=="footstep");
        exercise(root/L"4.2/spineboy__export/spineboy-pro.json",playback,67);
        exercise(root/L"4.2/spineboy__export/spineboy-pro.skel",playback,67);
        CHECK(cachedBytes()>0);
        purgeSources();
        CHECK(cachedBytes()==0);
    });
}
