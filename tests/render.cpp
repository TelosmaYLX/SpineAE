#include "sae/render.h"
#include "sae/entrypoint.h"
#include "check.h"
#include "fixture.h"
#include "stream_fixture.h"
#include <lcms2.h>
#include "blend_fixture.h"
#include "../src/render/pixel.h"
#include <future>
#include <fstream>
#include <cstring>
#include <algorithm>

using namespace sae;
static std::vector<SaColor> render(const Plan& plan,const std::vector<Texture>& pages,bool parallel=true) {
    std::vector<SaColor> output(size_t(plan.width)*plan.height);
    renderCpu(plan,pages,{output.data(),plan.width,plan.height,plan.width*16,Format::rgba32f},parallel);
    return output;
}
static void triangleWeights() {
    Triangle tri{{{0,0,0,0},{0,7,0,1},{13,0,1,0}}};
    for (int pass=0;pass<2;++pass) {
        CHECK(prepareTriangle(tri,{}));
        CHECK(tri.invArea==1.f/91 && tri.v[1].x==13);
        float u,v;
        CHECK(raster::coords(tri,3.25f,3.5f,&u,&v));
        CHECK_NEAR(u,.25f,1e-7f);
        CHECK_NEAR(v,.5f,1e-7f);
    }
    tri.v[2]=tri.v[0];
    CHECK(!prepareTriangle(tri,{}));
}
static void blends() {
    CHECK_NEAR(raster::channel(-.25f,.75f,SA_SOFT_LIGHT,1),-.125f,1e-6);
    auto source=std::make_shared<Source>(blendFixture());
    auto p=source->checkout();
    auto frame=p.sample(Timeline(source->rig(),{}),0);
    CHECK(frame.draw_count==55 && frame.group_count==18);
    const float expected[]={
        .8f,1,.16f,.32f,.84f,.2f,.8f,0,.68f,0,.2f,0,.8f,1,.32f,
        .2f+.6f*(std::sqrt(.2f)-.2f),.68f,.5f,.8f,.6f,1,.6f,.25f,
        .56333333f,.119f,.664f,.336f,.2f
    };
    static_assert(sizeof(expected)/sizeof(*expected)==blendWidth/4);
    auto pass=[&](std::vector<int> cuts,size_t band=0) {
        Plan plan(blendWidth,4,{Filter::nearest,Alpha::straight,4,cuts,band});
        plan.add(frame,{});
        plan.bin();
        return render(plan,source->asset().textures,false);
    };
    auto full=pass({}),back=pass({29}),front=pass({29},1);
    const std::vector<int> cuts={1,7,29,31,46,51};
    auto merged=pass(cuts);
    for (size_t band=1;band<=cuts.size();++band) {
        auto part=pass(cuts,band);
        for (size_t i=0;i<merged.size();++i) merged[i]=raster::blend(merged[i],part[i],SA_NORMAL);
    }
    for (size_t i=0;i<full.size();++i) {
        CHECK_NEAR(merged[i].r,full[i].r,1e-5);
        CHECK_NEAR(merged[i].g,full[i].g,1e-5);
        CHECK_NEAR(merged[i].b,full[i].b,1e-5);
        CHECK_NEAR(merged[i].a,full[i].a,1e-5);
        auto index=i%blendWidth/4;
        if (std::abs(full[i].r-expected[index])>1e-5)
            std::cerr << blendNames[index] << ": " << full[i].r << " vs " << expected[index] << '\n';
        CHECK_NEAR(full[i].r,expected[index],1e-5);
        CHECK_NEAR(full[i].a,1,1e-6);
        auto both=raster::blend(back[i],front[i],SA_NORMAL);
        CHECK_NEAR(full[i].r,both.r,1e-5);
        CHECK_NEAR(full[i].g,both.g,1e-5);
        CHECK_NEAR(full[i].b,both.b,1e-5);
        CHECK_NEAR(full[i].a,both.a,1e-5);
    }
    // Semi-transparent overlap must carry straight RGB into the AE layer.
    auto half=frame;
    std::vector<SaDraw> layered(frame.draws,frame.draws+frame.draw_count);
    layered[1].light.a=.5f;
    half.draws=layered.data();
    Plan upper(blendWidth,4,{Filter::nearest,Alpha::straight,1,{1,2},1});
    upper.settings.straightOutput=true;
    upper.add(half,{});upper.bin();
    auto texel=render(upper,source->asset().textures,false)[1];
    CHECK_NEAR(texel.a,.5f,1e-5);
    CHECK_NEAR(texel.r,.8f,1e-5);
    CHECK_NEAR(texel.g,.4f,1e-5);
    SaColor d{.1f,.2f,.3f,.5f},s{.4f,.2f,.1f,.5f};
    auto spill=raster::blend(d,s,SA_DIFFERENCE|SA_SPILL,.5f);
    auto inside=raster::blend(d,s,SA_DIFFERENCE,.5f);
    CHECK_NEAR(inside.r,.1f,1e-6);
    CHECK_NEAR(inside.a,.5f,1e-6);
    CHECK_NEAR(spill.r,.3f,1e-6);
    CHECK_NEAR(spill.a,.75f,1e-6);
    for (int i=SA_ADDITIVE;i<=SA_LINEAR_BURN;++i)
        CHECK_NEAR(raster::blend(d,s,i|SA_KEEP_ALPHA).a,.5f,1e-6);
    auto partial=raster::blend(d,s,SA_ADDITIVE|SA_KEEP_ALPHA,.5f);
    CHECK_NEAR(partial.a,.625f,1e-6);
    CHECK_NEAR(partial.r,.475f,1e-6);
}

