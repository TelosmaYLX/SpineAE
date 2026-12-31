#include "project/actions.h"
#include <algorithm>
#include <cmath>
#include <sstream>

namespace sae::ae::project {
namespace {
fs::path soundFile(const fs::path& root,const std::string& directory,const std::string& name) {
    const auto file=spinePath(name);
    for (auto& folder:{root/spinePath(directory),root}) {
        auto path=(folder/file).lexically_normal();
        if (!path.is_absolute()) continue;
#ifdef _WIN32
        if (path.root_name().native().size()!=2) continue; // Exclude UNC sources.
#endif
        auto ext=extension(path);
        for (auto format:{".wav",".mp3",".aif",".aiff",".m4a"}) {
            if (!ext.empty() && ext!=format) continue;
            auto candidate=ext.empty()?fs::path(path).replace_extension(format):path;
            std::error_code ec;
            if (fs::is_regular_file(candidate,ec)) return candidate;
        }
        if (directory.empty() || file.is_absolute()) break;
    }
    throw std::runtime_error(tr("找不到可用的本地音效 ","Local audio not found  ")+name);
}

double level(double gain) {
    return gain>0?std::clamp(20*std::log10(gain),-192.,12.):-192.;
}

// Keep arbitrary UTF-8 event names lossless and safe in both script and layer comments.
std::string eventKey(const std::string& name) {
    constexpr char digits[]="0123456789abcdef";
    std::string key;
    key.reserve(name.size()*2);
    for (unsigned char c:name) {
        key+=digits[c>>4];
        key+=digits[c&15];
    }
    return key;
}

// A duplicate of either layer must never become a replacement target.
constexpr char script[]=R"JS((function(compID,ownerID,all,events){
    var c=app.project.itemByID(compID),owner,old=[],made=[],wanted={},i,l;
    function tag(layer){return "SpineAE audio/"+ownerID+"/"+layer.id+"/"+layer.source.id;}
    function target(layer){
        var base=tag(layer),s=layer.comment;
        if(s===base) return all;
        return s.indexOf(base+"/")===0 && (all || wanted[s.slice(base.length+1)]===true);
    }
    if(!all) for(i=0;i<events.length;i++) wanted[events[i][4]]=true;
    for(i=1;i<=c.numLayers;i++){
        l=c.layer(i);
        if(l.id===ownerID) owner=l;
        else if(l.comment && l.source && target(l)){
            if(l.locked) return "locked";
            old.push(l);
        }
    }
    if(!owner) return "owner";
    try {
        for(i=0;i<events.length;i++){
            var e=events[i];
            l=c.layers.add(app.project.itemByID(e[0]));
            made.push(l);
            l.startTime=e[1];
            l.audioEnabled=true;
            l.property("ADBE Audio Group").property("ADBE Audio Levels").setValue([e[2],e[3]]);
            l.comment=tag(l)+"/"+e[4];
            l.moveToEnd();
        }
    } catch(err) {
        for(i=made.length-1;i>=0;i--) made[i].remove();
        return err.toString();
    }
    for(i=old.length-1;i>=0;i--) old[i].remove();
    return "ok";
})()JS";
}

int arrangeAudio(Instance& fx,const std::vector<std::string>& names) {
    auto& h=fx.host;
    Comp comp(h,fx.layer);
    auto b=fx.read();
    auto source=sourceFor(h,b);
    const auto& skeleton=source->asset().path;
    Timeline timeline(source->rig(),fx.playback(b));
    auto [from,to]=eventRange(fx);
    std::set<std::string> selected(names.begin(),names.end());
    struct Cue { const fs::path& file; double time,left,right; std::string key; };
    std::vector<Cue> cues;
    std::map<std::string,fs::path> resolved;
    std::set<fs::path> files;
    for (auto& e:timeline.markers(from,to)) {
        const auto& v=e.values;
        if (e.time>=to || v.audio.empty() || (!selected.empty() && !selected.count(e.name))) continue;
        auto local=ticks(e.time);
        A_Time at{};
        SAE_CHECK(h.layers->AEGP_ConvertLayerToCompTime(fx.layer,&local,&at));
        double time=seconds(at);
        if (time<0 || time>=seconds(comp.duration)) continue;
        auto& path=resolved[v.audio];
        if (path.empty()) {
            path=soundFile(skeleton.parent_path(),source->rig().audioDirectory,v.audio);
            files.insert(path);
        }
        double pan=std::clamp(v.balance,-1.f,1.f);
        cues.push_back({path,time,level(v.volume*(1-std::max(0.,pan))),level(v.volume*(1+std::min(0.,pan))),eventKey(e.name)});
    }
    if (cues.empty()) return 0;

    AEGP_ItemH item=nullptr;
    A_long id=0;
    SAE_CHECK(h.comps->AEGP_GetItemFromComp(comp.comp,&item));
    SAE_CHECK(h.items->AEGP_GetItemID(item,&id));
    Undo undo(h,tr("排布 Spine 音效","Arrange Spine Audio"));
    auto ids=importSounds(h,skeleton,files);
    std::ostringstream code;
    code.imbue(std::locale::classic());
    code.precision(15);
    code<<script<<id<<','<<h.layerId(fx.layer)<<','<<selected.empty()<<",[";
    for (size_t i=0;i<cues.size();++i) {
        const auto& cue=cues[i];
        if (i) code<<',';
        code<<'['<<ids.at(cue.file)<<','<<cue.time<<','<<cue.left<<','<<cue.right<<",'"<<cue.key<<"']";
    }
    code<<"])";
    auto result=runScript(h.basic,h.id,code.str().c_str());
    if (result.value=="locked") throw std::runtime_error(tr("请先解锁已有的 Spine 音效层","Unlock existing Spine audio layers"));
    if (!result || result.value!="ok")
        throw std::runtime_error(tr("排布音效失败 ","Cannot arrange audio  ")+(result.error.empty()?result.value:result.error));
    comp.select(fx.layer);
    return int(cues.size());
}
}
