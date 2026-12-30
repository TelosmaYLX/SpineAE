#include "check.h"
#include "fixture.h"
#include <spine/spine.h>
#if SAE_VERSION == 50
#include <spine/ShapeAttachment.h>
#include <future>
#include <set>

static void concurrentAttachments() {
    using Batch=std::vector<std::pair<int,int>>;
    std::future<Batch> workers[8];
    for (auto& worker:workers) worker=std::async(std::launch::async,[] {
        Batch result(2048);
        for (auto& entry:result) {
            spine::ShapeAttachment shape("test");
            entry={shape.getId(),shape.getVersion()};
        }
        return result;
    });
    std::set<int> ids,versions;
    for (auto& worker:workers) for (auto [id,version]:worker.get()) {
        CHECK(ids.insert(id).second);
        CHECK(versions.insert(version).second);
    }
}
#endif

using namespace sae;

// Drive one official skeleton through every tick. No per-frame reconstruction,
// adapter, history snapshots, or hard-cut special handling on this path.
static void comparePlayback(double overlap,bool driven=false,bool keyed=false) {
    constexpr auto version=Version(SAE_VERSION);
    std::string tag=std::to_string(SAE_VERSION/10)+"."+std::to_string(SAE_VERSION%10)+".0";
    auto json=springJson(version,tag);
    if (keyed) json.insert(json.find("\"inertia\""),"\"mix\":0.75,");
    const char page[]="shape.png\nsize: 2,1\nfilter: Nearest,Nearest\ntile01\n  bounds: 0,0,1,1\n";
    spine::Atlas atlas(page,sizeof(page)-1,"",nullptr,false);
#if SAE_VERSION >= 43
    spine::SkeletonJson reader(atlas);
    std::unique_ptr<spine::SkeletonData> data(reader.readSkeletonData(json.c_str()));
    CHECK(data);
    spine::Skeleton skeleton(*data);
    spine::AnimationStateData config(*data);
    spine::AnimationState state(config);
#else
    spine::SkeletonJson reader(&atlas);
    std::unique_ptr<spine::SkeletonData> data(reader.readSkeletonData(json.c_str()));
    CHECK(data);
    spine::Skeleton skeleton(data.get());
    spine::AnimationStateData config(data.get());
    spine::AnimationState state(&config);
#endif
    config.setMix("travel","shift",float(overlap));
    // Same skeleton and bone timelines. Only the plugin input has a
    // reset and zero mix at the cut, plus a conflicting overlay weight.
    // The independent reference spring runs continuously at setup mix.
    if (keyed) keySpringCut(json);
    auto asset=fixture();
    asset.header={version,tag,false};
    asset.bytes.assign(json.begin(),json.end());
    asset.bytes.push_back(0);
    auto source=std::make_shared<Source>(std::move(asset));
    Playback play;
    play.repeatSequence=true;
    play.warmup=.1;
    play.tracks[0].actions={{0,"travel",-1,{.5+overlap,0}},{.5,"shift",-1,{1,0}}};
    play.tracks[1].actions={{.75,"turn",-1,{.5,0}}};
    auto movement=[](double t) {
        return SaMotion{float(3*std::sin(11*t)),float(2*std::cos(5*t)),float(4*std::cos(8*t)),13,-7};
    };
    if (driven) {
        play.motionRevision=42;
        play.motion=[&](const Timeline&,double from,double to) {
            CHECK_NEAR(to-from,1./SA_PHYSICS_HZ,1e-7);
            return movement(to);
        };
    }
    Timeline timeline(source->rig(),play);
    auto player=source->checkout();
    std::vector<SaMatrix> reference;
    auto check=[&](Player& p,int tick) {
        auto frame=p.sample(timeline,double(tick)/SA_PHYSICS_HZ,SA_POSE);
        auto& actual=frame.bones[1];
        auto& expected=reference[tick];
        if (std::abs(actual.x-expected.x)>.001 || std::abs(actual.c-expected.c)>.001)
            std::cerr<<"Tick "<<tick<<" official "<<expected.x<<","<<expected.c
                     <<" plugin "<<actual.x<<","<<actual.c<<std::endl;
        CHECK_NEAR(actual.x,expected.x,.001);
        CHECK_NEAR(actual.y,expected.y,.001);
        CHECK_NEAR(actual.a,expected.a,.001);
        CHECK_NEAR(actual.c,expected.c,.001);
        CHECK_NEAR(actual.b,expected.b,.001);
        CHECK_NEAR(actual.d,expected.d,.001);
    };
    constexpr int warm=SA_PHYSICS_HZ/10;
    state.setAnimation(0,"travel",false);
    for (int tick=-warm;tick<=180;++tick) {
        if (tick>0) state.update(1.f/SA_PHYSICS_HZ);
        int at=tick%90;
        if (at==0 && tick>0) state.setAnimation(0,"travel",false);
        if (at==30) state.setAnimation(0,"shift",false);
        if (at==45) state.setAnimation(1,"turn",false);
        if (at==75) state.setEmptyAnimation(1,0);
        skeleton.setTime(float(double(tick+warm)/SA_PHYSICS_HZ));
        if (driven && tick>0) {
            auto m=movement(double(tick)/SA_PHYSICS_HZ);
            skeleton.physicsRotate(m.pivot_x,m.pivot_y,m.degrees);
            skeleton.physicsTranslate(m.x,m.y);
        }
        state.apply(skeleton);
        skeleton.updateWorldTransform(tick==-warm?spine::Physics_Reset:spine::Physics_Update);
        if (tick<0) continue;
#if SAE_VERSION >= 43
        auto& spring=skeleton.getBones()[1]->getAppliedPose();
#else
        auto& spring=*skeleton.getBones()[1];
#endif
        reference.push_back({spring.getWorldX(),spring.getWorldY(),spring.getA(),spring.getB(),
                             spring.getC(),spring.getD(),1});
        check(player,tick);
    }
    if (keyed && !overlap) {
        std::vector<SaKey> keys;
        timeline.resolve(.5,.49,keys);
        CHECK(keys.size()==1 && keys.front().mix==0 && keys.front().local==0);
        play.continuousPhysics=false;
        Timeline authored(source->rig(),play);
        auto cut=player.sample(authored,.5,SA_POSE);
        CHECK_NEAR(cut.bones[0].x,90,.001);
        CHECK_NEAR(cut.bones[1].x,90,.001);
        CHECK(std::abs(reference[30].x-90)>5);
    }
    // AE can request frames out of order and on a second worker.
    auto worker=source->checkout();
    for (int tick:{120,30,31,121,89,90,91,44,45,74,75,76,179,0}) {
        check(worker,tick);
        check(player,tick);
    }
}
static void compareForces(bool editControl=false,int warm=0) {
    constexpr auto version=Version(SAE_VERSION);
    std::string tag=std::to_string(SAE_VERSION/10)+"."+std::to_string(SAE_VERSION%10)+".0";
    auto json=springJson(version,tag);
    const char page[]="shape.png\nsize: 2,1\nfilter: Nearest,Nearest\ntile01\n  bounds: 0,0,1,1\n";
    spine::Atlas atlas(page,sizeof(page)-1,"",nullptr,false);
#if SAE_VERSION >= 43
    spine::SkeletonJson reader(atlas);
    std::unique_ptr<spine::SkeletonData> data(reader.readSkeletonData(json.c_str()));
    CHECK(data);
    spine::Skeleton skeleton(*data);
    spine::AnimationStateData config(*data);
    spine::AnimationState state(config);
#else
    spine::SkeletonJson reader(&atlas);
    std::unique_ptr<spine::SkeletonData> data(reader.readSkeletonData(json.c_str()));
    CHECK(data);
    spine::Skeleton skeleton(data.get());
    spine::AnimationStateData config(data.get());
    spine::AnimationState state(&config);
#endif
    auto asset=fixture();
    asset.header={version,tag,false};
    asset.bytes.assign(json.begin(),json.end());
    asset.bytes.push_back(0);
    auto source=std::make_shared<Source>(std::move(asset));
    Playback play;
    play.tracks[0].actions={{0,"travel",-1,{2,0}}};
    play.warmup=double(warm)/SA_PHYSICS_HZ;
    play.wind=Curve({{0,warm?4.:0.},{.5,8}});
    play.gravity=Curve(-3);
    // AE supplies one serial for both callbacks. Edit the controller's path
    // after caching the old pose, then compare against uninterrupted playback.
    auto displacement=[](double t) {return float(40+15*std::sin(t*6));};
    auto controlled=[&](uint64_t serial,bool moved) {
        if (editControl) {
            play.motion=[](const Timeline&,double,double){return SaMotion{};};
            play.motionRevision=play.controlRevision=serial;
            play.bones={{"root",Curve(1),Curve(SA_BONE_ADDITIVE),[moved,displacement](const Timeline&,double t,int mode) {
                return SaBoneControl{0,mode,moved?displacement(t):0.f,0,0,1,1,0,0};
            }}};
        }
        return Timeline(source->rig(),play);
    };
    auto before=controlled(41,false);
    auto after=controlled(42,true);
    auto player=source->checkout();
    state.setAnimation(0,"travel",false);
    // During warm-up only the solver clock advances. The animated root and
    // keyed forces stay at their initial values until the first output frame.
    for (int tick=-warm;tick<=60;++tick) {
        double t=double(std::max(tick,0))/SA_PHYSICS_HZ;
        if (tick>0) state.update(1.f/SA_PHYSICS_HZ);
        skeleton.setTime(float(double(tick+warm)/SA_PHYSICS_HZ));
        state.apply(skeleton);
        if (editControl) {
            // Direct SDK path: apply the controller after animation, before physics.
#if SAE_VERSION >= 43
            auto& root=skeleton.getBones()[0]->getPose();
#else
            auto& root=*skeleton.getBones()[0];
#endif
            root.setX(root.getX()+displacement(t));
        }
        float w=float(play.wind.value(t)),g=float(play.gravity.value(t));
        auto& list=skeleton.getPhysicsConstraints();
        for (size_t i=0;i<list.size();++i) {
#if SAE_VERSION >= 43
            list[i]->getPose().setWind(list[i]->getData().getSetupPose().getWind()+w);
            list[i]->getPose().setGravity(list[i]->getData().getSetupPose().getGravity()+g);
#else
            list[i]->setWind(list[i]->getData().getWind()+w);
            list[i]->setGravity(list[i]->getData().getGravity()+g);
#endif
        }
        skeleton.updateWorldTransform(tick==-warm?spine::Physics_Reset:spine::Physics_Update);
        if (tick<0) continue;
#if SAE_VERSION >= 43
        auto& spring=skeleton.getBones()[1]->getAppliedPose();
#else
        auto& spring=*skeleton.getBones()[1];
#endif
        if (editControl && tick==31) player.sample(before,30./SA_PHYSICS_HZ,SA_POSE);
        auto frame=player.sample(after,t,SA_POSE);
        if (editControl && tick==31) CHECK(frame.restored_tick==-1);
        if (editControl && tick==32) CHECK(frame.restored_tick==warm+31);
        CHECK_NEAR(frame.bones[1].x,spring.getWorldX(),.002);
        CHECK_NEAR(frame.bones[1].y,spring.getWorldY(),.002);
        CHECK_NEAR(frame.bones[1].c,spring.getC(),.002);
        if (warm && !tick) {
            CHECK_NEAR(frame.bones[0].x,editControl?displacement(0):0,.002);
            CHECK(std::abs(frame.bones[1].x-frame.bones[0].x)>1);
            auto cold=play;
            cold.warmup=0;
            auto first=player.sample(Timeline(source->rig(),cold),0,SA_POSE);
            CHECK_NEAR(first.bones[1].x,first.bones[0].x,.002);
            frame=player.sample(after,0,SA_POSE);
            CHECK_NEAR(frame.bones[1].x,spring.getWorldX(),.002);
        }
        if (editControl) {
            CHECK_NEAR(frame.bones[0].x,60*t+displacement(t),.002);
        } else if (tick==60) {
            // With constant-speed travel the wind puts the spring ahead of the root.
            CHECK(frame.bones[1].x>frame.bones[0].x+1);
        }
    }
    if (editControl) {
        // Untracked UI overlay sampling (revision 0) must never reuse stale spring snapshots
        // when a bone control moves without a host state serial.
        auto untrackedBefore=controlled(0,false);
        auto untrackedAfter=controlled(0,true);
        auto refMoved=player.sample(after,.5,SA_POSE).bones[1];
        auto view=source->checkout(&untrackedBefore);
        auto idlePose=view.sample(untrackedBefore,.5,SA_POSE);
        auto idleBone=idlePose.bones[1];
        CHECK(idlePose.restored_tick==-1);
        auto movedPose=view.sample(untrackedAfter,.5,SA_POSE);
        CHECK(movedPose.restored_tick==-1);
        CHECK_NEAR(movedPose.bones[1].x,refMoved.x,.002);
        CHECK_NEAR(movedPose.bones[1].y,refMoved.y,.002);
        CHECK(std::abs(movedPose.bones[1].x-idleBone.x)>5);
    }
    // Takeover is evaluated after the spring, even when replaying cached frames out of order.
    play.bones={{"spring",Curve(1),Curve(SA_BONE_TAKEOVER),[](const Timeline&,double,int mode) {
        return SaBoneControl{0,mode,17,-9,0,-.8f,1.5f,0,0};
    }}};
    Timeline takeover(source->rig(),play);
    for (double at:{.5,1.,.25,.5}) {
        auto bone=player.sample(takeover,at,SA_POSE).bones[1];
        CHECK_NEAR(bone.x,17,.001); CHECK_NEAR(bone.y,-9,.001);
        CHECK_NEAR(bone.a,0,.001); CHECK_NEAR(bone.b,-.8,.001);
        CHECK_NEAR(bone.c,1.5,.001); CHECK_NEAR(bone.d,0,.001);
    }
}
#if SAE_VERSION == 42
static void betaPhysicsLimit() {
    const char page[]="shape.png\nsize: 2,1\nfilter: Nearest,Nearest\ntile01\n  bounds: 0,0,1,1\n";
    spine::Atlas atlas(page,sizeof(page)-1,"",nullptr,false);
    auto limit=[&](const char* version,bool explicitValue=false) {
        auto json=springJson(Version::v42,version);
        if (explicitValue) json.insert(json.find("\"inertia\""),"\"limit\":700,");
        spine::SkeletonJson reader(&atlas);
        std::unique_ptr<spine::SkeletonData> data(reader.readSkeletonData(json.c_str()));
        CHECK(data && data->getPhysicsConstraints().size()==1);
        return data->getPhysicsConstraints()[0]->getLimit();
    };
    CHECK(limit("4.2.32-beta")==500);
    CHECK(limit("4.2.43-beta")==500);
    CHECK(limit("4.2.43-beta",true)==700);
    CHECK(limit("4.2.61-beta")==5000);
    CHECK(limit("4.2.32")==5000);
}
#endif

int main() {
    return runTest([] {
#if SAE_VERSION == 42
        betaPhysicsLimit();
#endif
        comparePlayback(0);
        comparePlayback(.2);
        comparePlayback(0,true);
        comparePlayback(.2,true);
        comparePlayback(0,false,true);
        comparePlayback(0,true,true);
        comparePlayback(.2,true,true);
        compareForces();
        compareForces(true);
        compareForces(false,21);
        compareForces(true,SA_PHYSICS_HZ*60);
#if SAE_VERSION == 50
        concurrentAttachments();
#endif
    });
}