static void officialBlends(const fs::path& folder) {
    // Upstream tests/fixtures/blend provides the rig in both formats without an atlas.
    auto load=[&](const char* name) {
        auto a=loadAsset(folder/name);
        a.textures={{{},2,1,false,{80,160,190,200,160,120,50,255}}};
        a.regions={{"r",0,0,0,1,1,1,1},{"r2",0,1,0,1,1,1,1}};
        a.missing.clear();
        return std::make_shared<Source>(std::move(a));
    };
    auto a=load("blend-modes.json"),b=load("blend-modes.skel");
    CHECK(a->rig().missing.empty() && b->rig().missing.empty());
    auto left=a->checkout(),right=b->checkout();
    CHECK(a->rig().slots.size()==32 && b->rig().slots.size()==32);
    for (auto name:{"slotBlend","groupBlend","mixed"}) {
        Playback p;
        p.tracks[0].actions={{0,name}};
        p.tracks[0].loop=0;
        Timeline ta(a->rig(),p),tb(b->rig(),p);
        for (double time:{0.,.15,.52,.75,.96,1.2,0.}) {
            auto x=left.sample(ta,time),y=right.sample(tb,time);
            CHECK(x.draw_count>10 && x.draw_count==y.draw_count && x.group_count==y.group_count);
            for (unsigned i=0;i<x.draw_count;++i) {
                auto& dx=x.draws[i]; auto& dy=y.draws[i];
                CHECK(dx.slot==dy.slot && dx.group==dy.group && dx.blend==dy.blend);
                if (dx.slot==0 && std::string(name)=="slotBlend") {
                    if (time==0) {
                        CHECK(dx.blend==(SA_ADDITIVE|SA_KEEP_ALPHA));
                        CHECK_NEAR(dx.amount,.2f,1e-5);
                    }
                    if (time==.52) CHECK(dx.blend==(SA_MULTIPLY|SA_KEEP_ALPHA));
                    CHECK(time!=.96);
                }
            }
            for (unsigned i=0;i<x.group_count;++i) {
                CHECK(x.groups[i].parent==y.groups[i].parent && x.groups[i].blend==y.groups[i].blend);
                CHECK_NEAR(x.groups[i].amount,y.groups[i].amount,.005);
            }
            auto draw=[](const SaFrame& frame,const Source& src) {
                Plan plan(96,48);
                plan.add(frame,fit(measure(frame),96,48));
                plan.bin();
                return render(plan,src.asset().textures,false);
            };
            auto cx=draw(x,*a),cy=draw(y,*b);
            CHECK(std::any_of(cx.begin(),cx.end(),[](SaColor c){return c.a>0;}));
            for (size_t i=0;i<cx.size();++i) {
                CHECK_NEAR(cx[i].r,cy[i].r,.01);
                CHECK_NEAR(cx[i].g,cy[i].g,.01);
                CHECK_NEAR(cx[i].b,cy[i].b,.01);
                CHECK_NEAR(cx[i].a,cy[i].a,.01);
            }
        }
    }
}

static void pixels() {
    constexpr int w=192,h=96;
    auto source=std::make_shared<Source>(fixture());
    auto p=source->checkout();
    auto frame=p.sample(Timeline(source->rig(),{}),0);
    auto t=fit(measure(frame),w,h,1);
    auto pages=source->asset().textures;
    pages[0].rgba={200,100,50,128,200,100,50,128};
    for (int aa : {1,2,4}) {
        Plan plan(w,h,{Filter::nearest,Alpha::straight,aa});
        plan.add(frame,t);
        plan.bin();
        auto out=render(plan,pages);
        for (auto& c:out) {
            CHECK_NEAR(c.r,200.f/255*128/255,1e-6);
            CHECK_NEAR(c.a,128.f/255,1e-6); // no gaps or double blend on the diagonal
        }
        auto serial=render(plan,pages,false);
        CHECK(std::memcmp(out.data(),serial.data(),out.size()*sizeof(SaColor))==0);
        std::vector<uint8_t> bytes((w*4+12)*h,69);
        renderCpu(plan,pages,{bytes.data(),w,h,w*4+12,Format::argb8});
        CHECK(bytes[0]==128 && bytes[1]==100 && bytes[w*4]==69);
        std::vector<uint16_t> words(w*h*4);
        renderCpu(plan,pages,{words.data(),w,h,w*8,Format::argb16});
        CHECK(words[0]==16448 && words[1]==12901);
        std::vector<float> floats(w*h*4);
        renderCpu(plan,pages,{floats.data(),w,h,w*16,Format::argb32f});
        CHECK_NEAR(floats[0],out[0].a,1e-7);
        CHECK_NEAR(floats[1],out[0].r,1e-7);
    }
    auto base=SaColor{.3f,.2f,.1f,.6f},top=SaColor{.25f,.2f,.05f,.5f};
    for (int mode : {SA_NORMAL,SA_ADDITIVE,SA_MULTIPLY,SA_SCREEN}) {
        auto mix=raster::blend(base,top,mode);
        CHECK_NEAR(mix.r,(mode==SA_NORMAL?.4f:mode==SA_ADDITIVE?.55f:mode==SA_MULTIPLY?.225f:.475f),1e-6);
        auto front=raster::residual(mix,base,top.a);
        auto both=raster::blend(base,front,SA_NORMAL);
        CHECK_NEAR(mix.r,both.r,1e-6);
        CHECK_NEAR(mix.a,both.a,1e-6);
    }
    // An almost opaque backdrop and a dark subpixel edge would otherwise
    // require negative straight RGB, which integer AE worlds clip to black.
    SaColor behind{.84f,.45f,.45f,.999f},full{.73f,.4f,.4f,.99902f};
    auto edgeLayer=raster::residual(full,behind,.2f,1.f/255);
    CHECK(edgeLayer.r>=-1e-6f && edgeLayer.r<=edgeLayer.a);
    auto composite=raster::blend(behind,edgeLayer,SA_NORMAL);
    CHECK_NEAR(composite.r,full.r,1e-6f);CHECK_NEAR(composite.a,full.a,1.f/255);
    Material m{{1,.5f,0,.8f},{.1f,.2f,1,1}};
    // The same edge in a straight atlas and a premultiplied atlas.
    const uint8_t straight[]={255,102,0,150, 0,0,0,0};
    const uint8_t pma[]={150,60,0,150, 0,0,0,0};
    auto edge=[&](PageView page) { return raster::tint(raster::fetch(page,.5f,.5f,false),m); };
    auto a=edge({straight,2,1,0}), b=edge({pma,2,1,1});
    CHECK_NEAR(a.r,b.r,1e-6);
    CHECK_NEAR(a.g,b.g,1e-6);
    CHECK_NEAR(a.b,b.b,1e-6);
    CHECK_NEAR(a.a,b.a,1e-6);
    auto tinted=raster::tint({.3f,.1f,0,.5f},m);
    CHECK_NEAR(tinted.r,.256f,1e-6);
    CHECK_NEAR(tinted.g,.104f,1e-6);
    CHECK_NEAR(tinted.b,.4f,1e-6);
    CHECK_NEAR(tinted.a,.4f,1e-6);
    auto point=decompose({2,3,1,.2f,0,1,1},Placement{10,12,2,90,true}.matrix({}));
    CHECK_NEAR(point.position.x,16,1e-5);
    CHECK_NEAR(point.position.y,8,1e-5);
    CHECK_NEAR(point.rotation,-90,1e-4);
    CHECK_NEAR(point.scaleY,-200,1e-4);
    CHECK_NEAR(unwrap(179,-179),181,1e-4);
}

