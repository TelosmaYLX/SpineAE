#include "internal.h"
#include "project.h"
#include "sae/language.h"
#include <cmath>
#include <zlib.h>

namespace sae::assets {
std::string projectVersion(const fs::path& path,const std::vector<uint8_t>& bytes) {
    if (_wcsicmp(path.extension().c_str(),L".spine")) return {};
    // Project files are raw DEFLATE. Only inflate the header during AEIO
    // verification and directory scans. Kryo marks the last ASCII byte.
    uint8_t head[64]{};
    z_stream z{};
    z.next_in=const_cast<Bytef*>(bytes.data());
    z.avail_in=static_cast<uInt>(bytes.size());
    z.next_out=head;
    z.avail_out=sizeof(head);
    if (inflateInit2(&z,-MAX_WBITS)!=Z_OK) return {};
    int result=inflate(&z,Z_NO_FLUSH);
    inflateEnd(&z);
    if (result<0 || z.total_out<10) return {};
    // Before editor tags, the first project field was the list of skeletons.
    if (head[0]==0 && head[1]==1 && head[3]==0 && head[4]==15 && head[5]==1 &&
        head[6]>0 && head[7]==11) return "legacy";
    // 3.4 and 3.5 store the editor tag inside the project, not at the front.
    if (head[0]<=5 && head[1]==1 && (head[2]==8 || head[2]==15 || head[2]==17) &&
        (head[3]==4 || (head[3]==0 && head[4]==15))) return "legacy";
    if (memcmp(head+1,"\xb0\x20\xb0\x20",4)) return {};
    if (head[0]<=12 && head[5]==1 && (head[6]==0x11 || head[6]==0x12)) return "legacy";
    if (head[6]!='.' || head[8]!='.') return {};
    for (int i:{5,7,9}) if ((head[i]&127)<'0' || (head[i]&127)>'9') return {};
    std::string tag;
    for (size_t i=5;i<z.total_out;++i) {
        char c=head[i]&127;
        if (c!='.' && c!='-' && !(c>='0' && c<='9') && !(c>='a' && c<='z')) return {};
        tag+=c;
        if (head[i]&128) return tag.size()>=5?tag:std::string{};
    }
    return {};
}

namespace project {
[[noreturn]] void Reader::fail() const {
    throw std::runtime_error(std::string(tr("无法解析 Spine 工程","Cannot parse Spine project"))+
        " ("+std::to_string(schema)+", "+std::to_string(kind)+"."+std::to_string(field)+
        " @"+std::to_string(pos)+")");
}

int Reader::u8() {
    if(pos>=data.size()) fail();
    return data[pos++];
}

int Reader::var() {
    unsigned value=0;
    for(int shift=0;shift<=28;shift+=7) {
        int byte=u8();
        if(shift==28 && byte>15) fail();
        value|=unsigned(byte&127)<<shift;
        if(!(byte&128)) return int(value);
    }
    fail();
}

int Reader::zig() {
    unsigned v=var();
    return int(v>>1)^-int(v&1);
}

float Reader::f32() {
    uint32_t bits=0;
    for(int i=0;i<4;++i) bits=(bits<<8)|u8();
    float result;
    memcpy(&result,&bits,4);
    if(!std::isfinite(result)) fail();
    return result;
}

std::string Reader::text() {
    int first=u8();
    std::string out;
    if(first<128) {
        for(int c=first;;c=u8()) {
            out+=char(c&127);
            if(c&128) return out;
        }
    }
    // Kryo's non-ASCII length counts UTF-16 code units plus one.
    int count=first&63;
    if(first&64) {
        unsigned extra=var();
        if(extra>0xffffff) fail();
        count+=extra<<6;
    }
    auto continuation=[&] {
        int c=u8();
        if((c&192)!=128) fail();
        return c&63;
    };
    auto unit=[&] {
        int c=u8();
        if(c<128) return c;
        if(c<192 || c>=240) fail();
        int a=continuation();
        return c<224?((c&31)<<6)|a:((c&15)<<12)|(a<<6)|continuation();
    };
    for(int i=1;i<count;++i) {
        int cp=unit();
        if(cp>=0xd800 && cp<=0xdfff) {
            if(++i>=count || cp>=0xdc00) fail();
            int lo=unit();
            if(lo<0xdc00 || lo>0xdfff) fail();
            cp=0x10000+((cp-0xd800)<<10)+lo-0xdc00;
        }
        if(cp>=65536) out+=char(240|(cp>>18));
        if(cp>=2048) out+=char((cp>=65536?128:224)|((cp>>12)&63));
        if(cp>=128) out+=char((cp>=2048?128:192)|((cp>>6)&63));
        out+=char(cp<128?cp:128|(cp&63));
    }
    return out;
}

std::string Reader::str() {
    auto* s=read(3);
    return s?s->value.get<std::string>():std::string{};
}

Node* Reader::obj(Node& n,int tag,int type) {
    auto* next=read(type);
    n.links[tag]=next;
    return next;
}

std::string Node::name() const {
    auto& key=get(type==35?2:1);
    std::string result=key.is_string()?key.get<std::string>():std::string{};
    int tag;
    switch(type) {
    case 13: tag=16;break;
    case 18: tag=7;break;
    case 34: tag=5;break;
    case 35: tag=10;break;
    case 56: case 65: case 72: case 121: case 147: tag=32;break;
    default: return result;
    }
    int depth=0;
    for(auto* f=ref(tag);f && f->type==108;f=f->ref(3)) {
        if(++depth>128) throw std::runtime_error("Invalid Spine folder");
        if(auto prefix=f->name();!prefix.empty()) result=prefix+"/"+result;
    }
    return result;
}

static bool isValue(int type) {
    switch(type) {
    case 3: case 15: case 16: case 17: case 30: case 38: case 41: case 47:
    case 134: case 135: case 136: case 137: case 138: case 139: case Ranges: case Empty:
    case 116: case EnumArray: case StringArray: case Enum: case FloatArray: case Bounds: case Property: return true;
    default: return false;
    }
}

Node* Reader::read(int type) {
    if(!type) {
        type=var();
        if(!type) return nullptr;
        if(type<0 || type>=Enum) fail();
    }
    if(schema==0 && type==14) type=43; // Original region attachment class.
    int index=var();
    if(!index) return nullptr;
    // 0 is null, 1 starts a new record and larger indices refer back.
    // Later 4.2 saves split value objects from the scene object table.
    auto& table=schema>=48 && isValue(type)?values:refs;
    if(index!=1) {
        if(size_t(index)>=table.size() || table[index]->type!=type) fail();
        return table[index];
    }
    if(++depth>384 || nodes.size()>2000000) fail();
    Node& n=nodes.emplace_back();
    n.type=type;
    table.push_back(&n);
    int parent=kind,tag=field;
    kind=type;
    field=-1;
    switch(type) {
    case 3: n.value=text(); break;
    case 15: case 38: {
        int count=var();
        if(count<0 || size_t(count)>data.size()-pos) fail();
        for(int i=0;i<count;++i) {
            auto* child=read();
            if(!child) fail();
            n.items.push_back(child);
            if(type==38) read();
        }
        break;
    }
    case 16: case 17: case 47: case FloatArray: case Bounds: {
        int count=var();
        if(count<0) fail();
        if(type==FloatArray || type==Bounds) --count;
        if(size_t(count)>data.size()-pos) fail();
        n.value=Json::array();
        for(int i=0;i<count;++i) {
            if(type==16) n.value.push_back(var());
            else if(type==47) { int hi=u8(); n.value.push_back(hi*256+u8()); }
            else n.value.push_back(f32());
        }
        break;
    }
    case 30: {
        std::string color;
        for(int i=0;i<4;++i) {
            int b=u8();
            color+="0123456789abcdef"[b>>4];
            color+="0123456789abcdef"[b&15];
        }
        n.value=color;
        break;
    }
    case 48: {
        int size=var();
        if(size<1 || size>256) fail();
        for(int i=1;i<size;++i) read();
        break;
    }
    case 41: f32();f32();f32();break;
    case 120: case Enum: n.value=var();break;
    case Empty: break;
    case StringArray: case EnumArray: {
        int count=var();
        if(count<1 || size_t(count-1)>data.size()-pos) fail();
        for(int i=1;i<count;i++) {
            if(type==StringArray) text();
            else read(Enum);
        }
        break;
    }
    default:
        if(animationData(*this,n) || constraintData(*this,n)) break;
        int count=var();
        if(count<0 || count>256) fail();
        for(int i=0;i<count;++i) {
            field=var();
            if(field<0 || field>255) fail();
            parse(n,field);
            // Once the complete skeleton list, FPS and version are known,
            // the remaining editor preferences have no effect on playback.
            if(type==Project && n.ref(0) && n.get(2).is_number() && (schema<5 || schema>12 || n.get(20).is_string())) break;
        }
    }
    kind=parent;
    field=tag;
    --depth;
    return &n;
}

void Reader::parse(Node& n,int tag) {
    auto object=[&](int type=0) { obj(n,tag,type); };
    auto number=[&] { n.fields[tag]=f32(); };
    auto flag=[&] { n.fields[tag]=bool(u8()); };
    auto string=[&] { n.fields[tag]=str(); };
    if(schema==0 && tag==127) {var();return;} // Editor object ID.
    if(tag==126) return flag();
    switch(n.type) {
    case Project:
        switch(tag) {
        case 0: case 6: case 7: case 9: case 14: case 16: case 29: case 30: case 31: case 33: case 36: return object();
        case 2: fps=f32();n.fields[2]=fps;return;
        case 8: case 15: case 17: case 32: case 34: return number();
        case 10: case 11: case 12: case 18: return object();
        case 4: case 39: case 28: case 35: case 37: case 38: case 40:
        case 42: case 43: case 44: case 45: return flag();
        case 1: case 13: case 19: case 20: return string();
        case 41: n.fields[tag]=var();return;
        }
        break;
    case 11: // Skeleton
        if(schema==0 && tag==5) tag=13; // Slots in draw order.
        switch(tag) {
        case 0: return object(Project);
        case 1: case 3: case 34: return string();
        case 33: return object(34);
        case 2: case 11: case 12: case 17: case 35: case 42: case 43: case 47: case 48: case 50: case 52: case 53: return flag();
        case 24: return object(Bounds);
        case 46: return number();
        case 4: case 5: case 6: case 7: case 8: case 10: case 13: case 14: case 16:
        case 22: case 23: case 25: case 26: case 27: case 28: case 29: case 30:
        case 31: case 32: case 36: case 37: case 38: case 40: case 41: case 44:
        case 45: case 49: case 51: return object();
        }
        break;
    case 12: // Bone
        switch(tag) {
        case 0: return object(11);
        case 1: case 28: return string();
        case 2: case 15: case 16: case 19: case 20: case 21: case 22: case 29: case 30: return flag();
        case 3: return object(12);
        case 17: case 31: return object();
        case 27: case 32: return object(Enum);
        }
        if((tag>=4 && tag<=14) || (tag>=23 && tag<=26) || tag==33 || tag==34) return number();
        break;
    // Directory history and saved export settings can precede the skeleton.
    // Consume these records to preserve alignment and reference numbering.
    case 85:
        if(tag==0) {var();return;}
        if(tag==1) return object();
        break;
    case 86:
        if(tag==0) return string();
        if(tag==1) {for(int i=0;i<10;++i) if(u8()<128) return;fail();}
        if(tag==2) return flag();
        break;
    case 90: // Binary export stores the extension and path modes as strings.
        if(tag==0 || tag==4 || tag==5 || tag==127) return string();
        if(tag==3) return object(); // Texture packing settings, as in JSON export.
        var();return;
    case 60: case 61: case 62: case 66: case 91:
        if(n.type==60?(tag==1 || tag==2):n.type==61?tag==0:
            n.type==62?tag<=2:tag<=1) return string();
        if((n.type==62 && tag==5) || (n.type==66 && tag==4)) return object();
        n.fields[tag]=var();return;
    case 95: case 96: // AVI and MOV presets store codec strings and integer quality.
        if(tag==29 || tag==33) return string();
        if(tag==34) return object(Enum);
        if(tag==30 || tag==32) {var();return;}
        [[fallthrough]];
    case 92: case 94:
        // PNG uses a flag and a variable-length integer in place of two floats.
        if(n.type==94 && (tag==28 || tag==30)) {var();return;}
        switch(tag) {
        case 0: case 2: case 4: case 127: return string();
        case 17: case 41: return object();
        case 1: case 3: case 5: case 26: case 38: case 40: case 47: return object(Enum);
        case 13: case 18: case 28: case 30: case 32: case 43: case 44: return number();
        default: var();return;
        }
    case 89:
        if(tag<=1 || tag==6 || tag==7 || tag==9 || tag==127) return string();
        if(tag==5) return object();
        var();return;
    case 100:
        switch(tag) {
        case 14: case 31: return string();
        case 15: return number();
        case 19: return object(FloatArray);
        case 20: return object(StringArray);
        case 21: return object(EnumArray);
        case 26: case 27: case 28: case 29: case 30: case 40: return object(Enum);
        default: var();return;
        }
    case 80:
        if(tag==0) { n.fields[tag]=var(); return; }
        break;
    case 108:
        switch(tag) {
        case 0: return flag();
        case 1: return string();
        case 2: return object(11);
        case 3: case 4: case 5: case 6: return object();
        }
        break;
    default:
        if(skinField(*this,n,tag) || animationField(*this,n,tag) || constraintField(*this,n,tag)) return;
    }
    fail();
}

static std::vector<uint8_t> decompress(const std::vector<uint8_t>& bytes) {
    z_stream z{};
    z.next_in=const_cast<Bytef*>(bytes.data());
    z.avail_in=static_cast<uInt>(bytes.size());
    if(inflateInit2(&z,-MAX_WBITS)!=Z_OK) throw std::runtime_error("inflateInit2");
    struct End { z_stream& z; ~End() { inflateEnd(&z); } } end{z};
    std::vector<uint8_t> data;
    do {
        if(data.size()>=256*1024*1024) break;
        data.resize(data.size()+65536);
        z.next_out=data.data()+z.total_out;
        z.avail_out=65536;
        int status=inflate(&z,Z_NO_FLUSH);
        if(status==Z_STREAM_END) { data.resize(z.total_out); return data; }
        if(status!=Z_OK) break;
    } while(true);
    throw std::runtime_error(tr("Spine 工程损坏或过大","Invalid or oversized Spine project"));
}

// Use the runtime's JSON in memory. This keeps editor-only record types
// out of the engine and allows normal texture discovery and validation.
static Json convert(Reader& r,Node& sk) {
    Json out;
    out["skeleton"]={{"spine",r.line>=43?"4.3.26":"4.2.43"},{"fps",r.fps},{"images",sk.get(3)}};
    if(sk.get(34).is_string()) out["skeleton"]["audio"]=sk.get(34);
    if(sk.get(46).is_number()) out["skeleton"]["referenceScale"]=sk.get(46);
    Json& bones=out["bones"]=Json::array();
    for(auto* b:sk.list(4)) {
        if(b->type!=12) r.fail();
        Json item={{"name",b->name()}};
        if(auto* parent=b->ref(3)) item["parent"]=parent->name();
        for(auto [tag,key]:std::initializer_list<std::pair<int,const char*>>{
            {9,"length"},{10,"x"},{11,"y"},{12,"rotation"},{13,"scaleX"},{14,"scaleY"},{23,"shearX"},{25,"shearY"}})
            if(b->get(tag).is_number()) item[key]=b->get(tag);
        if(!b->list(31).empty()) item["skin"]=true;
        if(auto* mode=b->ref(27)) {
            static constexpr const char* modes[]={"normal","onlyTranslation","noRotationOrReflection",
                                                  "noScale","noScaleOrReflection"};
            int index=mode->value.get<int>();
            if(index<1 || index>5) r.fail();
            if(index!=1) item["inherit"]=modes[index-1];
        } else if(b->get(15)==false || b->get(16)==false) {
            item["inherit"]=b->get(16)==false?
                (b->get(15)==false?"onlyTranslation":"noRotationOrReflection"):"noScale";
        }
        bones.push_back(std::move(item));
    }
    r.kind=56;
    constraints(r,sk,out);
    r.kind=13;
    skins(r,sk,out);
    r.kind=18;
    animations(r,sk,out);
    return out;
}

// A project owns a single reference table shared by all its skeletons.
// Decode that graph before selecting a rig or converting any runtime data.
struct Document {
    std::vector<uint8_t> data;
    Reader reader;
    std::vector<Node*> rigs;
    explicit Document(const std::vector<uint8_t>& bytes,std::string& version)
        :data(decompress(bytes)),reader{data} {
        auto& r=reader;
        r.schema=r.u8();
        r.line=version=="legacy"?35:(version[0]-'0')*10+version[2]-'0';
        if(r.schema>5) r.pos+=4;
        if(r.schema>12) r.text();
        if(r.schema>=17) r.u8();
        if(r.schema>=72) r.pos+=16;
        auto* root=r.read(Project);
        if(!root || !root->ref(0) || root->ref(0)->type!=15) r.fail();
        if(version=="legacy" && root->get(20).is_string()) version=root->get(20).get<std::string>();
        std::set<std::string> names;
        for(auto* rig:root->list(0)) {
            if(rig->type!=11 || rig->ref(0)!=root || rig->name().empty()) r.fail();
            if(!names.insert(rig->name()).second)
                throw std::runtime_error(tr("工程中的骨架重名","Duplicate project skeleton name"));
            rigs.push_back(rig);
        }
        if(rigs.empty()) throw std::runtime_error(tr("工程中没有骨架","No skeletons in project"));
    }
};
}

std::vector<std::string> projectSkeletons(const std::vector<uint8_t>& bytes,std::string& version) {
    project::Document doc(bytes,version);
    std::vector<std::string> names;
    for(auto* rig:doc.rigs) names.push_back(rig->name());
    return names;
}

static project::Json projectData(Asset& asset,const std::string& skeleton) {
    project::Document doc(asset.bytes,asset.projectVersion);
    // Keep the file-stem match for projects saved before named bindings.
    asset.skeleton=skeleton;
    if(skeleton.empty() && doc.rigs.size()>1) asset.skeleton=asset.path.stem().u8string();
    for(auto* rig:doc.rigs) {
        if(!asset.skeleton.empty() && rig->name()!=asset.skeleton) continue;
        if(rig->list(4).empty()) doc.reader.fail();
        return convert(doc.reader,*rig);
    }
    if(skeleton.empty()) throw std::runtime_error(tr("请选择工程中的骨架","Select a skeleton from the project"));
    throw std::runtime_error(tr("工程中找不到骨架 ","Project skeleton not found: ")+skeleton);
}

void readProject(Asset& asset,const AssetLinks& links) {
    auto data=projectData(asset,links.skeleton);
    loadTextures(asset,project::inspectProject(data),links);
    // The editor refreshes region sizes from loose images on export. A project
    // may still hold the previous dimensions after a PNG was replaced.
    if(asset.atlas.empty() && data.contains("skins")) {
        std::map<std::string,const Texture*> images;
        for(auto& texture:asset.textures) images.emplace(texture.key,&texture);
        for(auto& skin:data["skins"]) for(auto& slot:skin["attachments"])
            for(auto& [key,a]:slot.items()) {
                if(a.contains("type") || a.contains("sequence")) continue;
                auto it=images.find(a.value("path",a.value("name",key)));
                if(it==images.end()) continue;
                a["width"]=it->second->width;
                a["height"]=it->second->height;
            }
    }
    auto json=data.dump();
    asset.bytes.assign(json.begin(),json.end());
    asset.header=identify(asset.bytes.data(),asset.bytes.size());
}
}
