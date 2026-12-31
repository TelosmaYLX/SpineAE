#include "effect/effect.h"
#include "effect/projection.h"
#include "check.h"
#include "fixture.h"

using namespace sae;
using namespace sae::ae;
using namespace sae::ae::effect;

static void checkMeshEdges(Version version,const std::string& tag) {
    auto asset=fixture();
    asset.header={version,tag,false};
    std::string attachments=R"({"back":{"tile01":{"width":10,"height":10}},
        "empty":{"tile01":{"width":10,"height":10}},
        "faded":{"tile01":{"width":10,"height":10}},
        "front":{"tile02":{"type":"mesh","uvs":[0,0,1,0,1,1,0,1],"hull":4,
        "vertices":[0,0,10,0,10,10,0,10],"triangles":[0,1,2,2,3,0],"edges":[0,2,2,4,4,6,6,0,4,0]}}})";
    auto skins=int(version)<38?R"({"default":)"+attachments+"}":R"([{"name":"default","attachments":)"+attachments+"}]";
    auto json=R"({"skeleton":{"spine":")"+tag+R"("},"bones":[{"name":"root"}],
        "slots":[{"name":"back","bone":"root","attachment":"tile01"},
                 {"name":"front","bone":"root","attachment":"tile02"},
                 {"name":"empty","bone":"root"},
                 {"name":"faded","bone":"root","color":"ffffff00","attachment":"tile01"}],
        "skins":)"+skins+R"(,"animations":{"idle":{}}})";
    asset.bytes.assign(json.begin(),json.end());
    asset.bytes.push_back(0);
    auto source=std::make_shared<Source>(std::move(asset));
    auto player=source->checkout();
    Timeline timeline(source->rig(),Playback{});
    auto pose=player.sample(timeline,0,SA_MESH_GUIDES);
    CHECK(pose.draw_count==2 && pose.mesh_edge_count==5);
    auto g=buildGuides(source->rig(),{},pose,{},0,{"back"},"front");
    CHECK(g.mesh.manual.empty() && g.mesh.interior.size()==1);
    CHECK(g.preview.manual.size()==1 && g.preview.interior.empty() && g.preview.boundary.size()==4);
    CHECK(player.sample(timeline,0,SA_DRAW).mesh_edge_count==0);
    Playback play;
    play.soloSlots={"back"};
    Timeline isolated(source->rig(),play);
    CHECK(player.sample(isolated,0,SA_DRAW).draw_count==1);
    auto hover=player.sample(isolated,0,SA_MESH_GUIDES,"front");
    auto outlines=buildGuides(source->rig(),{},hover,{},0,{"back"},"front");
    CHECK(hover.draw_count==2 && outlines.mesh.vertices.size()==4 && outlines.preview.manual.size()==1);
    CHECK(player.sample(isolated,0,SA_MESH_GUIDES).draw_count==1);
    CHECK(player.sample(isolated,0,SA_DRAW,"front").draw_count==1);
    play.soloSlots.clear();
    play.hiddenSlots={"front"};
    Timeline hidden(source->rig(),play);
    for (auto name:{"front","empty","faded"}) {
        auto preview=player.sample(hidden,0,SA_MESH_GUIDES,name);
        CHECK(preview.draw_count==2);
        CHECK(buildGuides(source->rig(),{},preview,{},0,{},name).preview.vertices.size()==4);
        CHECK(player.sample(hidden,0,SA_DRAW).draw_count==1);
    }
}