static void colorPrecision(std::string config={}) {
    // Two adjacent 16-bit red samples, distinct even though an 8-bit conversion would quantize them.
    const uint8_t png[]={137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,2,0,0,0,1,16,6,0,0,0,164,178,163,201,0,0,0,25,73,68,65,84,120,156,99,168,255,207,192,192,192,250,255,127,3,3,3,3,3,219,255,255,0,49,37,6,6,72,113,237,92,0,0,0,0,73,69,78,68,174,66,96,130};
    auto path=fs::temp_directory_path()/("sae16-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+".png");
    struct Cleanup { fs::path path; ~Cleanup(){fs::remove(path);} } cleanup{path};
    std::ofstream(path,std::ios::binary).write(reinterpret_cast<const char*>(png),sizeof(png));
    auto t=decode(path,false);
    CHECK(t.channelBytes==2);
    auto page=pageView(t,t.rgba.data());
    auto a=raster::fetch(page,.25f,.5f,true),b=raster::fetch(page,.75f,.5f,true);
    CHECK_NEAR(a.r,32767.f/65535.f,1e-7f);
    CHECK_NEAR(b.r-a.r,1.f/65535,1e-7f);
    Asset asset;asset.textures.push_back(std::move(t));
    WorkingSpace linear;linear.linear=true;
    auto converted=workingTextures(asset,linear,Alpha::straight,1);
    auto& image=converted.textures.front();
    CHECK(image.channelBytes==4);
    auto managed=pageView(image,image.rgba.data());
    auto c=raster::fetch(managed,.25f,.5f,true);
    CHECK_NEAR(c.r,.21404,.0002);
    CHECK(c.r<raster::fetch(managed,.75f,.5f,true).r);
    asset.textures[0]={{},1,1,true,{64,0,0,128}};
    WorkingSpace ocio;ocio.ocio="ACEScg";ocio.config=config;
    auto aces=workingTextures(asset,ocio,Alpha::automatic,3);
    auto& ac=aces.textures.front();
    auto red=raster::fetch(pageView(ac,ac.rgba.data()),0,0,true);
    CHECK_NEAR(red.r,.613*.21404*red.a,.001);
    CHECK_NEAR(red.g,.070*.21404*red.a,.001);
    CHECK_NEAR(red.b,.020*.21404*red.a,.001);
    ocio.config.clear();
    ocio.ocio="working";
    ocio.configText=R"(ocio_profile_version: 2
roles:
  default: working
file_rules:
  - !<Rule> {name: linear, pattern: "*", extension: png, colorspace: source}
  - !<Rule> {name: Default, colorspace: working}
colorspaces:
  - !<ColorSpace>
    name: working
    bitdepth: 32f
  - !<ColorSpace>
    name: source
    bitdepth: 32f
    to_scene_reference: !<MatrixTransform> {matrix: [0,1,0,0,1,0,0,0,0,0,1,0,0,0,0,1]}
)";
    asset.textures[0].path="custom.png";
    auto custom=workingTextures(asset,ocio,Alpha::automatic,4);
    auto& file=custom.textures.front();
    auto green=raster::fetch(pageView(file,file.rgba.data()),0,0,true);
    CHECK_NEAR(green.r,0,1e-6f);CHECK_NEAR(green.g,64.f/255,1e-6f);CHECK_NEAR(green.a,128.f/255,1e-6f);
    auto repeated=workingTextures(asset,ocio,Alpha::automatic,5);
    CHECK(repeated.textures.front().rgba==file.rgba);
    auto other=ocio;
    auto rule=other.configText.find("colorspace: source");
    other.configText.replace(rule,18,"colorspace: working");
    auto updated=workingTextures(asset,other,Alpha::automatic,6);
    CHECK(updated.textures.front().rgba!=file.rgba);
    auto pma=workingTextures(asset,linear,Alpha::automatic,2);
    auto& p=pma.textures.front();
    auto d=raster::fetch(pageView(p,p.rgba.data()),0,0,true);
    CHECK_NEAR(d.a,128.f/255,1e-6f);CHECK_NEAR(d.r,.21404*d.a,.0002);
    asset.textures[0].rgba={128,0,0,0};
    for (auto& space:{linear,ocio}) {
        auto glow=workingTextures(asset,space,Alpha::automatic,6);
        auto& g=glow.textures[0];
        auto pixel=raster::fetch(pageView(g,g.rgba.data()),0,0,true);
        CHECK(pixel.a==0 && (space.linear?pixel.r:pixel.g)>.21f);
        auto straight=workingTextures(asset,space,Alpha::straight,7);
        auto& s=straight.textures[0];
        pixel=raster::fetch(pageView(s,s.rgba.data()),0,0,true);
        CHECK(pixel.r==0 && pixel.g==0 && pixel.a==0);
    }
    auto gamma=cmsBuildGamma(nullptr,2.);
    auto gray=cmsCreateGrayProfile(cmsD50_xyY(),gamma);
    cmsFreeToneCurve(gamma);
    auto& input=asset.textures[0];
    input.rgba={64,64,64,128};
    cmsUInt32Number size=0;
    CHECK(cmsSaveProfileToMem(gray,nullptr,&size));
    input.icc.resize(size);
    CHECK(cmsSaveProfileToMem(gray,input.icc.data(),&size));
    cmsCloseProfile(gray);
    auto mono=workingTextures(asset,linear,Alpha::automatic,8);
    auto& m=mono.textures.front();
    auto grayPixel=raster::fetch(pageView(m,m.rgba.data()),0,0,true);
    CHECK_NEAR(grayPixel.a,128.f/255,1e-6);
    for (auto v:{grayPixel.r,grayPixel.g,grayPixel.b}) CHECK_NEAR(v,.25*grayPixel.a,.0002);
}

