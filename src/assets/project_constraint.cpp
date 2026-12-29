#include "project.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_set>

namespace sae::assets::project {
namespace {
enum { Ik=56, Transform=65, Path=72, Physics=121, Slider=147 };
constexpr const char* properties[]={"rotate","x","y","scaleX","scaleY","shearY"};
}

bool constraintField(Reader& r,Node& n,int tag) {
    auto object=[&](int type=0) { r.obj(n,tag,type); return true; };
    auto flag=[&] { n.fields[tag]=bool(r.u8()); return true; };
    auto number=[&] { n.fields[tag]=r.f32(); return true; };
    switch(n.type) {
    case Ik:
        switch(tag) {
        case 2: return object();
        case 3: return object(12);
        case 4: case 8: n.fields[tag]=r.zig(); return true;
        case 5: case 6: case 14: case 15: return number();
        case 7: case 9: case 10: case 11: case 12: case 13: case 16: case 17: return flag();
        case 18: return object(Enum);
        }
        break;
    case Transform:
        if((tag>=4 && tag<=14) || (tag>=16 && tag<=18) || (tag>=23 && tag<=26)) return number();
        switch(tag) {
        case 3: return object(12);
        case 15: case 20: case 21: case 27: case 28: case 30: return flag();
        case 19: case 29: return object();
        case 31: return object(Ranges);
        }
        break;
    case Path:
        if((tag>=4 && tag<=10) || tag==12 || tag==13 || tag==23 || tag==24) return number();
        switch(tag) {
        case 2: return object();
        case 3: return object(13);
        case 11: return flag();
        case 14: case 15: case 16: return object(Enum);
        }
        break;
    case Physics:
        if(tag==3) return object(12);
        if(tag==35) return object(Enum);
        // The editor can store 0/0 when both rotation and shear are off.
        if(tag==7 && r.data.size()-r.pos>=4 && !std::memcmp(r.data.data()+r.pos,"\x7f\xc0\0\0",4)) {
            r.pos+=4;
            n.fields[tag]=0.f;
            return true;
        }
        if((tag>=4 && tag<=21) || tag==23 || tag==24 || tag==33) return number();
        if(tag>=25 && tag<=31) return flag();
        break;
    case Slider:
        switch(tag) {
        case 2: return object(18);
        case 4: case 5: case 6: case 7: case 12: case 14: case 15: return number();
        case 8: case 9: case 13: return flag();
        case 10: return object(12);
        case 11: return object();
        }
        break;
    default: return false;
    }
    switch(tag) {
    case 0: return object(11);
    case 1: n.fields[tag]=r.str(); return true;
    case 22: case 32: return object();
    case 34: case 126: return flag();
    default: return false;
    }
}

bool constraintData(Reader& r,Node& n) {
    // 4.3 stores property mappings as a source followed by packed targets.
    if(n.type>=134 && n.type<=139) {
        n.fields[0]=r.f32();
        int count=r.var();
        if(count<0 || count>6) r.fail();
        for(int i=0;i<count;++i) {
            int axis=r.var();
            if(axis<140 || axis>145) r.fail();
            n.fields[axis]=Json::array({r.f32(),r.f32(),r.f32()});
        }
        return true;
    }
    if(n.type==Ranges) {
        int size=r.var();
        if(size<1 || size>25) r.fail();
        for(int i=1;i<size;++i) if(r.u8()) r.f32();
        return true;
    }
    return false;
}

namespace {
void scaleY(Reader& r,Node& n,Json& item) {
    const auto* mode=n.ref(n.type==Ik?18:35);
    if(r.line<43) {
        if(n.type==Ik && n.get(13)==true) item["uniform"]=true;
        return;
    }
    // The first 4.3 betas still use the old IK uniform flag.
    if(mode) {
        static constexpr const char* names[]={"none","uniform","volume"};
        int index=mode->value.get<int>();
        if(index<1 || index>3) r.fail();
        item["scaleY"]=names[index-1];
    } else if(n.type==Ik && n.get(13)==true) item["scaleY"]="uniform";
}

void physics(Reader& r,Node& n,Json& item) {
    float step=n.get(4).get<float>();
    if(step<0.000001f || step>1) r.fail();
    item["fps"]=int(std::round(1.f/step));
    item["x"]=n.get(5);
    item["y"]=n.get(6);
    item["scaleX"]=n.get(8);
    scaleY(r,n,item);
    // The larger slider sets the total. Their ratio splits it across axes.
    double rotation=n.get(7).get<double>(),shear=n.get(9).get<double>();
    double factor=rotation+shear==0?0:(std::max)(rotation,shear)/(rotation+shear);
    item["rotate"]=rotation*factor;
    item["shearX"]=shear*factor;
    // Early 4.2 projects predate the limit field. Let the runtime use its default.
    if(n.get(33).is_number()) item["limit"]=n.get(33);
    for(auto [tag,key]:std::initializer_list<std::pair<int,const char*>>{
        {10,"inertia"},{12,"strength"},{14,"damping"},{16,"mass"},{18,"wind"},{20,"gravity"},{23,"mix"}}) {
        item[key]=n.get(tag);
        if(n.get(25+(tag-10)/2)==true) item[std::string(key)+"Global"]=true;
    }
}

void path(Reader& r,Node& n,Json& item) {
    auto mode=[&](int tag,std::initializer_list<const char*> values) {
        auto* e=n.ref(tag);
        if(!e) r.fail();
        int i=e->value.get<int>();
        if(i<1 || size_t(i)>values.size()) r.fail();
        return values.begin()[i-1];
    };
    item["positionMode"]=mode(16,{"fixed","percent"});
    item["spacingMode"]=mode(14,{"length","fixed","percent","proportional"});
    item["rotateMode"]=mode(15,{"tangent","chain","chainScale"});
    item["position"]=n.get(4);
    item["spacing"]=n.get(12);
    item["rotation"]=n.get(10);
    item["mixX"]=n.get(6);
    item["mixRotate"]=n.get(8);
    if(n.get(23).is_number()) item["mixY"]=n.get(23);
}

void transform(Reader& r,Node& n,Json& item) {
    int offsets=63,mixes=63;
    if(r.line>=43) {
        if(n.get(27)==true) item["localSource"]=true;
        if(n.get(28)==true) item["localTarget"]=true;
        if(n.get(21)==true) item["additive"]=true;
        if(n.get(30)==true) item["clamp"]=true;
        // Offsets belong to the source. Mixes belong to the target axes.
        offsets=mixes=0;
        for(auto* source:n.list(29)) {
            int from=source->type-134;
            if(from<0 || from>=6) r.fail();
            offsets|=1<<from;
            auto& prop=item["properties"][properties[from]];
            if(source->get(0)!=0) prop["offset"]=source->get(0);
            for(int to=0;to<6;++to) {
                const auto& map=source->get(140+to);
                if(map.is_null()) continue;
                mixes|=1<<to;
                auto& dest=prop["to"][properties[to]]=Json::object();
                if(map[0]!=0) dest["offset"]=map[0];
                if(map[1]!=1) dest["max"]=map[1];
                if(map[2]!=1) dest["scale"]=map[2];
            }
        }
        // World translation on either axis uses both local offsets.
        constexpr int translation=(1<<1)|(1<<2);
        if(n.get(27)!=true && (offsets&translation)) offsets|=translation;
    } else {
        if(n.get(20)==true) item["local"]=true;
        if(n.get(21)==true) item["relative"]=true;
    }
    auto axis=[&](int i,int offset,const char* key,int mix,const char* mixKey) {
        if((offsets&(1<<i)) && n.get(offset).is_number()) item[key]=n.get(offset);
        if((mixes&(1<<i)) && n.get(mix).is_number()) item[mixKey]=n.get(mix);
    };
    axis(0,14,"rotation",8,"mixRotate");
    axis(1,6,"x",4,"mixX");
    axis(2,7,"y",23,"mixY");
    axis(3,16,"scaleX",10,"mixScaleX");
    axis(4,17,"scaleY",25,"mixScaleY");
    axis(5,18,"shearY",12,"mixShearY");
}

void slider(Reader& r,Node& n,Json& item) {
    auto* animation=n.ref(2);
    if(!animation || !(r.fps>0)) r.fail();
    item["animation"]=animation->name();
    item["mix"]=n.get(6);
    if(n.get(8)==true) item["additive"]=true;
    if(n.get(9)==true) item["loop"]=true;
    if(auto* bone=n.ref(10)) {
        auto* source=n.ref(11);
        if(!source || source->type<134 || source->type>139) r.fail();
        float from=source->get(0).get<float>();
        float units=r.sliderUnits();
        float to=n.get(15).get<float>()/units;
        float scale=n.get(12).get<float>()/units;
        item["bone"]=bone->name();
        item["property"]=properties[source->type-134];
        item["from"]=from;
        item["to"]=to;
        item["scale"]=scale;
        item["max"]=to+(n.get(14).get<float>()-from)*scale;
        if(n.get(13)==true) item["local"]=true;
    } else item["time"]=n.get(4).get<float>()/r.sliderUnits();
}
}

void constraints(Reader& r,Node& skeleton,Json& out) {
    int order=0;
    auto emit=[&](Node* n) {
        if(!n) r.fail();
        Json item={{"name",n->name()}};
        if(!n->list(22).empty()) item["skin"]=true;
        if(n->type!=Slider) {
            if(!n->ref(3)) r.fail();
            const char* target=n->type==Physics?"bone":"target";
            if(r.line>=43 && n->type==Transform) target="source";
            if(r.line>=43 && n->type==Path) target="slot";
            item[target]=n->ref(3)->name();
        }
        if(n->type!=Physics && n->type!=Slider) {
            const auto& bones=n->list(n->type==Transform?19:2);
            if(bones.empty() || (n->type==Ik && bones.size()>2)) r.fail();
            for(auto* b:bones) {
                if(!b || b->type!=12) r.fail();
                item["bones"].push_back(b->name());
            }
        }
        const char* key;
        switch(n->type) {
        case Ik:
            key="ik";
            item["mix"]=n->get(5);
            if(n->list(2).size()==2)
                item["bendPositive"]=n->get(16).is_boolean()?n->get(16)==true:n->get(4)!=-1;
            if(n->get(14).is_number()) item["softness"]=n->get(14);
            if(n->get(9)==true) item["stretch"]=true;
            if(n->get(11)==true) item["compress"]=true;
            scaleY(r,*n,item);
            break;
        case Transform: key="transform"; transform(r,*n,item); break;
        case Path: key="path"; path(r,*n,item); break;
        case Physics: key="physics"; physics(r,*n,item); break;
        case Slider: key="slider"; slider(r,*n,item); break;
        default: r.fail();
        }
        if(r.line>=43) {
            item["type"]=key;
            out["constraints"].push_back(std::move(item));
        } else {
            item["order"]=order++;
            out[key].push_back(std::move(item));
        }
    };
    // 4.2 stores evaluation order bottom-to-top in nested constraint folders.
    if(auto* root=skeleton.ref(44)) {
        std::unordered_set<Node*> seen;
        std::vector<Node*> stack{root};
        while(!stack.empty()) {
            auto* n=stack.back();
            stack.pop_back();
            if(!seen.insert(n).second) r.fail();
            if(n->type==108) {
                auto& children=n->list(5);
                stack.insert(stack.end(),children.begin(),children.end());
            } else emit(n);
        }
    } else if(skeleton.ref(25)) {
        for(auto* n:skeleton.list(25)) emit(n);
    } else {
        for(int tag:{16,22,23}) for(auto* n:skeleton.list(tag)) emit(n);
    }
}
}
