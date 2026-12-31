#include "effect/cache.h"
#include "fixture.h"
#include "shared/media.h"
#include <fstream>
#include "check.h"
#include <chrono>
#include <AE_HashSuite.h>
#include <algorithm>
#include <map>
#include <cstring>

using namespace sae;
using namespace sae::ae::effect;

namespace {
// Count compute callbacks, not requests: equal pixels alone do not prove reuse.
const AEGP_ComputeCacheCallbacks* callbacks;
std::map<std::string,void*> entries;
int receipts=0;
A_Err mix(A_u_longlong size,const void* data,AEGP_GUID* key) {
    auto h=uint32_t(key->bytes[0]);
    for (size_t i=0;i<size;++i) h=(h^static_cast<const uint8_t*>(data)[i])*16777619u;
    key->bytes[0]=A_long(h);
    return A_Err_NONE;
}
AEGP_HashSuite1 hashes{mix,mix};
AEGP_ComputeCacheSuite1 cache{
    [](const char*,const AEGP_ComputeCacheCallbacks* c)->A_Err { callbacks=c;return 0; },
    [](const char*)->A_Err {
        for (auto& entry:entries) callbacks->delete_compute_value(entry.second);
        entries.clear();
        return 0;
    },
    [](const char*,void* request,bool wait,void** receipt)->A_Err {
        CHECK(wait);
        AEGP_GUID key{};
        CHECK(!callbacks->generate_key(request,&key));
        auto& value=entries[std::string(reinterpret_cast<char*>(&key),sizeof(key))];
        if (!value) CHECK(!callbacks->compute(request,&value));
        CHECK(callbacks->approx_size_value(value)>0);
        *receipt=value;
        ++receipts;
        return 0;
    },
    nullptr,
    [](void* receipt,void** value)->A_Err { *value=receipt;return 0; },
    [](void*)->A_Err { --receipts;return 0; }
};
SPBasicSuite host{
    [](const char* name,int32,const void** suite)->SPErr {
        if (!std::strcmp(name,kAEGPHashSuite)) *suite=&hashes;
        else if (!std::strcmp(name,kAEGPComputeCacheSuite)) *suite=&cache;
        else return 1;
        return 0;
    },
    [](const char*,int32)->SPErr { return 0; }
};
}