static void distantTexture() {
    // Subpixel movement across a 2K checkerboard changes the base level from black
    // to white. The filtered interior must stay gray for fractional LODs as well.
    auto a=fixture();
    auto& t=a.textures.front();
    t.width=t.height=2048;
    t.rgba.resize(t.baseBytes());
    for (int y=0;y<t.height;++y) for (int x=0;x<t.width;++x) {
        auto pixel=&t.rgba[4*(y*t.width+x)];
        pixel[0]=pixel[1]=pixel[2]=((x+y)&1)?255:0;
        pixel[3]=255;
    }
    for (auto& r:a.regions) {
        r.x=0;
        r.width=r.height=r.originalWidth=r.originalHeight=2048;
    }
    buildMipmaps(a);
    CHECK(a.regions[0].mip && a.regions[0].mip==a.regions[1].mip);
    // Every row, including the parallel levels, must be complete before
    // the next level samples it. Each 2x2 cell has equal black and white.
    for (size_t i=size_t(a.regions[0].mip)*4;i<t.rgba.size();i+=4)
        CHECK(t.rgba[i]==128 && t.rgba[i+1]==128 && t.rgba[i+2]==128 && t.rgba[i+3]==255);
    auto source=std::make_shared<Source>(std::move(a));
    auto player=source->checkout();
    auto frame=player.sample(Timeline(source->rig(),{}),0);
    for (int aa:{1,2,4}) for (int i=0;i<8;++i) {
        float scale=.5f+i*.02f;
        Plan plan(32,32,{Filter::linear,Alpha::automatic,aa});
        plan.add(frame,{scale,0,0,scale,16+i*.125f,16});
        plan.bin();
        auto output=render(plan,source->asset().textures,false);
        for (int y=13;y<=19;++y) for (int x=10;x<=22;++x) {
            auto c=output[y*32+x];
            CHECK_NEAR(c.a,1,1e-6f);
            CHECK_NEAR(c.r,128.f/255,1e-6f);
        }
    }
}

static void streamed() {
    auto asset=streamFixture(true);
    CHECK(asset.missing.empty() && asset.textures.size()==64 && asset.memory()<(32ull<<20));
    for (auto& t:asset.textures) CHECK(t.available() && t.rgba.empty());
    auto source=std::make_shared<Source>(std::move(asset));
    auto& pages=source->asset().textures;
    auto player=source->checkout();
    Playback p;
    p.tracks[0].actions={{0,"move"}};
    Timeline tl(source->rig(),p);
    Transform transform{.4f,0,0,-.4f,12,12};
    WorkingSpace linear;
    linear.linear=true;
    auto managed=workingTextures(source->asset(),linear,Alpha::automatic,5);
    for (double time:{.25,.75,.25}) {
        auto frame=player.sample(tl,time);
        CHECK(frame.draw_count==1 && frame.draws[0].page==(time<.5?0:63));
        CHECK(hitSlot(frame,transform,pages,Filter::linear,{12,12})==0);
        Plan plan(24,24);
        plan.add(frame,transform);
        plan.bin();
        auto color=render(plan,pages)[300];
        auto converted=render(plan,managed.textures)[300];
        CHECK(color.a>.7f && (time<.5?color.r>.4f && !color.g:color.g>.4f && !color.r));
        CHECK(converted.r+converted.g<color.r+color.g);
        CHECK_NEAR(color.a,converted.a,.006f);
        Plan outside(24,24);
        outside.add(frame,{1,0,0,1,200,200});
        CHECK(outside.materials.empty());
    }
}

