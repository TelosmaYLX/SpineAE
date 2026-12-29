#include "sae/engine.h"
#include "sae/render.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <map>

using namespace sae;
using Json=nlohmann::json;
namespace {
constexpr int side=256;
std::vector<uint8_t> pixels(const Source& source,const SaFrame& frame,Transform transform) {
    Plan plan(side,side);
    plan.add(frame,transform);
    plan.bin();
    std::vector<SaColor> result(side*side);
    renderCpu(plan,source.asset().textures,{result.data(),side,side,side*16,Format::rgba32f},false);
    return straightRgba(result);
}

template<class T> std::map<std::string,int> names(const std::vector<T>& items) {
    std::map<std::string,int> out;
    for (size_t i=0;i<items.size();++i) out.emplace(items[i].name,int(i));
    return out;
}
}

// Compare each saved skeleton with its own editor export. Share only image
// files, keeping the two skeletons, timelines and runtime versions independent.
Json compareProject(const fs::path& file,const fs::path& reference,const std::string& name) {
    AssetLinks links;
    links.skeleton=name;
    auto project=openSource(file,0,links);
    if (project->asset().projectVersion.empty()) throw std::runtime_error("Expected a project");
    AssetLinks images;
    for (auto& tex:project->asset().textures)
        if (tex.available()) images.images[tex.key]=tex.path;
    auto exported=openSource(reference,0,images);
    const auto& a=project->rig();
    const auto& b=exported->rig();
    Json report={{"projectVersion",project->asset().projectVersion},{"exportVersion",exported->asset().header.tag},
                 {"missing",a.missing},{"missingExport",b.missing},{"issues",Json::array()},{"samples",Json::array()}};
    auto issue=[&](std::string s){report["issues"].push_back(s);};
    auto bones=names(a.bones),actions=names(a.actions);
    if (bones.size()!=b.bones.size()) issue("bone count");
    if (actions.size()!=b.actions.size()) issue("action count");
    if (names(a.slots)!=names(b.slots)) issue("slots");
    // The editor can sort the export by name and store evaluation order separately.
    auto constraints=[](const std::vector<Constraint>& items) {
        std::vector<std::string> result;
        for (auto& c:items) result.push_back(c.name);
        std::sort(result.begin(),result.end());
        return result;
    };
    if (constraints(a.ik)!=constraints(b.ik) || constraints(a.transform)!=constraints(b.transform) ||
        constraints(a.path)!=constraints(b.path) || constraints(a.physics)!=constraints(b.physics) ||
        constraints(a.slider)!=constraints(b.slider)) issue("constraints");
    auto skins=a.skins,other=b.skins;
    std::sort(skins.begin(),skins.end());
    std::sort(other.begin(),other.end());
    if (skins!=other) issue("skins");
    for (auto& bone:b.bones) {
        auto it=bones.find(bone.name);
        if (it==bones.end()) {issue("bone "+bone.name);continue;}
        int p=a.bones[it->second].parent,q=bone.parent;
        if ((p<0)!=(q<0) || (p>=0 && a.bones[p].name!=b.bones[q].name)) issue("parent "+bone.name);
    }
    auto settings=initialPlayback(*exported);
    auto hidden=initialPlayback(*project).hiddenSlots;
    if (hidden!=settings.hiddenSlots) issue("slot visibility");
    settings.tracks[0].loop=Curve(0);
    auto left=project->checkout(),right=exported->checkout();
    auto sample=[&](const std::string& action,double time) {
        // An enabled, empty main track would implicitly play the first action.
        settings.tracks[0].enabled=Curve(action.empty()?0:1);
        settings.tracks[0].actions.clear();
        if (!action.empty()) settings.tracks[0].actions={{0,action}};
        auto native=settings;
        native.hiddenSlots=hidden;
        auto x=left.sample(Timeline(a,native),time);
        auto y=right.sample(Timeline(b,settings),time);
        Json row={{"action",action},{"time",time},{"skin",settings.skins},{"draws",{x.draw_count,y.draw_count}}};
        double worst=0;
        for (uint32_t i=0;i<y.bone_count;++i) {
            auto it=bones.find(b.bones[i].name);
            if (it==bones.end()) continue;
            auto& p=x.bones[it->second];
            auto& q=y.bones[i];
            if (!p.active && !q.active) continue;
            double delta=std::max({std::abs(p.x-q.x),std::abs(p.y-q.y),std::abs(p.a-q.a),std::abs(p.b-q.b),
                                   std::abs(p.c-q.c),std::abs(p.d-q.d),float(p.active!=q.active)});
            if (!std::isfinite(delta)) throw std::runtime_error("Nonfinite pose");
            if (delta>worst) {worst=delta;row["bone"]=b.bones[i].name;}
        }
        row["pose"]=worst;
        auto bounds=measure(y);
        if (!bounds.valid()) bounds=measure(x);
        if (bounds.valid()) {
            auto transform=fit(bounds,side,side);
            auto u=pixels(*project,x,transform),v=pixels(*exported,y,transform);
            uint64_t diff=0;
            bool visible=false;
            for (size_t i=0;i<u.size();++i) {
                diff+=std::abs(int(u[i])-int(v[i]));
                if ((i&3)==3 && v[i]) visible=true;
            }
            row["mae"]=double(diff)/u.size();
            row["visible"]=visible;
        }
        report["samples"].push_back(std::move(row));
    };
    sample("",0);
    for (auto& action:b.actions) {
        auto it=actions.find(action.name);
        if (it==actions.end()) {issue("action "+action.name);continue;}
        auto& local=a.actions[it->second];
        if (std::abs(local.duration-action.duration)>.001) issue("duration "+action.name);
        if (local.events.size()!=action.events.size()) issue("event count "+action.name);
        for (size_t i=0;i<std::min(local.events.size(),action.events.size());++i) {
            auto& e=local.events[i];auto& f=action.events[i];
            if (e.name!=f.name || std::abs(e.time-f.time)>.001 || e.values.integer!=f.values.integer ||
                e.values.text!=f.values.text || std::abs(e.values.number-f.values.number)>.001)
                issue("event "+action.name+" "+f.name);
        }
        sample(action.name,0);
        if (action.duration>0) for (double t:{.17,.43,.71,.97}) sample(action.name,t*action.duration);
    }
    for (auto& skin:other) if (skin!="default" && std::binary_search(skins.begin(),skins.end(),skin)) {
        settings.skins={skin};
        sample("",0);
    }
    return report;
}