int main() {
    return runTest([]{
        auto serial=[](int id) {
            PF_State state{{id}};
            return stateSerial(state,[&](auto& prior){return prior.reservedAL[0]==id;});
        };
        auto aState=serial(1),bState=serial(2);
        CHECK(aState!=bState && serial(1)==aState && serial(2)==bState);
        auto multi=[](std::vector<int> ids,MotionSource motion={}) {
            std::vector<PF_State> list;
            for (int id:ids) list.push_back(PF_State{{id}});
            return stateSerial(list,[](const PF_State& a,const PF_State& b){return a.reservedAL[0]==b.reservedAL[0];},motion);
        };
        auto m1=multi({10,20}),m2=multi({10,21});
        CHECK(m1!=m2 && multi({10,20})==m1 && multi({10,21})==m2);
        MotionSource motion{7};
        auto original=multi({10,20},motion);
        CHECK(original==multi({10,20},motion) && original!=multi({10,20},MotionSource{8}));
        motion.stamp.a[0]=1;
        CHECK(original!=multi({10,20},motion));
        registerCache(&host,true);
        Frame f;
        f.source=std::make_shared<Source>(fixture());
        Playback settings;
        settings.tracks[0].actions={{0,"move"}};
        auto sample=[&](double t,float x=32) {
            Timeline timeline(f.source->rig(),settings);
            f.revision=timeline.revision();
            f.geometry=sampleGeometry(&host,f,timeline,t,{1,0,0,-1,x,20});
            return f.geometry;
        };
        auto first=sample(.25);
        CHECK(first==sample(1.25) && entries.size()==1);
        std::vector<uint8_t> a(64*40*4),b(68*40*4,99);
        drawCached(&host,f,{a.data(),64,40,256,Format::argb8},0,0);
        sample(2.25);
        drawCached(&host,f,{b.data(),64,40,272,Format::argb8},0,0);
        CHECK(entries.size()==2);
        // No pose must produce transparent output even with a populated cache key.
        Frame empty;
        empty.cacheKey=f.cacheKey;
        for (auto format:{Format::argb8,Format::argb16,Format::argb32f}) {
            int stride=64*(format==Format::argb8?4:format==Format::argb16?8:16);
            std::vector<uint8_t> pixels(stride*40,255);
            drawCached(&host,empty,{pixels.data(),64,40,stride,format},0,0);
            CHECK(std::all_of(pixels.begin(),pixels.end(),[](auto v){return v==0;}));
        }
        CHECK(entries.size()==2);
        for (int i=0;i<40;++i) {
            CHECK(!std::memcmp(a.data()+256*i,b.data()+272*i,256));
            CHECK(b[272*i+256]==99);
        }
        drawCached(&host,f,{b.data(),64,40,272,Format::argb8},1,0);
        CHECK(entries.size()==3);
        CHECK(first!=sample(.75));
        CHECK(first!=sample(.25,33));
        f.options.samples=4;
        CHECK(first==sample(.25));
        f.options.samples=1;
        settings.skins={"blue"};
        CHECK(first!=sample(.25));
        settings.tracks[0].loop=0;
        auto once=sample(.25);
        CHECK(f.cacheKey && once==sample(.25) && once!=sample(.75));
        f.transient=true;
        CHECK(once!=sample(.25) && !f.cacheKey);
        f.transient=false;
        settings.tracks[0].loop=1;
        settings.tracks[0].actions.push_back({.2,"idle"});
        sample(.25);
        CHECK(f.cacheKey);
        settings.tracks[0].actions.front().range.length=.35;
        auto mixed=sample(.25);
        CHECK(f.cacheKey && mixed==sample(.25) && mixed!=sample(.3));
        settings.repeatSequence=true;
        settings.tracks[0].actions.back().range.length=.8;
        auto lapMix=sample(.25);
        CHECK(f.cacheKey && lapMix==sample(1.25));
        settings.repeatSequence=false;
        settings.tracks[0].actions.back().range.length=0;
        f.options.cuts={0};
        auto shared=sample(.25);
        CHECK(f.cacheKey && shared->pose.order.size()==2);
        auto below=*f.cacheKey;
        drawCached(&host,f,{a.data(),64,40,256,Format::argb8},0,0);
        f.options.band=1;
        CHECK(shared==sample(.25));
        CHECK(f.cacheKey && std::memcmp(&below,&*f.cacheKey,sizeof(below)));
        drawCached(&host,f,{b.data(),64,40,272,Format::argb8},0,0);
        CHECK(a[20*256+32*4]==0 && b[20*272+32*4]!=0);
        f.options.cuts={1};
        CHECK(shared==sample(.25));
        CHECK(shared!=sample(1.25));
        settings=Playback{};
        settings.tracks[0].actions={{0,"move"}};
        settings.tracks[0].rate=0;
        auto held=sample(.25);
        CHECK(held==sample(.75) && held!=sample(.75,33));
        settings.hiddenKeys={{0,{}},{.5,{"shape"}}};
        CHECK(sample(.25)!=sample(.75));
        settings.hiddenKeys.clear();
        settings.tracks[0].rate=1;
        CHECK(held!=sample(.75));
        auto asset=fixture();
        auto data=springJson(Version::v42,"4.2.43");
        asset.bytes.assign(data.begin(),data.end());asset.bytes.push_back(0);
        f.source=std::make_shared<Source>(std::move(asset));
        settings=Playback{};
        settings.tracks[0].actions={{0,"travel"}};
        f.options.cuts={0};
        float travel=0;
        settings.motion=[&](const Timeline&,double,double t) {
            return SaMotion{t<.1?travel:0,0,0,0,0};
        };
        // Twelve independent character states on one skeleton must keep their last tick.
        for (int pass=0;pass<2;++pass) for (int i=1;i<=12;++i) {
            settings.motionRevision=i;
            Timeline tl(f.source->rig(),settings);
            auto player=f.source->checkout(&tl);
            auto frame=player.sample(tl,(15.+pass)/SA_PHYSICS_HZ,SA_POSE);
            if (pass) CHECK(frame.restored_tick==15 && frame.simulated_steps==1);
        }
        auto physical=sample(.257);
        ++settings.motionRevision;
        f.options.band=0;
        CHECK(physical==sample(.257));
        ++settings.motionRevision;
        travel=5;
        CHECK(physical!=sample(.257));
        // The same displacement at a different tick changes spring history.
        int pulse=3;
        settings.bones={{"root",Curve(1),Curve(SA_BONE_ADDITIVE),[&](const Timeline&,double t,int mode) {
            float x=std::abs(t*SA_PHYSICS_HZ-pulse)<.001?10.f:std::numeric_limits<float>::quiet_NaN();
            return SaBoneControl{0,mode,x,0,0,1,1,0,0};
        }}};
        ++settings.controlRevision;
        auto early=sample(.257);
        pulse=8;
        ++settings.controlRevision;
        CHECK(early!=sample(.257));
        int motionCalls=0,boneCalls=0;
        settings.motionRevision=settings.controlRevision=1000;
        settings.motion=[&](const Timeline&,double,double){ ++motionCalls; return SaMotion{}; };
        settings.bones.front().pose=[&](const Timeline&,double,int){ ++boneCalls; return SaBoneControl{}; };
        auto longShot=sample(30);
        CHECK(motionCalls>=1800 && boneCalls>=1801);
        motionCalls=boneCalls=0;
        CHECK(sample(30)==longShot && !motionCalls && !boneCalls);
        sample(30+1./60);
        CHECK(motionCalls<=2 && boneCalls<=2);
        ++settings.controlRevision;
        boneCalls=0;
        CHECK(sample(30)==longShot && boneCalls>=1801);
        auto veryLong=sample(601);
        motionCalls=boneCalls=0;
        CHECK(f.cacheKey && sample(601)==veryLong && !motionCalls && !boneCalls);
        CHECK(sample(30)==longShot && !motionCalls && !boneCalls);
        CHECK(sample(601)==veryLong && !motionCalls && !boneCalls);
        f.options={};
        auto unsplit=sample(30);
        CHECK(f.cacheKey && sample(30)==unsplit && sample(31)!=unsplit);
        auto unsplitImage=*f.cacheKey;
        ++settings.controlRevision;
        CHECK(sample(30)!=unsplit);
        // Identical projected triangles keep the pixel cache key even after a control revision bump.
        CHECK(f.cacheKey && !std::memcmp(&unsplitImage,&*f.cacheKey,sizeof(unsplitImage)));
        // On unsliced physics rigs, constraint/slider edits must still invalidate the geometry cache key.
        auto physSlider=fixture();
        std::string psJson=R"({"skeleton":{"spine":"4.2.43"},"bones":[{"name":"root"},{"name":"child","parent":"root"}],
            "slots":[{"name":"shape","bone":"child","attachment":"tile01"}],
            "transform":[{"name":"follow","bones":["child"],"target":"root","mixX":1}],
            "physics":[{"name":"spring","bone":"child","x":1,"inertia":0.5,"strength":100,"damping":0.5}],
            "skins":[{"name":"default","attachments":{"shape":{"tile01":{"width":10,"height":10}}}}],"animations":{"idle":{}}})";
        physSlider.bytes.assign(psJson.begin(),psJson.end());physSlider.bytes.push_back(0);
        f.source=std::make_shared<Source>(std::move(physSlider));
        f.options={};
        settings=Playback{};
        settings.physics=true;
        settings.constraints={{"follow",false,Curve(1),Curve(0),Curve(0),{},Curve(0)}};
        auto physConstraint1=sample(.2);
        settings.constraints[0].mix=Curve(.25);
        CHECK(sample(.2)!=physConstraint1);
        // Neutral additive controls keep both geometry and pixel caches across non-physics frames.
        f.source=std::make_shared<Source>(fixture());
        f.options={};
        settings=Playback{};
        settings.tracks[0].actions={{0,"move"}};
        auto baseline=sample(.25);
        auto baselineImage=*f.cacheKey;
        float neutralOffset=std::numeric_limits<float>::quiet_NaN();
        settings.bones={{"root",Curve(1),Curve(SA_BONE_ADDITIVE),
            [&](const Timeline&,double,int m){return SaBoneControl{0,m,neutralOffset,0,0,1,1,0,0};}}};
        auto withNeutral=sample(.25);
        CHECK(withNeutral==baseline && f.cacheKey && !std::memcmp(&baselineImage,&*f.cacheKey,sizeof(baselineImage)));
        neutralOffset=12.f;
        auto moved=sample(.25);
        CHECK(moved!=baseline && f.cacheKey && std::memcmp(&baselineImage,&*f.cacheKey,sizeof(baselineImage)));
        settings.bones.clear();
        // Cyclic keys include the resolved skin, visibility and controls.
        f.source=std::make_shared<Source>(fixture());
        f.options={};
        settings=Playback{};
        settings.tracks[0].actions={{0,"move"}};
        settings.skinKeys={{0,{"red"}},{.5,{"blue"}}};
        auto red=sample(.25);
        CHECK(f.cacheKey && red!=sample(1.25) && sample(1.25)==sample(2.25));
        settings.skinKeys.clear();
        settings.hiddenKeys={{0,{}},{.5,{"shape"}}};
        auto visible=sample(.25);
        CHECK(f.cacheKey && visible!=sample(1.25) && sample(1.25)==sample(2.25));
        settings.hiddenKeys.clear();
        float boneX=10.f;
        settings.bones={{"joint",Curve(1),Curve(SA_BONE_TAKEOVER),
            [&](const Timeline&,double,int m){return SaBoneControl{0,m,boneX,0,1,0,0,1,0};}}};
        auto driven=sample(.25);
        CHECK(f.cacheKey && driven==sample(1.25));
        boneX=11;
        CHECK(driven!=sample(1.25));
        f.options.cuts={0};
        auto boneCached=sample(.25);
        CHECK(f.cacheKey && boneCached==sample(.25));
        boneX=25.f;
        CHECK(boneCached!=sample(.25));
        // Never hash path pointers. Re-allocating equal cubics should hit, editing one vertex must miss.
        auto pathAsset=fixture();
        std::string json=R"({"skeleton":{"spine":"4.2.43"},"bones":[{"name":"root"},{"name":"a","parent":"root","length":10}],
            "slots":[{"name":"rail","bone":"root","attachment":"curve"}],
            "path":[{"target":"rail","name":"follow","bones":["a"],"positionMode":"fixed","spacingMode":"fixed"}],
            "skins":[{"name":"default","attachments":{"rail":{"curve":{"type":"path","vertexCount":6,
             "lengths":[90,90],"vertices":[0,0,0,0,30,0,60,0,90,0,90,0]}}}}],"animations":{"idle":{}}})";
        pathAsset.bytes.assign(json.begin(),json.end());pathAsset.bytes.push_back(0);
        f.source=std::make_shared<Source>(std::move(pathAsset));
        settings=Playback{};
        float endpoint=90;
        settings.constraints={{"follow",true,1,0,0,[&](const Timeline&,double){
            CubicPath path;path.vertices={0,0,30,0,60,0,endpoint,0};return path;
        }}};
        auto masked=sample(.25);
        CHECK(f.cacheKey && masked==sample(.25));
        endpoint=120;
        CHECK(masked!=sample(.25));
        // A moving middle band must not evict a static background or a
        // disjoint foreground. Once it enters the foreground, AA and blend
        // residuals depend on it. Exercise the real CPU image receipt too.
        auto layers=fixture();
        std::string layerJson=R"({"skeleton":{"spine":"4.2.43"},
            "bones":[{"name":"root"},{"name":"arm","parent":"root"}],
            "slots":[{"name":"bg","bone":"root","attachment":"tile01"},
                     {"name":"anim","bone":"arm","attachment":"tile02"},
                     {"name":"fg","bone":"root","attachment":"tile01","blend":"multiply"}],
            "skins":[{"name":"default","attachments":{
               "bg":{"tile01":{"width":50,"height":24}},
               "anim":{"tile02":{"x":-15,"width":8,"height":8}},
               "fg":{"tile01":{"x":15,"width":10,"height":10}}}}],
            "animations":{"move":{"bones":{"arm":{"translate":[{},{"time":1,"x":30}]}}}}})";
        layers.revision=100;
        layers.bytes.assign(layerJson.begin(),layerJson.end());layers.bytes.push_back(0);
        f.source=std::make_shared<Source>(std::move(layers));
        settings=Playback{};
        settings.tracks[0].actions={{0,"move"}};
        f.options={Filter::linear,Alpha::automatic,2,{1,2}};
        auto layerKey=[&](size_t band,double t,float x=32) {
            f.options.band=band;
            sample(t,x);
            CHECK(f.cacheKey);
            return std::string(reinterpret_cast<const char*>(&*f.cacheKey),sizeof(AEGP_GUID));
        };
        auto bg=layerKey(0,.1);
        CHECK(!f.retainPixels());
        CHECK(bg==layerKey(0,.2) && f.retainPixels());
        drawCached(&host,f,{a.data(),64,40,256,Format::argb8},0,0);
        CHECK(bg==layerKey(0,.3));
        auto before=entries.size();
        drawCached(&host,f,{b.data(),64,40,272,Format::argb8},0,0);
        CHECK(entries.size()==before);
        for (int i=0;i<40;++i) CHECK(!std::memcmp(a.data()+256*i,b.data()+272*i,256));
        CHECK(bg!=layerKey(0,.3,34));
        ++f.generation;
        CHECK(bg!=layerKey(0,.3));
        --f.generation;
        CHECK(layerKey(1,.1)!=layerKey(1,.2));
        auto fg=layerKey(2,.1);
        CHECK(fg==layerKey(2,.2) && fg!=layerKey(2,.9));
        f.options.samples=4;
        CHECK(fg!=layerKey(2,.1));
        f.options.samples=2;
        f.options.filter=Filter::nearest;
        CHECK(fg!=layerKey(2,.1));
        f.options={Filter::linear,Alpha::automatic,2,{},0,{2},true};
        CHECK(layerKey(0,.2)==layerKey(0,.9));

        // Spine JSON 4-decimal duration (50/30 -> 1.6667) must hit geometry and pixel cache on later laps.
        {
            auto a50=fixture();
            std::string j50=R"({"skeleton":{"spine":"4.2.43"},"bones":[{"name":"root"},{"name":"arm","parent":"root"}],
                "slots":[{"name":"shape","bone":"arm","attachment":"tile01"}],
                "skins":[{"name":"default","attachments":{"shape":{"tile01":{"width":10,"height":10}}}}],
                "animations":{"idle":{"bones":{"arm":{"translate":[{},{"time":1.6667,"x":20}]}}}}})";
            a50.bytes.assign(j50.begin(),j50.end()); a50.bytes.push_back(0);
            f.source=std::make_shared<Source>(std::move(a50));
            f.options={};
            settings=Playback{};
            settings.repeatSequence=true;
            double period=actionPeriod(f.source->rig().actions.at(0).duration);
            settings.tracks[0].actions={{0,"idle",-1,{period,1}}};
            for (int i=0;i<50;++i) {
                auto lap1=sample(i/30.);
                auto img1=*f.cacheKey;
                auto lap2=sample((i+50)/30.);
                CHECK(lap2==lap1 && f.cacheKey && !std::memcmp(&img1,&*f.cacheKey,sizeof(img1)));
                auto lap20=sample((i+50*20)/30.);
                CHECK(lap20==lap1 && f.cacheKey && !std::memcmp(&img1,&*f.cacheKey,sizeof(img1)));
            }
        }
        // Split-layer admission must survive > 1024 unique (layer, frame) keys in one loop.
        {
            Frame split;
            split.geometry=f.geometry;
            split.options.cuts={0};
            std::vector<AEGP_GUID> ids;
            ids.reserve(1500);
            for (int i=0;i<1500;++i) {
                AEGP_GUID id{{0x71000000+i,i*3,i*7,0x5a5a}};
                ids.push_back(id);
                split.cacheKey=id;
                CHECK(!split.retainPixels());
            }
            split.cacheKey=ids.front();
            CHECK(split.retainPixels());
        }

        Frame colorFrame;
        colorFrame.source=std::make_shared<Source>(mipFixture());
        auto converted=[&](WorkingSpace space,Alpha alpha) {
            Frame output;
            output.source=colorFrame.source;
            output.options.alpha=alpha;
            prepareTextures(&host,output,space);
            return output.converted;
        };
        WorkingSpace linear;
        linear.linear=true;
        CHECK(!converted({},Alpha::automatic));
        auto firstPage=converted(linear,Alpha::automatic);
        CHECK(firstPage && firstPage==converted(linear,Alpha::automatic));
        CHECK(firstPage!=converted(linear,Alpha::premultiplied));
        CHECK(firstPage->regions[0].mip==colorFrame.source->asset().regions[0].mip);
        ae::Binding binding;
        binding.media="actor";
        binding.reference={0,0,16,16};
        binding.parts={{{"slot"}}};
        auto folder=fs::temp_directory_path()/("sae-split-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        CHECK(fs::create_directory(folder));
        binding.file=folder/"actor.json";
        std::ofstream(binding.file)<<R"({"skeleton":{"spine":"4.2.43"},"bones":[{"name":"root"}],
            "slots":[{"name":"shape","bone":"root","attachment":"tile"}],
            "skins":[{"name":"default","attachments":{"shape":{"tile":{"width":1,"height":1}}}}]})";
        // A one-pixel uncompressed TGA keeps the file length fixed across edits.
        auto tile=folder/"tile.tga";
        uint8_t tga[]{0,0,2,0,0,0,0,0,0,0,0,0,1,0,1,0,24,0,0,0,255};
        auto save=[&]{std::ofstream(tile,std::ios::binary).write(reinterpret_cast<const char*>(tga),sizeof(tga));};
        save();
        auto master=cachedBinding(&host,binding.encode());
        CHECK(master==cachedBinding(&host,binding.encode()));
        ae::publishMedia(binding.media,{binding.file,{}});
        auto base=ae::frameSource(*master,.5);
        binding.owner=7;binding.output=1;
        auto child=cachedBinding(&host,binding.encode());
        CHECK(master!=child && child->output==1 && master->output==0);
        auto same=ae::frameSource(*child,.5);
        CHECK(!same.owner_before(base) && !base.owner_before(same));
        std::ofstream(binding.file,std::ios::app)<<" ";
        auto updated=ae::frameSource(*child,.6);
        CHECK(updated!=base);
        colorFrame.source=updated;
        auto redPage=converted(linear,Alpha::automatic);
        CHECK(redPage && redPage==converted(linear,Alpha::automatic));
        auto stamp=fs::last_write_time(tile);
        std::swap(tga[18],tga[20]);
        save();
        fs::last_write_time(tile,stamp);
        CHECK(updated->asset().fileRevision()==updated->asset().revision);
        ++binding.generation;
        auto reloaded=ae::frameSource(binding,.6);
        CHECK(reloaded!=updated && ae::boundSource(binding)==reloaded);
        CHECK(reloaded->asset().revision==updated->asset().revision);
        CHECK(reloaded->asset().textureRevision()!=updated->asset().textureRevision());
        colorFrame.source=reloaded;
        auto bluePage=converted(linear,Alpha::automatic);
        CHECK(bluePage && bluePage==converted(linear,Alpha::automatic));
        CHECK(bluePage->textures.at(0).rgba!=redPage->textures.at(0).rgba);
        CHECK(bluePage->textureRevision()!=redPage->textureRevision());
        auto replacement=folder/"replacement.json";
        fs::copy_file(binding.file,replacement);
        ae::publishMedia(binding.media,{replacement,{}});
        CHECK(ae::frameSource(binding,.6)->asset().path==replacement);
        // Unknown non-empty media must not fall back to disk; empty media reads disk directly.
        ae::Binding brokenMedia=binding;
        brokenMedia.media="missing-media-tag";
        CHECK(!ae::resolveMedia(brokenMedia));
        ae::Binding direct=binding;
        direct.media.clear();
        auto resolvedDirect=ae::resolveMedia(direct);
        CHECK(resolvedDirect && resolvedDirect->file==direct.file && resolvedDirect->links.atlas.empty());
        auto directSrc=ae::frameSource(direct,.6);
        CHECK(directSrc->asset().path==direct.file);
        std::ofstream(direct.file,std::ios::app)<<" ";
        CHECK(ae::frameSource(direct,.7)!=directSrc);
        fs::remove(replacement);
        fs::remove(tile);
        fs::remove(binding.file);
        fs::remove(folder);
        CHECK(receipts==0);
        registerCache(&host,false);
        CHECK(entries.empty());
    });
}