static void sparseRegions() {
    auto asset=streamFixture(true,true);
    size_t fixed=asset.memory(false);
    WorkingSpace space;
    space.linear=true;
    auto managed=workingTextures(asset,space,Alpha::automatic,7);
    auto read=[&]{
        asset.warmTextures(space,Alpha::automatic);
        return managed.textures[0].region(17,20,257,129);
    };
    auto worker=std::async(std::launch::async,read);
    auto image=read();
    CHECK(worker.get()==image && image->blockShift && image->channelBytes==4);
    CHECK(image->rgba.size()<image->baseBytes()/2);
    auto raw=asset.textures[0].region(17,20,257,129);
    CHECK(raw!=image && raw->blockShift && raw->channelBytes==1);
    auto view=pageView(*image,image->rgba.data(),true);
    auto base=pageView(*raw,raw->rgba.data(),true);
    Asset dense;
    dense.regions.push_back({{},0,0,0,257,129,257,129});
    auto& tile=dense.textures.emplace_back();
    tile.width=257;tile.height=129;
    tile.rgba.resize(tile.baseBytes());
    for (int y=0;y<129;++y) for (int x=0;x<257;++x) {
        auto index=y*257+x;
        auto c=raster::texel(view,index,false);
        auto b=raster::texel(base,index,false);
        if (x>=73 && x<176 && y>=29 && y<101) {
            tile.rgba[4*index]=uint8_t(150+(x+17+y+20)%90);
            tile.rgba[4*index+3]=uint8_t(200+((x+17)^(y+20))%56);
            CHECK_NEAR(c.a,(200+((x+17)^(y+20))%56)/255.f,1e-6f);
            CHECK(c.r>0 && c.r<b.r);
        } else CHECK(c.a==0 && b.a==0);
    }
    buildMipmaps(dense);
    auto linear=workingTextures(dense,space,Alpha::automatic,7);
    auto compareLevels=[](const Texture& expected,const PageView& packed) {
        auto flat=pageView(expected,expected.rgba.data(),true);
        for (unsigned i=0;i<expected.rgba.size()/(4*expected.channelBytes);++i) {
            auto a=raster::texel(flat,i,i>=257*129);
            auto b=raster::texel(packed,i,i>=257*129);
            CHECK(a.r==b.r && a.g==b.g && a.b==b.b && a.a==b.a);
        }
    };
    compareLevels(tile,base);
    compareLevels(linear.textures[0],view);
    CHECK(asset.memory()>fixed && asset.memory(false)==fixed);
    auto bytes=asset.memory();
    asset.shareRegionCache(SIZE_MAX); // simulate a depleted shared allowance
    CHECK(asset.memory()<bytes && asset.memory(false)==fixed);
    // A concurrent draw can still read its pinned pixels after eviction.
    compareLevels(tile,base);
}

