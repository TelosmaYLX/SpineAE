#include "model/binding.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <set>

namespace sae::ae {
using Json=nlohmann::json;
namespace {
constexpr int bindingSchema=6;
constexpr int secondsSchema=5;

// AEGP and effect checkouts can round the same layer time to different ticks.
template<class Map> auto findTransition(Map& values,double at) {
    auto it=values.lower_bound(at-1e-5);
    return it!=values.end() && it->first<=at+1e-5?it:values.end();
}
}
double Binding::transition(size_t track,double at) const {
    auto& values=transitions.at(track);
    auto it=findTransition(values,at);
    return it==values.end()?-1:it->second;
}
void Binding::transition(size_t track,double at,double duration) {
    auto& values=transitions.at(track);
    auto it=findTransition(values,at);
    if (it!=values.end()) values.erase(it);
    if (duration>=0) values[at]=duration;
}
ActionSpan Binding::range(size_t track,double at) const {
    auto& values=ranges.at(track);
    auto it=findTransition(values,at);
    return it==values.end()?ActionSpan{}:it->second;
}
void Binding::range(size_t track,double at,ActionSpan value) {
    auto& values=ranges.at(track);
    auto it=findTransition(values,at);
    if (it!=values.end()) values.erase(it);
    if (!(value==ActionSpan{})) values[at]=value;
}
int Binding::id(std::string_view name) const {
    auto it=std::find(actions.begin(),actions.end(),name);
    if (it==actions.end()) throw std::runtime_error(tr("找不到动画 ","Animation not found  ")+std::string(name));
    return int(it-actions.begin())+1;
}
const std::string& Binding::action(int index) const {
    if (index<1 || index>int(actions.size())) throw std::runtime_error(tr("动画编号无效","Invalid animation ID"));
    return actions[index-1];
}
int Binding::skinId(const std::vector<std::string>& names) {
    if (names.empty()) return 0;
    auto it=std::find(skinSets.begin(),skinSets.end(),names);
    if (it!=skinSets.end()) return int(it-skinSets.begin())+1;
    skinSets.push_back(names);
    return int(skinSets.size());
}
const std::vector<std::string>& Binding::skinSet(int id) const {
    static const std::vector<std::string> empty;
    return id>0 && id<=int(skinSets.size())?skinSets[size_t(id-1)]:empty;
}
int Binding::hiddenId(std::vector<std::string> names) {
    std::sort(names.begin(),names.end());
    names.erase(std::unique(names.begin(),names.end()),names.end());
    if (names.empty()) return 0;
    auto it=std::find(hiddenSets.begin(),hiddenSets.end(),names);
    if (it!=hiddenSets.end()) return int(it-hiddenSets.begin())+1;
    hiddenSets.push_back(std::move(names));
    return int(hiddenSets.size());
}
const std::vector<std::string>& Binding::hiddenSet(int id) const {
    static const std::vector<std::string> empty;
    return id>0 && id<=int(hiddenSets.size())?hiddenSets[size_t(id-1)]:empty;
}
void Binding::locate(const fs::path& path) {
    media.clear();
    file=path;
    ++generation;
}
void Binding::attach(Source& source,bool replace) {
    auto& rig=source.rig();
    auto initial=initialPlayback(source);
    if (replace || file.empty()) {
        if (file.empty()) {
            skins=initial.skins;
            hiddenSlots=initial.hiddenSlots;
            if (!initial.tracks[0].actions.empty()) actions.push_back(initial.tracks[0].actions[0].name);
        }
        auto p=source.checkout();
        reference=measure(p.sample(Timeline(rig,initial),0));
        if (!reference.valid()) reference={rig.x,rig.y,rig.x+rig.width,rig.y+rig.height};
        if (!reference.valid()) reference={-1,-1,1,1};
    }
    locate(source.asset().path);
    skeleton=source.asset().skeleton;
    // Never compact the table on reload. A removed name must not resolve to a different action.
    for (auto& a:rig.actions)
        if (std::find(actions.begin(),actions.end(),a.name)==actions.end()) actions.push_back(a.name);
    durations.clear();
    for (auto& a:rig.actions) durations[a.name]=a.duration;
}

void validateParts(const Parts& parts) {
    std::set<std::string> used;
    std::set<int> ids;
    bool fixed=false;
    for (auto& part:parts) {
        if (part.slots.empty() || (!part.fixed && (fixed || part.slots.size()!=1)))
            throw std::runtime_error(tr("分层范围无效","Invalid split range"));
        if (part.layer && !ids.insert(part.layer).second) throw std::runtime_error(tr("分层图层重复","Duplicate split layer"));
        fixed=part.fixed;
        for (auto& slot:part.slots)
            if (slot.empty() || !used.insert(slot).second) throw std::runtime_error(tr("分层插槽重复：","Duplicate slot  ")+slot);
    }
}
int partIndex(const Parts& parts,const std::string& slot) {
    for (size_t i=0;i<parts.size();++i) {
        const auto& names=parts[i].slots;
        if (std::find(names.begin(),names.end(),slot)!=names.end()) return int(i);
    }
    return -1;
}

int Binding::warmupCount(double streamValue) const {
    if (legacyWarmupCycles) return *legacyWarmupCycles ? *legacyWarmupCycles : (streamValue!=0?2:0);
    return int(std::round(std::clamp(streamValue,0.,double(maxWarmupCycles))));
}

std::string Binding::encode() const {
    if (file.empty()) return "{}";
    Bounds ref=reference.valid()?reference:Bounds{0,0,0,0};
    Json data={{"schema",legacyWarmupCycles?secondsSchema:bindingSchema},{"file",file.u8string()},{"media",media},
        {"actions",actions},{"durations",durations},{"skins",skins},{"revision",generation},
        {"bounds",{ref.left,ref.top,ref.right,ref.bottom}},
        {"parts",Json::array()},{"owner",owner},{"output",output},{"links",Json::array()}};
    for (auto& p:parts) data["parts"].push_back({p.slots,p.fixed,p.layer,p.name});
    if (!skeleton.empty()) data["skeleton"]=skeleton;
    if (!owner && !parts.empty() && splitMaster) data["splitMaster"]=splitMaster;
    if (markerRevision) data["markers"]=markerRevision;
    if (!continuousPhysics) data["continuousPhysics"]=false;
    if (legacyWarmupCycles && *legacyWarmupCycles) data["warmupCycles"]=*legacyWarmupCycles;
    if (!skinSets.empty()) data["skinSets"]=skinSets;
    if (!soloSlots.empty()) data["soloSlots"]=soloSlots;
    if (!hiddenSlots.empty()) data["hiddenSlots"]=hiddenSlots;
    if (!hiddenSets.empty()) data["hiddenSets"]=hiddenSets;
    if (!ikDrivers.empty()) {
        data["ikDrivers"]=Json::array();
        for (auto& d:ikDrivers) data["ikDrivers"].push_back({d.constraint,d.layer,d.slot,d.refX,d.refY});
    }
    auto slots=[&](const char* key,const auto& drivers) {
        for (auto& d:drivers) {
            if (d.maskRanges.empty()) data[key].push_back({d.constraint,d.slot});
            else data[key].push_back({d.constraint,d.slot,d.bakedMask,d.maskRanges});
        }
    };
    slots("sliderDrivers",sliderDrivers);
    slots("pathDrivers",pathDrivers);
    slots("transformDrivers",transformDrivers);
    if (!boneDrivers.empty()) {
        data["boneDrivers"]=Json::array();
        for (auto& d:boneDrivers)
            data["boneDrivers"].push_back({d.bone,d.layer,d.slot,d.refX,d.refY,d.refA,d.refB,d.refC,d.refD});
    }
    if (!textureReplaces.empty()) {
        data["textureReplaces"]=Json::array();
        for (auto& d:textureReplaces)
            data["textureReplaces"].push_back({d.slotName,d.layer,d.slot});
    }
    if (!refRegion.empty()) data["refRegion"]=refRegion;
    for (auto& s:shapes)
        data["shapes"].push_back({s.target.name,s.target.slot,s.layer,s.master});
    for (auto& l:links)
        data["links"].push_back({l.target.name,l.target.slot,l.layer,l.rotate,l.scale,l.threeD,l.baked,l.master});
    for (size_t i=0;i<transitions.size();++i) {
        if (keyedStart[i]) data["keyedStart"].push_back(i);
        for (auto [at,r]:ranges[i])
            data["ranges"].push_back({i,at,r.length,r.loop,r.flip,r.in,r.rate,r.fadeOut});
        for (auto [at,mix]:transitions[i]) data["transitions"].push_back({i,at,mix});
    }
    return data.dump();
}

Binding Binding::decode(std::string_view data) {
    Binding b;
    if (data.empty() || data=="{}") return b;
    auto j=Json::parse(data.begin(),data.end());
    auto schema=j.value("schema",0);
    if (schema==secondsSchema) b.legacyWarmupCycles=std::clamp(j.value("warmupCycles",0),0,maxWarmupCycles);
    else if (schema!=bindingSchema) throw std::runtime_error(tr("工程数据版本不兼容","Incompatible project data"));
    b.media=j.value("media",std::string{});
    b.skeleton=j.value("skeleton",std::string{});
    auto path=j.at("file").get<std::string>();
    // A backslash is legal in a native POSIX filename.
    b.file=path.rfind('/',0)==0?fs::u8path(path):spinePath(std::move(path));
    j.at("durations").get_to(b.durations);
    j.at("actions").get_to(b.actions); j.at("skins").get_to(b.skins);
    auto bounds=j.at("bounds").get<std::array<float,4>>();
    b.reference={bounds[0],bounds[1],bounds[2],bounds[3]};
    j.at("revision").get_to(b.generation);
    b.markerRevision=j.value("markers",uint64_t{});
    for (auto& entry:j.at("parts")) {
        auto& p=b.parts.emplace_back();
        entry.at(0).get_to(p.slots);entry.at(1).get_to(p.fixed);
        entry.at(2).get_to(p.layer);entry.at(3).get_to(p.name);
    }
    j.at("owner").get_to(b.owner);j.at("output").get_to(b.output);
    b.splitMaster=j.value("splitMaster",0);
    if (b.output>b.parts.size()) throw std::runtime_error(tr("分层索引无效","Invalid split index"));
    validateParts(b.parts);
    b.continuousPhysics=j.value("continuousPhysics",true);
    if (j.contains("skinSets")) j.at("skinSets").get_to(b.skinSets);
    if (j.contains("soloSlots")) j.at("soloSlots").get_to(b.soloSlots);
    if (j.contains("hiddenSlots")) j.at("hiddenSlots").get_to(b.hiddenSlots);
    if (j.contains("hiddenSets")) j.at("hiddenSets").get_to(b.hiddenSets);
    if (j.contains("ikDrivers")) for (auto& d:j.at("ikDrivers"))
        b.ikDrivers.push_back({d.at(0).get<std::string>(),d.at(1).get<int>(),d.at(2).get<int>(),
            d.at(3).get<float>(),d.at(4).get<float>()});
    auto slots=[&](const char* key,auto& drivers) {
        if (j.contains(key)) for (auto& d:j.at(key)) {
            drivers.push_back({d.at(0).get<std::string>(),d.at(1).get<int>()});
            if (d.size()>2) {
                d.at(2).get_to(drivers.back().bakedMask);
                d.at(3).get_to(drivers.back().maskRanges);
            }
        }
    };
    slots("sliderDrivers",b.sliderDrivers);
    slots("pathDrivers",b.pathDrivers);
    slots("transformDrivers",b.transformDrivers);
    if (j.contains("boneDrivers")) for (auto& d:j.at("boneDrivers"))
        b.boneDrivers.push_back({d.at(0).get<std::string>(),d.at(1).get<int>(),d.at(2).get<int>(),
            d.at(3).get<float>(),d.at(4).get<float>(),d.at(5).get<float>(),
            d.at(6).get<float>(),d.at(7).get<float>(),d.at(8).get<float>()});
    if (j.contains("textureReplaces")) for (auto& d:j.at("textureReplaces"))
        b.textureReplaces.push_back({d.at(0).get<std::string>(),d.at(1).get<int>(),d.at(2).get<int>()});
    if (j.contains("refRegion")) j.at("refRegion").get_to(b.refRegion);
    if (j.contains("keyedStart")) for (auto& n:j.at("keyedStart")) b.keyedStart.at(n.get<size_t>())=true;
    if (j.contains("ranges")) for (auto& e:j.at("ranges")) {
        ActionSpan span{e.at(2).get<double>(),e.at(3).get<int>(),e.at(4).get<int>(),
                        e.at(5).get<double>(),e.at(6).get<double>(),e.at(7).get<double>()};
        b.range(e.at(0).get<size_t>(),e.at(1).get<double>(),span);
    }
    if (j.contains("transitions")) for (auto& entry:j.at("transitions"))
        b.transition(entry.at(0).get<size_t>(),entry.at(1).get<double>(),entry.at(2).get<double>());
    if (j.contains("shapes")) for (auto& s:j.at("shapes"))
        b.shapes.push_back({{s.at(0).get<std::string>(),s.at(1).get<std::string>()},s.at(2).get<int>(),s.at(3).get<int>()});
    for (auto& l:j.at("links")) {
        Link link;
        l.at(0).get_to(link.target.name); l.at(1).get_to(link.target.slot);
        l.at(2).get_to(link.layer); l.at(3).get_to(link.rotate);
        l.at(4).get_to(link.scale); l.at(5).get_to(link.threeD);
        l.at(6).get_to(link.baked); l.at(7).get_to(link.master);
        b.links.push_back(std::move(link));
    }
    return b;
}

int slotIndex(const Rig& rig,const std::string& name) {
    for (size_t i=0;i<rig.slots.size();++i) if (rig.slots[i].name==name) return int(i);
    throw std::runtime_error(tr("找不到插槽 ","Slot not found  ")+name);
}
int findTarget(const Rig& rig,const Target& target) {
    if (target.slot.empty()) {
        for (size_t i=0;i<rig.bones.size();++i) if (rig.bones[i].name==target.name) return int(i);
    } else {
        for (size_t i=0;i<rig.points.size();++i) {
            auto& p=rig.points[i];
            if (p.name==target.name && rig.slots.at(p.slot).name==target.slot) return int(i);
        }
    }
    return -1;
}
int targetIndex(const Rig& rig,const Target& target) {
    int index=findTarget(rig,target);
    if (index>=0) return index;
    throw std::runtime_error(tr("找不到烘焙目标 ","Bake target not found  ")+target.name);
}
std::string encodeBakeTag(const Link& l) {
    Json j={{"m",l.master},{"l",l.layer},{"n",l.target.name},{"s",l.target.slot},
            {"r",l.rotate?1:0},{"sc",l.scale?1:0},{"d",l.threeD?1:0},{"b",l.baked}};
    return std::string(bakeTagPrefix)+j.dump(-1,' ',true);
}
std::optional<Link> decodeBakeTag(std::string_view text) {
    constexpr std::string_view prefix(bakeTagPrefix);
    if (text.size()<=prefix.size() || text.substr(0,prefix.size())!=prefix) return {};
    try {
        auto body=text.substr(prefix.size());
        auto j=Json::parse(body.begin(),body.end());
        if (!j.is_object()) return {};
        Link l;
        l.master=j.at("m").get<int>();
        l.layer=j.at("l").get<int>();
        l.target.name=j.at("n").get<std::string>();
        l.target.slot=j.value("s",std::string{});
        l.rotate=j.value("r",1)!=0;
        l.scale=j.value("sc",0)!=0;
        l.threeD=j.value("d",0)!=0;
        l.baked=j.value("b",uint64_t{0});
        if (!l.master || !l.layer || l.target.name.empty()) return {};
        return l;
    } catch (...) { return {}; }
}
std::string encodeShapeTag(const ShapeLink& s) {
    Json j={{"m",s.master},{"l",s.layer},{"n",s.target.name},{"s",s.target.slot}};
    return std::string(shapeTagPrefix)+j.dump(-1,' ',true);
}
std::optional<ShapeLink> decodeShapeTag(std::string_view text) {
    constexpr std::string_view prefix(shapeTagPrefix);
    if (text.size()<=prefix.size() || text.substr(0,prefix.size())!=prefix) return {};
    try {
        auto body=text.substr(prefix.size());
        auto j=Json::parse(body.begin(),body.end());
        if (!j.is_object()) return {};
        ShapeLink s;
        s.master=j.at("m").get<int>();
        s.layer=j.at("l").get<int>();
        s.target.name=j.at("n").get<std::string>();
        s.target.slot=j.value("s",std::string{});
        if (!s.master || !s.layer || s.target.name.empty()) return {};
        return s;
    } catch (...) { return {}; }
}
}