int main() {
    return runTest([] {
        PF_InData input{};
        PF_EventExtra event{};
        event.cbs.get_layer2comp_xform=[](void*,PF_ContextH,A_long,A_long,PF_FloatMatrix* m)->PF_Err {
            m->mat[0][0]=m->mat[1][1]=m->mat[2][2]=1;
            m->mat[2][0]=-40000;
            return 0;
        };
        event.cbs.get_comp2layer_xform=[](void*,PF_ContextH,A_long,A_long,A_long* exists,PF_FloatMatrix* m)->PF_Err {
            *exists=1;
            m->mat[0][0]=m->mat[1][1]=m->mat[2][2]=1;
            m->mat[2][0]=40000;
            return 0;
        };
        event.cbs.frame_to_source=[](void*,PF_ContextH,PF_FixedPoint* p)->PF_Err {
            p->x=p->x/64+65536;p->y/=32;
            return 0;
        };
        ViewerTransform transform(input,event);
        auto pixel=transform.project({41001,2});
        CHECK(pixel.x==64000 && pixel.y==64);
        CHECK(transform.toLayer(pixel).x==41001 && transform.toLayer(pixel).y==2);
        event.cbs.get_comp2layer_xform=[](void*,PF_ContextH,A_long,A_long,A_long* exists,PF_FloatMatrix*)->PF_Err {
            *exists=0;
            return 0;
        };
        try { ViewerTransform invalid(input,event);CHECK(false); } catch (NoProjection&) {}
        for (auto tag:{"3.5.51","3.6.32","3.7.90","3.8.99","4.0.31","4.1.17","4.2.43","4.3.75-beta","5.0.00-beta"})
            checkMeshEdges(Version((tag[0]-'0')*10+tag[2]-'0'),tag);
        auto asset=fixture();
        std::string json(asset.bytes.begin(),asset.bytes.end());
        auto pos=json.find(R"("joint","parent")");
        json.replace(pos,7,R"("左臂_L","length":140,"color":"ff6600ff")");
        json.replace(json.find("joint"),5,"左臂_L");
        asset.bytes.assign(json.begin(),json.end());
        auto source=std::make_shared<Source>(std::move(asset));
        Binding binding;
        Transform matrix{-1,0,0,1,320,60};
        SaMatrix bones[]={{35,0,1,0,0,1,1},{100,0,1,0,0,1,1}};
        SaFrame v{};
        v.bones=bones;v.bone_count=2;
        SaEdge clip{100,100,125,125};
        SaCubic path{{200,200,240,240},{0,40,40,0},0x123456ff,1};
        SaMatrix point{300,30,1,0,0,1,1};
        v.clip_edges=&clip; v.edge_count=1;
        v.paths=&path; v.path_count=1;
        v.points=&point; v.point_count=1;
        // Stationary playhead, full resolution, repeated wheel zooms. Sampling
        // physics again for each repaint blocks the composition viewer.
        ViewCache<Guides> cache;
        ViewKey key{{},99,1,60,5760,3240,source,0,Bones,{},{}};
        int samples=0;
        auto sample=[&] {
            ++samples;
            return buildGuides(source->rig(),binding,v,matrix,Bones);
        };
        for (float zoom:{.3333f,.292f,.219f,.5f,.219f,.3333f}) {
            cache.update(key,sample);
            auto handles=cache.value.handles;
            handles[1].start.x*=zoom;
            CHECK_NEAR(handles[1].start.x,220*zoom,1e-4);
            CHECK(samples==1 && cache.value.handles.size()==2);
        }
        auto changed=[&](ViewKey next) {
            auto before=samples;
            cache.update(next,sample);
            cache.update(next,sample);
            CHECK(samples==before+1);
            cache.update(key,sample);
            CHECK(samples==before+2);
        };
        auto edit=key; ++edit.stamp.a[0]; changed(edit);
        auto later=key; ++later.time; changed(later);
        auto drag=key; ++drag.preview; changed(drag);
        auto show=key; show.flags|=Points; changed(show);
        auto slot=key; slot.slots={"front"}; changed(slot);
        auto hover=key; hover.hoverSlot="back"; changed(hover);
        auto replacement=key; replacement.source.reset(); changed(replacement);
        auto prior=samples;
        cache.update(std::nullopt,sample);
        cache.update(std::nullopt,sample);
        cache.update(key,sample);
        CHECK(samples==prior+3);
        for (unsigned flags=0;flags<=allGuides;++flags) {
            auto guides=buildGuides(source->rig(),binding,v,matrix,flags);
            CHECK(guides.handles.size()==(flags&Bones?2:0)+(flags&Points?1:0));
            CHECK(guides.names.size()==(flags&Names?2:0));
            CHECK(guides.edges.size()==bool(flags&Clips));
            CHECK(guides.paths.size()==bool(flags&Paths));
            if (flags&Bones) {
                auto& arm=guides.handles[1];
                CHECK(arm.hoverHighlight(false) && !arm.hoverHighlight(true));
                CHECK(arm.target.name=="左臂_L" && arm.rgba==0xff6600ff);
                CHECK(arm.start.x==220 && arm.end.x==80 && arm.end.y==60);
            }
            if (flags&Points) {
                auto& pin=guides.handles.back();
                CHECK(pin.hoverHighlight(false) && pin.hoverHighlight(true));
                CHECK(pin.target.name=="target" && pin.target.slot=="pin");
                CHECK(pin.start.x==20 && pin.start.y==90);
            }
            if (flags&Names) CHECK(guides.names[1].name=="左臂_L" && guides.names[1].center.x==150);
            if (flags&Clips) CHECK(guides.edges[0][0].x==220 && guides.edges[0][1].y==185);
            if (flags&Paths) CHECK(guides.paths[0].rgba==0x123456ff && guides.paths[0].curves[0][1].y==100 && guides.paths[0].curves[0][3].x==80);
        }
        // A multi-segment path remains one read-only guide with no selectable handles.
        SaCubic segments[]={path,{{240,260,280,300},{0,-20,-20,0},path.rgba,0}};
        v.paths=segments; v.path_count=2;
        auto pathsOnly=buildGuides(source->rig(),binding,v,matrix,Paths);
        CHECK(pathsOnly.paths.size()==1 && pathsOnly.paths.front().curves.size()==2);
        CHECK(pathsOnly.handles.empty() && pathsOnly.edges.empty());
        auto rig=source->rig();
        Binding controlled;
        controlled.boneDrivers={{rig.bones[0].name,17,0},{rig.bones[1].name,19,1}};
        auto handles=buildGuides(rig,controlled,v,matrix,Bones).handles;
        CHECK(handles[0].axis.x==221 && handles[0].axisY.y==124);
        CHECK(handles[1].axis.x==156 && handles[1].axisY.y==124);
        auto tiny=buildGuides(rig,controlled,v,{1e-7f,0,0,1e-7f,40000,40000},Bones).handles;
        CHECK(tiny[1].axis.x>tiny[1].start.x && tiny[1].axisY.y>tiny[1].start.y);
        auto unbound=buildGuides(rig,binding,v,matrix,Bones);
        CHECK(unbound.handles[0].shape==sae::ae::Handle::zero && unbound.handles[0].axis.x==221);
        CHECK(unbound.handles[1].shape==sae::ae::Handle::solid);
        for (auto group:{&rig.ik,&rig.transform,&rig.path,&rig.physics,&rig.slider}) {
            group->push_back({"test",0,0,{1}});
            auto constrained=buildGuides(rig,binding,v,matrix,Bones);
            CHECK(constrained.handles[1].shape==sae::ae::Handle::hollow);
            CHECK(constrained.handles[0].shape==sae::ae::Handle::zero);
            group->clear();
        }
        rig.bones[1].length=.1f;
        CHECK(buildGuides(rig,binding,v,matrix,Bones).handles[1].shape==sae::ae::Handle::solid);
        // Reference basis tracks median positive setup length through the layer matrix,
        // falling back to 60 Spine units when all bones are zero-length.
        {
            auto checkRef=[&](const Rig& r,float expected) {
                auto g=buildGuides(r,binding,v,matrix,Bones);
                CHECK_NEAR(g.reference[0].x,285.f,1e-4);
                CHECK_NEAR(g.reference[0].y,60.f,1e-4);
                CHECK_NEAR(std::hypot(g.reference[1].x-g.reference[0].x,g.reference[1].y-g.reference[0].y),expected,1e-4);
                CHECK_NEAR(std::hypot(g.reference[2].x-g.reference[0].x,g.reference[2].y-g.reference[0].y),expected,1e-4);
            };
            auto sized=source->rig();
            checkRef(sized,140.f);
            sized.bones.push_back({"b2",0,20.f});
            sized.bones.push_back({"b3",0,60.f});
            checkRef(sized,60.f);
            for (auto& bone:sized.bones) bone.length=0;
            checkRef(sized,60.f);
            CHECK(pathsOnly.reference[0].x==0 && pathsOnly.reference[1].x==0);
        }
        auto player=source->checkout();
        Playback play;
        Timeline timeline(source->rig(),play);
        auto frame=player.sample(timeline,0,SA_MESH_GUIDES);
        CHECK(frame.draw_count==1 && frame.vertex_count==4);
        auto quad=buildGuides(source->rig(),binding,frame,matrix,Bones,{"shape"});
        CHECK(quad.mesh.vertices.size()==4 && quad.mesh.boundary.size()==4 && quad.mesh.interior.size()==1);
        CHECK(quad.handles.size()==2);
        auto& first=frame.vertices[frame.indices[0]];
        CHECK(quad.mesh.vertices[0].x==320-first.x && quad.mesh.vertices[0].y==60+first.y);
        CHECK(buildGuides(source->rig(),binding,frame,matrix,0,{"pin"}).mesh.vertices.empty());
        CHECK(buildGuides(source->rig(),binding,frame,matrix,Bones).mesh.vertices.empty());
        auto preview=buildGuides(source->rig(),binding,frame,matrix,0,{"pin"},"shape");
        CHECK(preview.preview.vertices.size()==4 && preview.mesh.vertices.empty());
        auto picked=buildGuides(source->rig(),binding,frame,matrix,0,{"shape"},"shape");
        CHECK(picked.preview.vertices.empty() && picked.mesh.vertices.size()==4);
        // Transparent texels on the front slot expose the next textured slot.
        auto pages=source->asset().textures;
        pages.push_back(pages.front());
        pages[1].rgba[3]=0;
        SaDraw draws[]={frame.draws[0],frame.draws[0]};
        draws[1].page=1;
        draws[1].slot=1;
        frame.draws=draws;
        frame.draw_count=2;
        SaVertex vertices[]={{0,0,0,0},{10,0,1,0},{0,10,0,1}};
        uint32_t indices[]={0,1,2};
        frame.vertices=vertices;frame.indices=indices;
        frame.vertex_count=frame.index_count=3;
        draws[0].start=draws[1].start=0;
        draws[0].count=draws[1].count=3;
        auto hit=[&](float x,float y) {return hitSlot(frame,matrix,pages,Filter::nearest,matrix.map(x,y));};
        // The original region only spans the transparent first texel. The
        // synthetic triangle above uses full-page UVs for the following checks.
        CHECK(hit(2,1)==0 && hit(7,1)==0);
        draws[0].patch=draws[1].patch={0,0,2,1,0,2,1};
        CHECK(hit(2,1)==0 && hit(7,1)==1 && hit(8,8)==-1);
        draws[1].light.a=0;
        CHECK(hit(7,1)==0);
        std::swap(draws[0],draws[1]);
        draws[0].light.a=1;
        CHECK(hit(7,1)==0);
        auto meshAsset=fixture();
        std::string meshJson=R"({
          "skeleton":{"spine":"4.2.43"},"bones":[{"name":"root"}],
          "slots":[{"name":"mask","bone":"root","attachment":"clip"},
                   {"name":"cloth","bone":"root","attachment":"tile01"}],
          "skins":[{"name":"default","attachments":{
            "mask":{"clip":{"type":"clipping","end":"cloth","vertexCount":3,"vertices":[0,0,0,3,3,0]}},
            "cloth":{"tile01":{"type":"mesh","uvs":[0,0,1,0,1,1,0,1,0.5,0.5],
              "triangles":[0,1,4,1,2,4,2,3,4,3,0,4],"hull":4,
              "edges":[0,2,2,4,4,6,6,0,8,0,4,8],
              "vertices":[0,0,10,0,10,10,0,10,5,5]}}}}],
          "animations":{"move":{"bones":{"root":{"translate":[{},{"time":1,"x":10}]}},
            "slots":{"cloth":{"attachment":[{"time":0.75,"name":null}]}}}}
        })";
        meshAsset.bytes.assign(meshJson.begin(),meshJson.end());
        meshAsset.bytes.push_back(0);
        auto cloth=std::make_shared<Source>(std::move(meshAsset));
        auto& ranges=cloth->rig().clipping;
        CHECK(ranges.size()==1 && ranges[0].start==0 && ranges[0].end==1);
        auto clothPlayer=cloth->checkout();
        play.tracks[0].actions={{0,"move"}};
        Timeline motion(cloth->rig(),play);
        auto meshAt=[&](double t) {
            auto sample=clothPlayer.sample(motion,t,SA_MESH_GUIDES);
            return buildGuides(cloth->rig(),binding,sample,matrix,Clips,{"cloth"});
        };
        auto clipped=clothPlayer.sample(motion,0,SA_DRAW);
        CHECK(hitSlot(clipped,matrix,cloth->asset().textures,Filter::linear,matrix.map(1,1))==1);
        CHECK(hitSlot(clipped,matrix,cloth->asset().textures,Filter::linear,matrix.map(5,5))==-1);
        CHECK(!clipped.mesh_edge_count);
        SlotProbe probe{cloth,Pose(clipped,matrix),Filter::linear};
        auto guides=meshAt(0);
        // The second sample reuses the runtime buffers. The viewer must still
        // pick the clipped surface and preview the full original attachment.
        auto name=probe.at(matrix.map(1,1));
        CHECK(name=="cloth" && probe.at(matrix.map(5,5)).empty());
        auto hovered=buildGuides(cloth->rig(),binding,clothPlayer.sample(motion,0,SA_MESH_GUIDES),matrix,0,{},name);
        CHECK(hovered.preview.vertices.size()==5 && hovered.mesh.vertices.empty());
        CHECK(hovered.preview.manual==guides.mesh.manual && guides.mesh.manual.size()==2);
        CHECK(guides.mesh.manual[0][0]==0 && guides.mesh.manual[0][1]==2);
        CHECK(guides.mesh.manual[1][0]==3 && guides.mesh.manual[1][1]==2);
        auto plain=clothPlayer.sample(motion,0,SA_MESH_GUIDES);
        plain.mesh_edge_count=0;
        auto unmarked=buildGuides(cloth->rig(),binding,plain,matrix,0,{"cloth"});
        CHECK(unmarked.mesh.manual.empty() && unmarked.mesh.interior.size()==4);
        CHECK(probe.at(matrix.map(1,1))==name && SlotProbe{}.at({}).empty());
        CHECK(guides.mesh.vertices.size()==5 && guides.mesh.boundary.size()==4 && guides.mesh.interior.size()==2);
        CHECK(guides.edges.size()==3 && guides.mesh.vertices[2].x==315);
        CHECK_NEAR(meshAt(.5).mesh.vertices[2].x,310,.001);
        play.hiddenKeys={{0,{}},{.25,{"cloth"}}};
        Timeline keyed(cloth->rig(),play);
        auto hiddenPose=clothPlayer.sample(keyed,.5,SA_MESH_GUIDES,"cloth");
        auto hiddenMesh=buildGuides(cloth->rig(),binding,hiddenPose,matrix,Clips,{},"cloth");
        CHECK(hiddenMesh.preview.vertices.size()==5 && hiddenMesh.preview.manual==guides.mesh.manual);
        CHECK_NEAR(hiddenMesh.preview.vertices[2].x,310,.001);
        CHECK(clothPlayer.sample(keyed,.5,SA_DRAW).draw_count==0);
        CHECK(clothPlayer.sample(motion,.8,SA_DRAW).draw_count==0);
        auto detached=clothPlayer.sample(motion,.8,SA_MESH_GUIDES,"cloth");
        auto setupMesh=buildGuides(cloth->rig(),binding,detached,matrix,0,{},"cloth");
        CHECK(setupMesh.preview.vertices.size()==5);
        CHECK_NEAR(setupMesh.preview.vertices[2].x,307,.001);
        CHECK(clothPlayer.sample(motion,.8,SA_DRAW).draw_count==0);
        bones[1].active=point.active=0;
        auto active=buildGuides(source->rig(),binding,v,matrix,allGuides);
        CHECK(active.handles.size()==1 && active.names.size()==1);
    });
}