static void filtering() {
    // Exact area filtering on an odd edge and a one-pixel axis. A white
    // last texel contributes 1/2.5 of the last reduced pixel, then 1/5.
    for (bool vertical:{true,false}) {
        Asset input;
        auto& t=input.textures.emplace_back();
        t.width=vertical?1:5;t.height=vertical?5:1;t.pma=true;
        t.rgba.resize(20);
        std::fill_n(t.rgba.begin()+16,4,255);
        input.regions.push_back({{},0,0,0,t.width,t.height,t.width,t.height});
        buildMipmaps(input);
        CHECK(t.rgba.size()==32 && t.rgba[20]==0 && t.rgba[24]==102 && t.rgba[28]==51);
    }
    auto a=mipFixture();
    auto& t=a.textures.front();
    auto view=pageView(t,t.rgba.data());
    SaPatch patch{0,0,64,64,a.regions[0].mip,128,64};
    for (float phase:{0.f,.13f,.43f,.75f,1.f}) {
        auto c=raster::fetch(view,.5f*phase,phase,false,7,patch);
        CHECK_NEAR(c.r,.5f,.003f);CHECK_NEAR(c.a,.5f,.003f);
        CHECK(c.b==0 && c.g==0);
    }
    uint8_t edge[]={255,0,0,255,0,255,0,255};
    PageView wrap{edge,2,1,0,1,1};
    CHECK_NEAR(raster::fetch(wrap,0,.5f,false).r,.5f,1.e-6);
    CHECK(raster::fetch(wrap,-.25f,.5f,true).g==1);
    CHECK(raster::fetch(wrap,1.25f,.5f,true).r==1);
    wrap.repeat=0;
    CHECK(raster::fetch(wrap,.5f,.5f,false,0,{0,0,1,1,0,2,1}).r==1);
    wrap.magNearest=true;
    CHECK(raster::fetch(wrap,.51f,.5f,false).g==1);
    auto source=std::make_shared<Source>(std::move(a));
    auto player=source->checkout();
    auto frame=player.sample(Timeline(source->rig(),{}),0);
    for (int aa:{1,4}) for (float phase:{0.f,.25f,.5f,.75f}) {
        Plan plan(12,12,{Filter::linear,Alpha::automatic,aa});
        plan.add(frame,{.2f,0,0,.2f,6+phase,6});
        plan.bin();
        auto footprint=plan.triangles.at(0).footprint;
        CHECK_NEAR(footprint,aa==4?3.f:4.f,1e-5);
        SaColor out[144]{};
        renderCpu(plan,source->asset().textures,{out,12,12,12*16,Format::rgba32f});
        auto c=out[6*12+6];
        CHECK_NEAR(c.r,.5f,.003f);CHECK_NEAR(c.a,.5f,.003f);
        CHECK(c.b==0 && c.g==0);
    }
}
static void animatedCuts() {
    Asset a=fixture();
    std::string data=R"({
      "skeleton":{"spine":"4.2.43"},"bones":[{"name":"root"}],
      "slots":[{"name":"a","bone":"root","attachment":"tile01"},
               {"name":"b","bone":"root","attachment":"tile01"},
               {"name":"c","bone":"root","attachment":"tile01"},
               {"name":"d","bone":"root","attachment":"tile01"}],
      "skins":[{"name":"default","attachments":{
        "a":{"tile01":{"width":4,"height":4,"x":2,"y":2}},
        "b":{"tile01":{"width":4,"height":4,"x":6,"y":2}},
        "c":{"tile01":{"width":4,"height":4,"x":10,"y":2}},
        "d":{"tile01":{"width":4,"height":4,"x":14,"y":2}}}}],
      "animations":{"flip":{"drawOrder":[{"time":0.3,"offsets":[{"slot":"b","offset":2}]},{"time":0.8}]}}
    })";
    a.bytes.assign(data.begin(),data.end());a.bytes.push_back(0);
    auto source=std::make_shared<Source>(std::move(a));
    Timeline tl(source->rig(),{});
    auto player=source->checkout();
    for (double t:{.1,.5,.1}) {
        auto frame=player.sample(tl,t);
        auto pass=[&](size_t band,std::vector<int> fixed={},bool extract=false) {
            Options o;
            if (!extract) o.cuts={1,2};
            o.band=band;o.fixed=fixed;o.extract=extract;
            Plan plan(16,4,o);
            plan.add(frame,{});plan.bin();
            auto pixels=render(plan,source->asset().textures,false);
            for (auto& tile:plan.tiles) tile.firstFront=0;
            auto exhaustive=render(plan,source->asset().textures,false);
            CHECK(!std::memcmp(pixels.data(),exhaustive.data(),pixels.size()*sizeof(SaColor)));
            int mask=0;
            for (int i=0;i<4;++i) if (pixels[i*4+1].a>.5) mask|=1<<i;
            Projected projected(frame,{});
            auto bounds=Slice(projected,o).bounds(projected);
            CHECK(bounds.valid()==bool(mask));
            if (mask) {
                int first=0,last=3;
                while (!(mask&(1<<first))) ++first;
                while (!(mask&(1<<last))) --last;
                CHECK_NEAR(bounds.left,first*4.f,.001f);CHECK_NEAR(bounds.right,(last+1)*4.f,.001f);
                CHECK_NEAR(bounds.top,0,.001f);CHECK_NEAR(bounds.bottom,4,.001f);
            }
            return mask;
        };
        Plan tiled(64,4,{Filter::linear,Alpha::automatic,1,{1,2},1});
        tiled.add(frame,{4,0,0,1});tiled.bin();
        CHECK(!tiled.tiles[0].count);
        CHECK(bool(tiled.tiles[1].count)==(t<.3));
        CHECK(bool(tiled.tiles[2].count)==(t>.3));
        CHECK(bool(tiled.tiles[3].count)==(t>.3));
        CHECK(pass(0)==1);
        CHECK(pass(1)==(t<.3?2:12));
        CHECK(pass(2)==(t<.3?12:2));
        CHECK(pass(0,{0,3},true)==9);
        CHECK(pass(0,{0,3})==0);
        CHECK(pass(1,{0,3})==(t<.3?2:4));
        CHECK(pass(2,{0,3})==(t<.3?4:2));
        // A crop crossing a half-grid tie must leave the same shared edges.
        Transform shifted{1,0,0,1,.03125f,.03125f};
        Plan full(17,5),crop(15,4);
        full.add(frame,shifted);crop.add(frame,shifted,2,1);
        CHECK(full.triangles.size()==crop.triangles.size());
        for (size_t i=0;i<crop.triangles.size();++i) for (int j=0;j<3;++j) {
            CHECK(full.triangles[i].v[j].x==crop.triangles[i].v[j].x+2);
            CHECK(full.triangles[i].v[j].y==crop.triangles[i].v[j].y+1);
        }
    }
}

static void split(const fs::path& file) {
    auto source=openSource(file);
    auto player=source->checkout();
    auto& rig=source->rig();
    Playback p;
    p.tracks[0].actions={{0,"shoot"}};
    Timeline tl(rig,p);
    float worst=0;
    int comparisons=0;
    for (double time : {0.,.2,.48,.67,1.2}) {
        auto t=fit(measure(player.sample(tl,time)),640,240);
        auto sample=[&](std::vector<int> cuts,size_t band) {
            Plan plan(640,240,{Filter::linear,Alpha::automatic,time>.3?4:1,cuts,band});
            plan.add(player.sample(tl,time),t);
            plan.bin();
            return render(plan,source->asset().textures);
        };
        auto full=sample({},0);
        for (int slot : {5,15,25,35,45}) {
            auto back=sample({slot},0);
            auto front=sample({slot},1);
            for (size_t i=0;i<full.size();++i) {
                auto c=raster::blend(back[i],front[i],SA_NORMAL);
                auto a=full[i];
                worst=std::max({worst,std::abs(c.r-a.r),std::abs(c.g-a.g),std::abs(c.b-a.b),std::abs(c.a-a.a)});
            }
            ++comparisons;
        }
    }
    std::cout << "split comparisons=" << comparisons << " peak=" << worst << '\n';
    CHECK(worst<2e-6);
}

