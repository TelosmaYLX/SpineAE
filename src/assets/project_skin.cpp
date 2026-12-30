#include "project.h"
#include <unordered_map>

namespace sae::assets::project {
// Project records are tagged. The editor may serialize the same fields in
// different orders, including a slot nested in its setup attachment.
bool skinField(Reader& r,Node& n,int tag) {
    auto object=[&](int type=0) { r.obj(n,tag,type); return true; };
    auto integer=[&] { n.fields[tag]=r.zig(); return true; };
    auto flag=[&] { n.fields[tag]=bool(r.u8()); return true; };
    auto number=[&] { n.fields[tag]=r.f32(); return true; };
    auto text=[&] { n.fields[tag]=r.str(); return true; };
    switch(n.type) {
    case 13: // Slot
        switch(tag) {
        case 0: return object(11);
        case 1: return text();
        case 2: return object(12);
        case 3: case 6: case 12: return flag();
        // Editor sequence preview index (-1 or a frame), independent of setup.
        case 13: return integer();
        case 4: case 5: case 8: case 9: case 10: case 11: case 16: return object();
        case 7: case 14: return object(Enum);
        case 15: return number();
        }
        return false;
    case 34: // Skin
        switch(tag) {
        case 0: return object(11);
        case 1: return text();
        case 2: case 5: case 6: case 7: case 8: return object();
        case 3: case 4: return flag();
        }
        return false;
    case 53: case 71: // Bindings for vector shapes and meshes
        if(tag==3 && n.type==53) {
            if(r.var()!=17) r.fail();
            return object(Empty);
        }
        return tag>=0 && tag<=4 && object();
    case 54: // Per-bone weights and positions for one vertex
        return (tag==0 || tag==1) && object();
    case 123: // Image sequence
        return tag>=1 && tag<=4 && integer();
    case 43: // Region
        if(r.schema==0) {
            // The original region layout predates the base attachment fields.
            if(tag>=2 && tag<=6) tag+=4;
            else if(tag==9 || tag==10) tag+=2;
            else if(tag==12) tag=3;
            else if(tag==7) { r.f32();return true; }
            else if(tag==8 || tag==11) { r.u8();return true; }
        }
        if(tag>=6 && tag<=12) return number();
        if(tag==13) return text();
        if(tag==14 || tag==15) return object();
        break;
    case 44: // Skin placeholder
        if(tag==125) return flag();
        break;
    case 83: // Point
        if(tag>=6 && tag<=8) return number();
        if(tag==9) return object();
        break;
    case 46: case 52: case 69: case 84:
        if(n.type==46) { // Mesh
            switch(tag) {
            case 12: case 13: case 15: case 26: case 36: return object();
            case 14: return text();
            case 16: case 17: return number();
            case 27: case 34: return flag();
            }
        } else if(n.type==69) { // Path
            if(tag==12 || tag==13) return flag();
            if(tag==15) return object(FloatArray);
        } else if(n.type==84) { // Clipping
            if(tag==12) return object(13);
            if(tag==13 || tag==14) return flag();
        }
        switch(tag) {
        case 7: case 37: return integer();
        case 6: case 8: case 18: case 24: case 28: case 29: case 31: return object();
        case 9: case 10: case 11: case 19: case 20: case 21: return number();
        case 23: return object();
        case 22: case 25: case 30: return flag();
        }
        break;
    default: return false;
    }
    // Base attachment
    switch(tag) {
    case 0: return object(13);
    case 1: return text();
    case 4: return object(44);
    case 32: return object(34);
    case 3: case 5: case 33: case 35: return flag();
    }
    return false;
}

namespace {
using Indices=std::unordered_map<Node*,size_t>;

const Json& array(Reader& r,Node& n,int tag) {
    auto* data=n.ref(tag);
    if(!data || !data->value.is_array()) r.fail();
    return data->value;
}

void color(Json& out,Node& n,int tag) {
    if(auto* c=n.ref(tag); c && c->value!="ffffffff") out["color"]=c->value;
}

std::string attachmentKey(Node& n) {
    auto* placeholder=n.ref(4);
    return placeholder?placeholder->name():n.name();
}

template<class Emit>
void influences(Reader& r,Node& point,size_t boneCount,Emit emit) {
    auto& weights=array(r,point,0);
    if(weights.size()!=boneCount) r.fail();
    for(size_t i=0;i<boneCount;++i)
        if(weights[i]!=0) emit(i,weights[i]);
}

// In the project, each vertex stores dense parallel arrays indexed by the
// mesh's local bone list. Runtime data only carries nonzero influences.
size_t vertices(Reader& r,Node& n,const Indices& indices,Json& out) {
    auto* binding=n.ref(28)?n.ref(28):n.ref(23);
    if(!binding && n.ref(6)) {
        auto& xy=array(r,n,6);
        if(xy.size()%2) r.fail();
        out["vertices"]=xy;
        return xy.size()/2;
    }
    if(!binding || (binding->type!=53 && binding->type!=71)) r.fail();
    auto& bones=binding->list(1);
    auto& points=binding->list(2);
    auto& result=out["vertices"]=Json::array();
    bool weighted=n.get(n.ref(23)?25:30)==true;
    for(auto* point:points) {
        if(!point || point->type!=54) r.fail();
        auto& xy=array(r,*point,1);
        if(!weighted) {
            if(xy.size()!=2) r.fail();
            result.push_back(xy[0]);
            result.push_back(xy[1]);
            continue;
        }
        if(xy.size()!=bones.size()*2) r.fail();
        size_t start=result.size();
        result.push_back(0);
        int count=0;
        influences(r,*point,bones.size(),[&](size_t i,const Json& weight) {
            auto it=indices.find(bones[i]);
            if(it==indices.end()) r.fail();
            result.push_back(it->second);
            result.push_back(xy[2*i]);
            result.push_back(xy[2*i+1]);
            result.push_back(weight);
            ++count;
        });
        if(!count) r.fail();
        result[start]=count;
    }
    return points.size();
}

Json attachment(Reader& r,Node& n,const Indices& indices) {
    Json out=Json::object();
    if(n.type==83) {
        out={{"type","point"},{"x",n.get(6)},{"y",n.get(7)},{"rotation",n.get(8)}};
        color(out,n,9);
        return out;
    }
    if(n.type==43 || n.type==46) {
        bool region=n.type==43;
        auto& path=n.get(region?13:14);
        if(path.is_string() && path!="" && path!=n.name()) out["path"]=path;
        out["width"]=n.get(region?11:16);
        out["height"]=n.get(region?12:17);
        if(auto* seq=n.ref(region?15:36)) {
            if(seq->type!=123 || seq->get(4)<0 || seq->get(4)>=seq->get(2)) r.fail();
            auto& sequence=out["sequence"];
            sequence["count"]=seq->get(2);
            if(seq->get(1)!=1) sequence["start"]=seq->get(1);
            if(seq->get(3)!=0) sequence["digits"]=seq->get(3);
            if(seq->get(4)!=0) sequence[r.line>=43?"setup":"setupIndex"]=seq->get(4);
        }
    }
    if(n.type==43) {
        color(out,n,14);
        out["x"]=n.get(6);
        out["y"]=n.get(7);
        out["scaleX"]=n.get(8);
        out["scaleY"]=n.get(9);
        out["rotation"]=n.get(10);
        return out;
    }
    color(out,n,n.type==46 && n.ref(15)?15:31);
    if(auto* parent=n.ref(26)) {
        if(parent->type!=46 || parent==&n || !parent->ref(0)) r.fail();
        out["type"]="linkedmesh";
        out[r.line>=43?"source":"parent"]=attachmentKey(*parent);
        if(r.line>=43 && parent->ref(0)!=n.ref(0)) out["slot"]=parent->ref(0)->name();
        if(auto* skin=parent->ref(32)) out["skin"]=skin->name();
        if(n.get(27)==false) out["timelines"]=false;
        return out;
    }
    size_t count=vertices(r,n,indices,out);
    if(n.type!=46) out["vertexCount"]=count;
    switch(n.type) {
    case 46:
        out["type"]="mesh";
        out["uvs"]=array(r,n,12);
        if(out["uvs"].size()!=count*2 || n.get(7)<0 || n.get(7)>count*2) r.fail();
        out["triangles"]=array(r,n,13);
        out["hull"]=n.get(7).get<int>()/2;
        if(n.ref(8)) out["edges"]=array(r,n,8);
        break;
    case 52: out["type"]="boundingbox"; break;
    case 69:
        out["type"]="path";
        out["closed"]=n.get(12);
        out["constantSpeed"]=n.get(13);
        out["lengths"]=array(r,n,15);
        if(count!=out["lengths"].size()*3) r.fail();
        break;
    case 84:
        out["type"]="clipping";
        if(auto* end=n.ref(12)) out["end"]=end->name();
        if(n.get(13)==true) out["convex"]=true;
        if(n.get(14)==true) out["inverse"]=true;
        break;
    default: r.fail();
    }
    return out;
}
}

// Deform frames follow the same dense bone order as setup vertices. Compact
// the offsets in place, preserving the order of the surviving bone pairs.
void deformVertices(Reader& r,Json& vertices,Node* attachment) {
    auto* binding=attachment?attachment->ref(attachment->ref(23)?23:28):nullptr;
    if(!binding || !vertices.is_array() || vertices.size()%2) r.fail();
    auto& points=binding->list(2);
    if(attachment->get(attachment->ref(23)?25:30)!=true) {
        if(vertices.size()>points.size()*2) r.fail();
        return;
    }
    size_t stride=binding->list(1).size();
    if(vertices.size()>points.size()*stride*2) r.fail();
    size_t base=0,write=0;
    for(auto* point:points) {
        if(!point || point->type!=54) r.fail();
        influences(r,*point,stride,[&](size_t i,const Json&) {
            size_t src=base+i*2;
            if(src>=vertices.size()) return;
            if(write!=src) {
                vertices[write]=vertices[src];
                vertices[write+1]=vertices[src+1];
            }
            write+=2;
        });
        base+=stride*2;
        if(base>=vertices.size()) break;
    }
    vertices.erase(vertices.begin()+write,vertices.end());
}

void skins(Reader& r,Node& skeleton,Json& out) {
    Indices bones,slots,skins;
    for(auto* bone:skeleton.list(4)) bones[bone]=bones.size();
    Json draw=Json::array();
    for(auto* n:skeleton.list(13)) {
        if(!n || n->type!=13 || !n->ref(2)) r.fail();
        Json slot={{"name",n->name()},{"bone",n->ref(2)->name()}};
        if(r.line>=43 && n->get(3)==false) slot["visible"]=false;
        color(slot,*n,5);
        if(n->get(12)==true && n->ref(11))
            slot["dark"]=n->ref(11)->value.get<std::string>().substr(0,6);
        if(n->get(6)==true) slot["blend"]="additive";
        if(auto* mode=n->ref(7)) {
            static constexpr const char* blends[]={"normal","additive","multiply","screen"};
            int id=mode->value.get<int>();
            if(id<1 || id>4) r.fail();
            if(id>1) slot["blend"]=blends[id-1];
        }
        if(auto* setup=n->ref(9);setup && setup->get(5)!=false) slot["attachment"]=setup->name();
        slots[n]=draw.size();
        draw.push_back(std::move(slot));
    }
    Json all=Json::array();
    all.push_back({{"name","default"},{"attachments",Json::object()}});
    skins[nullptr]=0;
    for(auto* skin:skeleton.list(8)) {
        if(!skin || skin->type!=34) r.fail();
        Json data={{"name",skin->name()},{"attachments",Json::object()}};
        for(auto* bone:skin->list(6)) {
            if(!bone) r.fail();
            data["bones"].push_back(bone->name());
        }
        for(auto* c:skin->list(7)) {
            if(!c) r.fail();
            if(c->type==72) data["path"].push_back(c->name());
            if(c->type==56) data["ik"].push_back(c->name());
            if(c->type==65) data["transform"].push_back(c->name());
            if(c->type==121) data["physics"].push_back(c->name());
            if(c->type==147) data["slider"].push_back(c->name());
        }
        // Early projects carry the ownership link only on the skin.
        // Restore the reverse link for both setup attachments and deform keys.
        if(r.schema<=5) for(auto* item:skin->list(2)) item->links[32]=skin;
        skins[skin]=all.size();
        all.push_back(std::move(data));
    }
    for(auto* n:skeleton.list(6)) {
        if(!n) r.fail();
        // Editor-only images (for example a tracing background) are not exported.
        if(n->get(5)==false) continue;
        auto slot=slots.find(n->ref(0));
        auto skin=skins.find(n->ref(32));
        if(slot==slots.end() || skin==skins.end()) r.fail();
        if(n->get(3)==true) draw[slot->second]["attachment"]=n->name();
        if(n->type==44) continue;
        auto key=attachmentKey(*n);
        Json value=attachment(r,*n,bones);
        if(key!=n->name()) value["name"]=n->name();
        all[skin->second]["attachments"][slot->first->name()][key]=std::move(value);
    }
    out["slots"]=std::move(draw);
    if(all.size()>1 || !all[0]["attachments"].empty()) out["skins"]=std::move(all);
}
}
