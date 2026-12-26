#include "check.h"
#include "sae/time.h"
using namespace sae;

int main() {
    return runTest([]{
        Curve rate({{0,1},{2,3},{4,-1,Interpolation::hold},{5,0}});
        CHECK_NEAR(rate.integral(0,2),4,1e-12);
        CHECK_NEAR(rate.integral(1,3),4.5,1e-12);
        CHECK_NEAR(rate.integral(5,-1),-6,1e-12);
        CHECK_NEAR(rate.value(4.9),-1,1e-12);
        Curve ease({{0,0,Interpolation::bezier,0,0,.4,0},{1,2,Interpolation::linear,.4,0}});
        CHECK_NEAR(ease.value(.5),1,1e-10);
        CHECK_NEAR(ease.integral(0,1),1,1e-10);
        CHECK_NEAR(ease.integral(0,.5)+ease.integral(.5,1),1,1e-10);
        expectError([]{ Curve({{1,1},{1,2}}); },"递增");

        Rig rig;
        rig.actions={{"a",2,{{"hit",.5}}},{"b",1},{"c",3}};
        rig.skins={"red","blue"};
        Playback p;
        auto& t=p.tracks[0];
        t.actions={{0,"a"},{.1,"b"},{.2,"c"}};
        t.mix=.15; // Exercise interrupted manual transitions.
        t.rate=rate;
        p.skins={"blue"};
        Timeline tl(rig,p);
        {
            Rig slots=rig;
            slots.slots={{"a"},{"b"},{"c"}};
            auto play=p;
            play.hiddenKeys={{0,{"a"}},{1,{"b"}}};
            play.soloSlots={"b"};
            Timeline solo(slots,play);
            std::vector<int32_t> others{0,2};
            CHECK(solo.hiddenAt(0)==others && solo.hiddenAt(2)==std::vector<int32_t>{1});
            play.soloSlots={"a"};
            Timeline switched(slots,play);
            CHECK(switched.revision()!=solo.revision() && switched.hiddenAt(0)==std::vector<int32_t>{0} && switched.hiddenAt(2).front()==1);
            play.soloSlots={"a","b"};
            Timeline group(slots,play);
            CHECK(group.hiddenAt(0)==others && group.hiddenAt(2)==std::vector<int32_t>({1,2}));
            auto keyed=play;
            keyed.hiddenKeys={{0,{}},{1,{"a","b"}}};
            Timeline both(slots,keyed);
            CHECK(both.hiddenAt(0)==std::vector<int32_t>{2} && both.hiddenAt(1)==std::vector<int32_t>({0,1}));
            play.soloSlots.clear();
            Timeline normal(slots,play);
            CHECK(normal.hiddenAt(0)==std::vector<int32_t>{0} && normal.hiddenAt(2)==std::vector<int32_t>{1});
            play.soloSlots={"missing"};play.allowMissing=true;
            CHECK(Timeline(slots,play).hiddenAt(0)==normal.hiddenAt(0));
        }
        std::vector<SaKey> keys;
        {
            Playback six;
            for (auto& lane:six.tracks) lane.actions={{0,"a"}};
            Timeline stack(rig,six);
            stack.resolve(.5,0,keys);
            CHECK(keys.size()==6 && keys.back().track==5);
            auto hits=stack.markers(0,.75);
            CHECK(hits.size()==6 && hits.back().track==5);
            auto rev=stack.markerRevision(0,1);
            CHECK(rev!=stack.markerRevision(0,2));
            auto payload=rig;
            payload.actions.front().events.front().values.text="updated";
            CHECK(rev!=Timeline(payload,six).markerRevision(0,1));
            six.repeatSequence=true;
            for (auto& lane:six.tracks) lane.actions.front().range.length=1;
            auto secondLap=Timeline(payload,six).markers(1.1,1.9);
            CHECK(secondLap.size()==6 && secondLap.back().values.text=="updated");
            six.repeatSequence=false;
            for (auto& lane:six.tracks) lane.actions.front().range.length=0;
            six.gravity=2;
            CHECK(rev==Timeline(rig,six).markerRevision(0,1));
            six.tracks.back().rate=2;
            CHECK(rev!=Timeline(rig,six).markerRevision(0,1));
        }
        {
            Playback cuts;
            auto& lane=cuts.tracks[0];
            lane.actions={{0,"a"},{1,"b",-1,{.5,0}}};
            auto checkMix=[&](double length,double expected) {
                lane.actions[0].range.length=length;
                Timeline(rig,cuts).resolve(1.01,1,keys);
                CHECK(keys.size()==(expected>0?2u:1u) && keys.back().animation==1);
                CHECK_NEAR(keys.back().mix,expected,1e-6);
            };
            checkMix(0,0);
            checkMix(.8,0);
            checkMix(1,0);
            checkMix(1.000001,0);
            cuts.frame=1./30;
            lane.actions[0].natural=true;
            checkMix(1.012,0);
            checkMix(1.04,.04);
            lane.actions[0].natural=false;
            checkMix(1.012,.012);
            checkMix(1.3,.3);
            checkMix(2,.5);
            lane.mix=.2;
            checkMix(1,.2);
            lane.actions[1].mix=.1;
            checkMix(1,.1);
            checkMix(1.3,.1);
            checkMix(.8,0);
            lane.actions[1].mix=0;
            checkMix(1.3,0);
            lane.mix=0;
            lane.actions[1].mix=-1;
            checkMix(1.3,.3);
            checkMix(1,0);
        }
        {
            Playback aligned;
            aligned.frame=1./30;
            aligned.tracks[0].actions={{0,"b",-1,{1,1,1},true},{1.01,"a",-1,{1,0}}};
            Timeline joined(rig,aligned);
            joined.resolve(1.005,1,keys);
            CHECK(keys.size()==1 && keys[0].animation==1 && keys[0].local>.999f);
            CHECK(joined.flips(1.005)==1);
            joined.resolve(1.01,1.005,keys);
            CHECK(keys.size()==1 && keys[0].animation==0 && keys[0].mix==0);
            aligned.tracks[0].actions[0].natural=false;
            Timeline gap(rig,aligned);
            gap.resolve(1.005,1,keys);
            CHECK(keys.empty());
        }
        {
            Playback layered;
            layered.tracks[0].actions={{0,"a",-1,{1.3,0}},{1,"b"}};
            layered.tracks[1].actions={{.4,"c",.3,{3,0,1}}};
            layered.tracks[2].actions={{.5,"a",-1,{.4,0,2}},{2,"a",.2,{.8,0}}};
            Timeline demo(rig,layered);
            CHECK(demo.flips(.3)==0 && demo.flips(.55)==3 && demo.flips(.9)==1 && demo.flips(3.4)==0);
            demo.resolve(.55,.54,keys);
            CHECK(keys.size()==3);
            CHECK_NEAR(keys[1].weight,.5,1e-6);
            demo.resolve(1.1,1,keys);
            CHECK(keys.size()==3 && keys[1].mix==.3f && keys.back().track==1);
            demo.resolve(2.1,2,keys);
            CHECK(keys.size()==3 && keys.back().track==2);
            demo.resolve(3.4,3,keys);
            CHECK(keys.size()==1);
            auto marks=demo.markers(0,5);
            CHECK(marks.size()==2 && marks.back().track==2);
        }
        {
            Playback seq;
            seq.repeatSequence=true;
            seq.tracks[0].actions={{0,"a",-1,{4,1}},{4,"b",.25,{1,0}}};
            seq.tracks[1].actions={{1,"c",.2,{.5,0,1}}};
            seq.tracks[2].actions={{2,"b",0,{.4,0}},{4.5,"b",0,{1,0}}};
            Timeline repeated(rig,seq);
            CHECK_NEAR(seq.sequenceDuration(),5.5,1e-9);
            repeated.resolve(5.5,5.49,keys);
            CHECK(keys.size()==1 && keys[0].local==0 && keys[0].previous<0);
            repeated.resolve(6.6,6.5,keys);
            CHECK(keys.size()==2 && keys[1].track==1 && repeated.flips(6.6)==1);
            CHECK_NEAR(keys[1].weight,.5,1e-5);
            repeated.resolve(9.6,9.5,keys);
            CHECK(keys.size()==2 && keys[1].animation==1);
            CHECK_NEAR(keys[1].start,9.5,1e-8);
            repeated.resolve(10.7,10.6,keys);
            CHECK(keys.size()==1 && keys[0].track==2);
            auto hits=repeated.markers(2,11.5);
            CHECK(hits.size()==4);
            CHECK_NEAR(hits[0].time,2.5,1e-8);
            CHECK_NEAR(hits[1].time,6,1e-8);
            CHECK_NEAR(hits.back().time,11.5,1e-8);
            seq.repeatSequence=false;
            Timeline once(rig,seq);
            CHECK(once.revision()!=repeated.revision());
            once.resolve(6.6,6.5,keys);
            CHECK(keys.empty());
        }
        {
            Playback seq;
            seq.repeatSequence=true;
            auto& main=seq.tracks[0].actions;
            main={{0,"a",.25,{2,1}},{2,"b",-1,{1,1}}};
            Timeline joined(rig,seq);
            joined.resolve(0,-1,keys);
            CHECK(keys.size()==1 && keys[0].animation==0 && !keys[0].mix);
            for (double at:{3.,6.,9.}) {
                joined.resolve(at+.1,at+.09,keys);
                CHECK(keys.size()==2 && keys[0].animation==1 && keys[1].animation==0);
                CHECK(keys[0].local>.999f && keys[0].local==keys[0].previous && !keys[0].loop);
                CHECK_NEAR(keys[1].start,at,1e-9);
                CHECK_NEAR(keys[1].mix,.25,1e-6);
                joined.resolve(at+.25,at+.24,keys);
                CHECK(keys.size()==1 && !keys[0].mix);
            }
            main[0].mix=-1;
            Timeline automatic(rig,seq);
            CHECK(automatic.revision()!=joined.revision());
            automatic.resolve(3.,2.99,keys);
            CHECK(keys.size()==1 && !keys[0].mix);
            main[0].mix=.25;
            seq.tracks[1].actions={{2,"a",-1,{2,1}}};
            Timeline(rig,seq).resolve(4.,3.99,keys);
            CHECK(keys.size()==1 && !keys[0].mix);
        }
        auto separate=p;
        separate.tracks[0].actions[1].mix=0;
        separate.tracks[0].actions[2].mix=.4;
        separate.tracks[1].actions={{0,"b"},{.2,"a",.05}};
        separate.tracks[1].rate=2;
        Timeline custom(rig,separate);
        CHECK_NEAR(custom.nextActionTime(10,1),1.2,1e-9);
        CHECK(custom.revision()!=tl.revision());
        custom.resolve(.22,.21,keys);
        CHECK(keys.size()==4 && keys[0].animation==1 && keys[0].mix==0 &&
              keys[1].mix==.4f && keys[3].track==1 && keys[3].mix==.05f);
        custom.resolve(.36,.35,keys);
        CHECK(keys.size()==3 && keys[1].track==0 && keys[2].track==1);
        tl.resolve(.22,.21,keys);
        CHECK(keys.size()==3 && keys[0].animation==0 && keys[2].animation==2);
        CHECK_NEAR(keys[2].local,rate.integral(.2,.22),1e-7);
        tl.resolve(.36,.22,keys);
        CHECK(keys.size()==1 && keys[0].animation==2 && tl.skins()[0]==1);
        t.actions.resize(1);
        t.rate=-1;
        Timeline reverse(rig,p);
        CHECK_NEAR(reverse.nextActionTime(10),2,1e-10);
        reverse.resolve(.2,.1,keys);
        CHECK_NEAR(keys[0].local,1.8,1e-6);
        auto hits=reverse.markers(0,4);
        CHECK(hits.size()==2 && hits[0].name=="hit");
        CHECK_NEAR(hits[0].time,1.5,1e-9);
        CHECK_NEAR(hits[1].time,3.5,1e-9);
        t.mix=.15; // Exercise interrupted manual transitions.
        t.rate=rate;
        expectError([&]{Timeline(rig,p).nextActionTime(5);},"反向");
        CHECK_NEAR(Timeline(rig,p).nextActionTime(2),std::sqrt(5.)-1,1e-9);
        expectError([&]{Timeline(rig,p).nextActionTime(1);},"延长");
        Playback sequence;
        sequence.tracks[0].actions={{0,"a"},{2,"b"},{4,"b"}};
        sequence.tracks[0].rate=2;
        CHECK_NEAR(Timeline(rig,sequence).nextActionTime(10),4.5,1e-10);
        CHECK_NEAR(Timeline(rig,sequence).nextActionTime(10,0,2),5,1e-10);
        sequence.tracks[0].loop=0;
        expectError([&]{Timeline(rig,sequence).nextActionTime(10,0,2);},"循环");
        sequence.tracks[0].loop=1;
        sequence.tracks[0].rate=0;
        expectError([&]{Timeline(rig,sequence).nextActionTime(10);},"为零");
        auto eased=Timeline(rig,p).markers(0,1);
        CHECK(eased.size()==1);
        CHECK_NEAR(eased[0].time,std::sqrt(2.)-1,1e-8);
        auto id=Timeline(rig,p).revision();
        t.loop=0;
        t.offset=3;
        Timeline(rig,p).resolve(1,.99,keys);
        CHECK_NEAR(keys[0].local,2,1e-7);
        CHECK(Timeline(rig,p).revision()!=id);
        Rig cycle;
        cycle.actions={{"loop",double(.8f)}};
        for (bool sequenceLoop:{false,true}) for (double speed:{1.,-1.,2.}) {
            Playback play;
            play.tracks[0].rate=speed;
            play.repeatSequence=sequenceLoop;
            if (sequenceLoop) play.tracks[0].actions={{0,"loop",-1,{actionPeriod(cycle.actions[0].duration)/std::abs(speed),1}}};
            Timeline repeating(cycle,play);
            auto local=[&](int frame) {
                double time=frame/30.;
                repeating.resolve(time,time,keys);
                return keys.at(0).local;
            };
            for (int i=0;i<24;++i) {
                CHECK(local(i)==local(i+24));
                CHECK(local(i)==local(i+2400));
            }
            CHECK(local(0)==0 && local(1)!=local(0));
        }
        // Spine JSON 4-decimal / 6-digit rounded durations and +/-1 ULP binary durations
        // must recover exact 30/60/24fps loop periods without drifting across laps.
        for (auto [raw,frames]:std::initializer_list<std::pair<double,int>>{
                 {double(1.6667f),50},{double(1.6666f),50},{double(.6667f),20},{double(1.3333f),40},
                 {double(.8667f),26},{double(4.933333f),148},{double(.2666667f),8},
                 {double(1.66666675f),50},{double(.40000004f),12}}) {
            CHECK_NEAR(actionPeriod(raw),frames/30.,1e-12);
            Rig r; r.actions={{"a",raw}};
            Playback pl; pl.repeatSequence=true;
            pl.tracks[0].actions={{0,"a",-1,{actionPeriod(raw),1}}};
            Timeline tl30(r,pl);
            auto sample=[&](int f){ double t=f/30.; tl30.resolve(t,t,keys); return std::llround(double(keys.at(0).local)*1e6); };
            for (int f=0;f<frames;++f) {
                CHECK(sample(f)==sample(f+frames));
                CHECK(sample(f)==sample(f+frames*50));
            }
        }
        CHECK_NEAR(actionPeriod(double(.0417f)),1./24.,1e-12);
        CHECK_NEAR(actionPeriod(double(.0167f)),1./60.,1e-12);
        CHECK_NEAR(actionPeriod(1.012),1.012,1e-12);
        CHECK_NEAR(actionPeriod(.1234),.1234,1e-12);
        t.actions={{0,"absent"}};
        expectError([&]{ Timeline missing(rig,p); },"absent");

        // Per-clip in-point, per-clip speed/reverse, overlay fade-out, dynamic skins/hidden, and controls.
        {
            Rig ctrlRig=rig;
            ctrlRig.bones={{"root",-1},{"arm",0},{"hand",1}};
            ctrlRig.slots={{"body",0,0},{"weapon",0,0}};
            ctrlRig.ik={{"arm_ik",0,0}};
            ctrlRig.slider={{"mouth",2.0f,0}};
            Playback clipPlay;
            // Action "a" is 2s long with event "hit" at 0.5s.
            // Start at in=0.3s, rate=2x -> at t=0.1s local is 0.5s (hits event!).
            clipPlay.tracks[0].actions={{0,"a",-1,{1.5,1,0,.3,2.,0}}};
            clipPlay.tracks[1].actions={{.2,"b",.2,{1.0,1,0,0,-1.,.4}}};
            clipPlay.skinKeys={{0,{"red"}},{.5,{"blue"}}};
            clipPlay.hiddenKeys={{0,{}},{.4,{"weapon"}}};
            clipPlay.wind=Curve({{0,0},{1,5}});
            clipPlay.gravity=Curve(-2);
            clipPlay.sliders={{"mouth",Curve({{0,0},{1,.5}}),1.}};
            clipPlay.iks={{"arm_ik",Curve(.5),Curve(SA_BONE_TAKEOVER),
                [](const Timeline&,double t,int){return std::make_pair(float(10+t),20.f);}}};
            // Put child ("hand", idx 2) before parent ("arm", idx 1) to verify topological sort.
            clipPlay.bones={
                {"hand",Curve(1),Curve(SA_BONE_ADDITIVE),[](const Timeline&,double t,int m){return SaBoneControl{0,m,float(t),1,15,1.2f,1,0,0};}},
                {"arm",Curve(.5),Curve(SA_BONE_TAKEOVER),[](const Timeline&,double t,int m){return SaBoneControl{0,m,5,float(t),1,0,0,1,0};}}
            };
            Timeline ct(ctrlRig,clipPlay);
            CHECK(ct.hasDynamicSkins() && ct.hasHiddenSlots() && ct.hasControls());
            CHECK(ct.skinsAt(.2).size()==1 && ct.skinsAt(.2)[0]==0);
            CHECK(ct.skinsAt(.6).size()==1 && ct.skinsAt(.6)[0]==1);
            CHECK(ct.hiddenAt(.2).empty());
            CHECK(ct.hiddenAt(.5).size()==1 && ct.hiddenAt(.5)[0]==1);
            ct.resolve(.1,.05,keys);
            CHECK(keys.size()==1);
            CHECK_NEAR(keys[0].local,.5,1e-6);
            auto evs=ct.markers(0,.5);
            CHECK(evs.size()==1 && evs[0].name=="hit");
            CHECK_NEAR(evs[0].time,.1,1e-6);
            // Overlay clip [0.2..1.2], fade-in 0.2, fade-out 0.4, reverse rate -1:
            ct.resolve(.3,.25,keys);
            CHECK(keys.size()==2 && keys[1].track==1);
            CHECK_NEAR(keys[1].weight,.5,1e-6); // halfway through fade-in
            CHECK_NEAR(keys[1].local,.9,1e-6); // reverse wrap on 1s action
            ct.resolve(1.0,.95,keys);
            CHECK(keys.size()==2 && keys[1].track==1);
            CHECK_NEAR(keys[1].weight,.5,1e-6); // halfway through fade-out (0.2s remaining / 0.4s)
            // Non-looping reverse clip plays from duration down to 0:
            Playback revOnce;
            revOnce.tracks[0].actions={{0,"a",-1,{2.0,0,0,0,-1.,0}}};
            Timeline rt(ctrlRig,revOnce);
            rt.resolve(.5,.4,keys);
            CHECK_NEAR(keys[0].local,1.5,1e-6);
            rt.resolve(1.9,1.8,keys);
            CHECK_NEAR(keys[0].local,.1,1e-6);
            // nextActionTime accounts for clip in-point and per-clip rate:
            CHECK_NEAR(ct.nextActionTime(10,0,1),(2.-.3)/2.,1e-6);
            std::vector<SaIkTarget> iks;
            std::vector<SaSlider> sls;
            std::vector<SaBoneControl> bcs;
            SaForces forces{};
            ct.controlsAt(.5,iks,sls,forces,bcs);
            CHECK(iks.size()==1 && iks[0].index==0 && iks[0].mode==SA_BONE_TAKEOVER);
            CHECK_NEAR(iks[0].x,10.5,1e-5); CHECK_NEAR(iks[0].y,20.,1e-5); CHECK_NEAR(iks[0].mix,.5,1e-5);
            CHECK(sls.size()==1 && sls[0].index==0);
            CHECK_NEAR(sls[0].time,.5,1e-5); CHECK_NEAR(sls[0].mix,1.,1e-5); // progress 0.25 * duration 2.0 = 0.5
            CHECK_NEAR(forces.wind,2.5,1e-5); CHECK_NEAR(forces.gravity,-2.,1e-5);
            CHECK(bcs.size()==2 && bcs[0].index==1 && bcs[1].index==2);
            CHECK(bcs[0].mode==SA_BONE_TAKEOVER && bcs[1].mode==SA_BONE_ADDITIVE);
            CHECK_NEAR(bcs[0].mix,.5,1e-5); CHECK_NEAR(bcs[0].x,5.,1e-5); CHECK_NEAR(bcs[0].y,.5,1e-5);
            CHECK_NEAR(bcs[1].mix,1.,1e-5); CHECK_NEAR(bcs[1].a,15.,1e-5); CHECK_NEAR(bcs[1].b,1.2,1e-5);
            auto rev=ct.revision();
            auto baseRev=ct.baseRevision();
            clipPlay.iks[0].mode=Curve(SA_BONE_ADDITIVE);
            CHECK(Timeline(ctrlRig,clipPlay).revision()!=rev);
            CHECK(Timeline(ctrlRig,clipPlay).baseRevision()==baseRev);
            rev=Timeline(ctrlRig,clipPlay).revision();
            clipPlay.bones[0].mode=Curve(SA_BONE_TAKEOVER);
            CHECK(Timeline(ctrlRig,clipPlay).revision()!=rev);
            CHECK(Timeline(ctrlRig,clipPlay).baseRevision()==baseRev);
            clipPlay.bones.clear(); clipPlay.iks.clear(); clipPlay.sliders.clear();
            CHECK(Timeline(ctrlRig,clipPlay).baseRevision()==baseRev);
            rev=Timeline(ctrlRig,clipPlay).revision();
            clipPlay.wind=Curve({{0,0},{1,6}});
            CHECK(Timeline(ctrlRig,clipPlay).revision()!=rev);
            CHECK(Timeline(ctrlRig,clipPlay).baseRevision()!=baseRev);
        }
    });
}