static void slotTextureReplacement() {
    // Two overlapping slots on one 100x80 atlas: slot 0 is a 90-deg rotated trimmed Region,
    // slot 1 is a semi-transparent foreground tile overlapping slot 0.
    Asset asset;
    asset.header={Version::v42,"4.2.43",false};
    asset.path="replace.json";
    asset.revision=1;
    auto& tex=asset.textures.emplace_back();
    tex.width=64; tex.height=64; tex.pma=false;
    tex.rgba.resize(tex.baseBytes(),0);
    // Original slot 0 art: solid green; slot 1 art: semi-transparent blue (alpha 0.5).
    for (int y=0;y<64;++y) for (int x=0;x<64;++x) {
        auto* p=&tex.rgba[4*(y*64+x)];
        if (x<32) { p[0]=0; p[1]=255; p[2]=0; p[3]=255; }
        else { p[0]=0; p[1]=0; p[2]=255; p[3]=128; }
    }
    // Region 0: rotated 90 deg, packed 16x16 at (0,0), untrimmed 32x32 with offset (8,8).
    asset.regions.push_back({"back",0,0,0,16,16,32,32,8,8,90});
    asset.regions.push_back({"front",0,32,0,32,32,32,32,0,0,0});
    std::string json=R"({"skeleton":{"spine":"4.2.43"},"bones":[{"name":"root"}],)"
        R"("slots":[{"name":"back","bone":"root","attachment":"back"},{"name":"front","bone":"root","attachment":"front"}],)"
        R"("skins":[{"name":"default","attachments":{"back":{"back":{"width":32,"height":32}},"front":{"front":{"width":32,"height":32}}}}]})";
    asset.bytes.assign(json.begin(),json.end());
    asset.bytes.push_back(0);
    auto source=std::make_shared<Source>(std::move(asset));
    auto player=source->checkout();
    Timeline tl(source->rig(),{});
    Transform xform{1,0,0,-1,16,16};
    SaTexturePlacement uncropped{0,SA_INHERIT,32,32,0,0,1,1,0,.5f,.5f};
    Projected projTrimmed(player.sample(tl,0,SA_DRAW),xform);
    auto frameUncropped=player.sample(tl,0,SA_DRAW,{},{uncropped});

    // 1. Cropped sub-window AE ARGB8 external texture with padded rowBytes:
    //    ref 32x32, window 8x8 at origin (4,4) filled with semi-transparent straight red (a=128, r=255).
    //    With Alpha::premultiplied on Plan: static blue slot 1 treats b=1 as premul, while
    //    lockAlpha=true keeps external slot 0 straight (premul r = 128/255, NOT 1.0!).
    int padStride=8*4+12;
    std::vector<uint8_t> argb8(size_t(padStride)*8,0);
    for (int y=0;y<8;++y) for (int x=0;x<8;++x) {
        auto* p=&argb8[size_t(y)*padStride+size_t(x)*4];
        p[0]=128; p[1]=255; p[2]=0; p[3]=0; // ARGB straight half-alpha red
    }
    PageView pv8{};
    pv8.rgba=argb8.data(); pv8.width=8; pv8.height=8; pv8.rowBytes=padStride;
    pv8.format=SA_PIXEL_AE_ARGB8; pv8.pma=0; pv8.lockAlpha=true; pv8.windowed=true;
    pv8.originX=4; pv8.originY=4; pv8.refWidth=32; pv8.refHeight=32;

    // Verify Alpha::premultiplied on Plan does NOT corrupt lockAlpha external straight texture.
    Plan plan(32,32,{Filter::nearest,Alpha::premultiplied,1});
    plan.add(frameUncropped,xform,0,0,{{0,0,32,32}});
    plan.bin();
    std::vector<SaColor> out(32*32);
    renderCpu(plan,source->asset().textures,{out.data(),32,32,32*16,Format::rgba32f},false,{pv8});
    float aB=128.f/255.f;
    // Slot 0 premul red = aB (because lockAlpha keeps it straight), under slot 1 (a=aB, premul b=1):
    CHECK_NEAR(out[6*32+6].r,aB*(1.f-aB),1e-3f);
    CHECK_NEAR(out[6*32+6].g,0.f,1e-3f);
    CHECK_NEAR(out[6*32+6].b,1.f,1e-3f);
    CHECK_NEAR(out[6*32+6].a,aB+aB*(1.f-aB),1e-3f);
    // Pixel (2,2) is outside window (4..12) => slot 0 contributes transparent, only blue slot 1 shows!
    CHECK_NEAR(out[2*32+2].r,0.f,1e-3f);
    CHECK_NEAR(out[2*32+2].g,0.f,1e-3f);
    CHECK_NEAR(out[2*32+2].b,1.f,1e-3f);
    CHECK_NEAR(out[2*32+2].a,aB,1e-3f);

    // 2. Trimmed mode restricts slot 0 to [8..24) x [8..24), so (6,6) has NO red, while (10,10) DOES have red!
    Plan trimmedPlan(32,32,{Filter::nearest,Alpha::automatic,1});
    trimmedPlan.add(projTrimmed,0,0,{{0,0,32,32}});
    trimmedPlan.bin();
    renderCpu(trimmedPlan,source->asset().textures,{out.data(),32,32,32*16,Format::rgba32f},false,{pv8});
    CHECK_NEAR(out[6*32+6].r,0.f,1e-3f);
    CHECK_NEAR(out[10*32+10].r,aB*(1.f-aB),1e-3f);

    // 3. AE 16bpc (0..32768) and 32f HDR (>1.0) and BGRA32F formats.
    std::vector<uint16_t> argb16(4*4*4);
    for (size_t i=0;i<16;++i) { argb16[4*i]=16384; argb16[4*i+1]=32768; argb16[4*i+2]=0; argb16[4*i+3]=0; } // a=0.5, r=1 straight -> premul r=0.5
    PageView pv16{};
    pv16.rgba=reinterpret_cast<const unsigned char*>(argb16.data());
    pv16.width=4; pv16.height=4; pv16.rowBytes=4*8; pv16.format=SA_PIXEL_AE_ARGB16;
    pv16.pma=0; pv16.lockAlpha=true; pv16.windowed=true; pv16.refWidth=4; pv16.refHeight=4;
    Plan onlyBack(32,32,{Filter::nearest,Alpha::automatic,1,{1},0});
    onlyBack.add(frameUncropped,xform,0,0,{{0,0,4,4}});
    onlyBack.bin();
    renderCpu(onlyBack,source->asset().textures,{out.data(),32,32,32*16,Format::rgba32f},false,{pv16});
    CHECK_NEAR(out[16*32+16].a,.5f,1e-4f);
    CHECK_NEAR(out[16*32+16].r,.5f,1e-4f);

    std::vector<float> argb32(4*4*4);
    for (size_t i=0;i<16;++i) { argb32[4*i]=1.f; argb32[4*i+1]=2.5f; argb32[4*i+2]=-0.25f; argb32[4*i+3]=0.5f; }
    PageView pv32{};
    pv32.rgba=reinterpret_cast<const unsigned char*>(argb32.data());
    pv32.width=4; pv32.height=4; pv32.rowBytes=4*16; pv32.format=SA_PIXEL_AE_ARGB32F;
    pv32.pma=0; pv32.lockAlpha=true; pv32.windowed=true; pv32.refWidth=4; pv32.refHeight=4;
    renderCpu(onlyBack,source->asset().textures,{out.data(),32,32,32*16,Format::rgba32f},false,{pv32});
    CHECK_NEAR(out[16*32+16].r,2.5f,1e-5f);
    CHECK_NEAR(out[16*32+16].g,-0.25f,1e-5f);
    CHECK_NEAR(out[16*32+16].b,0.5f,1e-5f);

    // 4. Out-of-range empty replacement (rgba == nullptr) renders transparent, not original green.
    PageView pvEmpty{};
    pvEmpty.pma=0; pvEmpty.lockAlpha=true; pvEmpty.windowed=true; pvEmpty.refWidth=32; pvEmpty.refHeight=32;
    renderCpu(onlyBack,source->asset().textures,{out.data(),32,32,32*16,Format::rgba32f},false,{pvEmpty});
    CHECK_NEAR(out[16*32+16].a,0.f,1e-6f);
    CHECK_NEAR(out[16*32+16].g,0.f,1e-6f);

    // 5. Split-layer residual compositing with replaced slot matches unsplit render exactly.
    Plan fullPlan(32,32,{Filter::linear,Alpha::automatic,2});
    fullPlan.add(frameUncropped,xform,0,0,{{0,0,32,32}}); fullPlan.bin();
    Plan backPlan(32,32,{Filter::linear,Alpha::automatic,2,{1},0});
    backPlan.add(frameUncropped,xform,0,0,{{0,0,32,32}}); backPlan.bin();
    Plan frontPlan(32,32,{Filter::linear,Alpha::automatic,2,{1},1});
    frontPlan.add(frameUncropped,xform,0,0,{{0,0,32,32}}); frontPlan.bin();
    std::vector<SaColor> fullPx(32*32),backPx(32*32),frontPx(32*32);
    renderCpu(fullPlan,source->asset().textures,{fullPx.data(),32,32,32*16,Format::rgba32f},false,{pv8});
    renderCpu(backPlan,source->asset().textures,{backPx.data(),32,32,32*16,Format::rgba32f},false,{pv8});
    renderCpu(frontPlan,source->asset().textures,{frontPx.data(),32,32,32*16,Format::rgba32f},false,{pv8});
    for (size_t i=0;i<fullPx.size();++i) {
        auto c=raster::blend(backPx[i],frontPx[i],SA_NORMAL);
        CHECK_NEAR(c.r,fullPx[i].r,1e-5f); CHECK_NEAR(c.g,fullPx[i].g,1e-5f);
        CHECK_NEAR(c.b,fullPx[i].b,1e-5f); CHECK_NEAR(c.a,fullPx[i].a,1e-5f);
    }

    // 6. hitSlot treats replaced slot by triangle coverage even if original pixels are transparent.
    CHECK(hitSlot(frameUncropped,xform,source->asset().textures,Filter::linear,{2.f,2.f},{0})==1);
    std::vector<int> onlySlot0={0};
    // Hide front slot by passing only back draw
    SaFrame backOnly=frameUncropped; backOnly.draw_count=1;
    CHECK(hitSlot(backOnly,xform,source->asset().textures,Filter::linear,{2.f,2.f},onlySlot0)==0);

    // 7. fetchWindowed tolerates small float rounding at [0, 1] UV boundaries while rejecting out-of-range UVs.
    for (bool nearest:{true,false}) {
        auto c0=raster::fetchWindowed(pv16,-5e-5f,-5e-5f,nearest);
        auto c1=raster::fetchWindowed(pv16,1.00005f,1.00005f,nearest);
        CHECK_NEAR(c0.a,.5f,1e-4f); CHECK_NEAR(c0.r,.5f,1e-4f);
        CHECK_NEAR(c1.a,.5f,1e-4f); CHECK_NEAR(c1.r,.5f,1e-4f);
        auto outNeg=raster::fetchWindowed(pv16,-1e-2f,.5f,nearest);
        auto outPos=raster::fetchWindowed(pv16,.5f,1.01f,nearest);
        CHECK_NEAR(outNeg.a,0.f,1e-6f);
        CHECK_NEAR(outPos.a,0.f,1e-6f);
    }
}

int SAE_MAIN {
    return runTest([&] {
        if (argc==3 && fs::path(argv[1])=="--blend") return officialBlends(argv[2]);
        pixels();
        triangleWeights();
        slotTextureReplacement();
        streamed();
        sparseRegions();
        filtering();
        distantTexture();
        if (argc==3 && fs::path(argv[1])=="--ocio") {
            colorPrecision(fs::path(argv[2]).u8string());
            return;
        }
        colorPrecision();
        animatedCuts();
        blends();
        if (argc>1) split(fs::path(argv[1])/L"3.8/spineboy__export/spineboy-pro.skel");
    });
}
