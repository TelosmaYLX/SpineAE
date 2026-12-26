#include "project/actions.h"
#include <algorithm>
#include <cmath>
#include <charconv>
#include <cwchar>
#include <map>
#include <set>

namespace sae::ae::project {
namespace {
using MarkerApi=Suite<AEGP_MarkerSuite3>;
constexpr wchar_t tag[]=L"SpineAE events";
constexpr size_t tagLen=std::size(tag)-1;
std::wstring readCueName(const Session& h,const MarkerApi& api,AEGP_MarkerValP marker) {
    AEGP_MemHandle handle=nullptr;
    SAE_CHECK(api->AEGP_GetMarkerString(h.id,marker,AEGP_MarkerString_CUE_POINT_NAME,&handle));
    return takeText(h.basic,handle);
}
bool generated(const std::wstring& name) {
    return name==tag || (name.size()>tagLen && name.compare(0,tagLen,tag)==0 && name[tagLen]==L'/');
}

// AE stores one marker per time. Keep the original parameter strings of
// unselected events, even when their animation has changed since the last write.
struct Cue {
    std::wstring name,track;
    std::vector<std::pair<std::wstring,std::wstring>> fields;
    uint64_t revision=0;
};
using Cues=std::vector<Cue>;
using Groups=std::map<int64_t,Cues>;
int64_t tick(double t) { return std::llround(t*120000); }

Cue eventCue(const Marker& e,uint64_t revision) {
    auto decimal=[](float n) {
        char buf[48];
        auto result=std::to_chars(buf,buf+sizeof(buf),n);
        return std::wstring(buf,result.ptr);
    };
    auto& v=e.values;
    Cue cue{wide(e.name),std::to_wstring(e.track),{
        {L"int",std::to_wstring(v.integer)},{L"float",decimal(v.number)},{L"string",wide(v.text)}
    },revision};
    if (!v.audio.empty()) {
        cue.fields.emplace_back(L"audio",wide(v.audio));
        cue.fields.emplace_back(L"volume",decimal(v.volume));
        cue.fields.emplace_back(L"balance",decimal(v.balance));
    }
    return cue;
}

// A group normally carries one revision. Only a partial update across
// different arrangements needs a separate revision for each numbered cue.
std::wstring cueTag(const Cues& cues) {
    bool shared=std::all_of(cues.begin(),cues.end(),[&](auto& c){return c.revision==cues.front().revision;});
    std::wstring name=tag;
    for (auto& cue:cues) {
        wchar_t buf[18]{};
        std::swprintf(buf,std::size(buf),L"/%016llx",static_cast<unsigned long long>(cue.revision));
        name+=buf;
        if (shared) break;
    }
    return name;
}

Cues readCues(const Session& h,const MarkerApi& api,AEGP_MarkerValP marker,const std::wstring& name) {
    A_long count=0;
    SAE_CHECK(api->AEGP_CountCuePointParams(marker,&count));
    std::map<long,Cue> indexed;
    for (A_long i=0;i<count;++i) {
        AEGP_MemHandle k=nullptr,v=nullptr;
        SAE_CHECK(api->AEGP_GetIndCuePointParam(h.id,marker,i,&k,&v));
        auto key=takeText(h.basic,k),value=takeText(h.basic,v);
        wchar_t* end=nullptr;
        long index=std::wcstol(key.c_str(),&end,10);
        if (index>0 && *end==L'.') key.erase(0,size_t(end-key.c_str())+1);
        auto& cue=indexed[index];
        if (key==L"name") cue.name=std::move(value);
        else if (key==L"track") cue.track=std::move(value);
        else cue.fields.emplace_back(std::move(key),std::move(value));
    }
    Cues cues;
    auto revision=name.c_str()+tagLen;
    for (auto& [index,cue]:indexed) {
        if (*revision==L'/') {
            wchar_t* end=nullptr;
            cue.revision=std::wcstoull(revision+1,&end,16);
            if (*end==L'/') revision=end;
        }
        cues.push_back(std::move(cue));
    }
    return cues;
}

struct MarkerData {
    const MarkerApi& api;
    AEGP_MarkerValP marker=nullptr;
    explicit MarkerData(const MarkerApi& a) : api(a) { SAE_CHECK(api->AEGP_NewMarker(&marker)); }
    ~MarkerData() { api->AEGP_DisposeMarker(marker); }
};

void setCues(const MarkerApi& api,AEGP_MarkerValP marker,const Cues& cues) {
    A_long count=0;
    SAE_CHECK(api->AEGP_CountCuePointParams(marker,&count));
    while (count>0) SAE_CHECK(api->AEGP_DeleteIndCuePointParam(marker,--count));
    auto param=[&](const std::wstring& key,const std::wstring& value) {
        SAE_CHECK(api->AEGP_InsertCuePointParam(marker,count));
        SAE_CHECK(api->AEGP_SetIndCuePointParam(marker,count,unicode(key),A_long(key.size()),
                                                 unicode(value),A_long(value.size())));
        ++count;
    };
    std::wstring comment;
    for (size_t i=0;i<cues.size();++i) {
        auto& cue=cues[i];
        if (i) comment+=L"、";
        if (cue.track!=L"0") comment+=L"["+cue.track+L"] ";
        comment+=cue.name;
        auto prefix=cues.size()==1?L"":std::to_wstring(i+1)+L".";
        param(prefix+L"name",cue.name);
        param(prefix+L"track",cue.track);
        for (auto& [key,value]:cue.fields) param(prefix+key,value);
    }
    auto name=cueTag(cues);
    SAE_CHECK(api->AEGP_SetMarkerString(marker,AEGP_MarkerString_CUE_POINT_NAME,unicode(name),A_long(name.size())));
    SAE_CHECK(api->AEGP_SetMarkerString(marker,AEGP_MarkerString_COMMENT,unicode(comment),A_long(comment.size())));
}

using Names=std::set<std::wstring>;
Names selectedNames(const std::vector<std::string>& names) {
    Names result;
    for (auto& name:names) result.insert(wide(name));
    return result;
}

// Match repeated occurrences one by one so rewriting a subset keeps the
// order of simultaneous events and never duplicates an existing occurrence.
bool mergeCues(Cues& existing,const Names& names,Cues& incoming) {
    bool changed=!incoming.empty();
    for (auto it=existing.begin();it!=existing.end();) {
        if (!names.count(it->name)) { ++it;continue; }
        changed=true;
        auto next=std::find_if(incoming.begin(),incoming.end(),[&](auto& cue) {
            return cue.name==it->name && cue.track==it->track;
        });
        if (next==incoming.end()) it=existing.erase(it);
        else {
            *it++=std::move(*next);
            incoming.erase(next);
        }
    }
    for (auto& cue:incoming) existing.push_back(std::move(cue));
    return changed;
}

MarkerResult applyMarkers(Instance& fx,const Names& names,Groups pending={}) {
    auto& h=fx.host;
    MarkerApi api(h.basic,kAEGPMarkerSuite,kAEGPMarkerSuiteVersion3);
    Stream markers(h,fx.layer,AEGP_LayerStream_MARKER);
    MarkerResult result;
    auto times=markers.times();
    for (auto i=AEGP_KeyframeIndex(times.size());i>0;) {
        --i;
        Value value(h,markers,i);
        auto marker=value.data.val.markerP;
        auto name=readCueName(h,api,marker);
        auto next=pending.find(tick(times[i]));
        if (!generated(name)) {
            if (next!=pending.end()) { pending.erase(next);++result.skipped; }
            continue;
        }
        Cues cues;
        if (!names.empty()) {
            cues=readCues(h,api,marker,name);
            Cues empty;
            if (!mergeCues(cues,names,next==pending.end()?empty:next->second)) continue;
        } else if (next!=pending.end()) cues=std::move(next->second);
        if (next!=pending.end()) { pending.erase(next);++result.written; }
        else ++result.removed;
        if (cues.empty()) SAE_CHECK(h.keys->AEGP_DeleteKeyframe(markers.ref,i));
        else {
            setCues(api,marker,cues);
            SAE_CHECK(h.keys->AEGP_SetKeyframeValue(markers.ref,i,&value.data));
        }
    }
    for (auto& [time,cues]:pending) {
        MarkerData marker(api);
        setCues(api,marker.marker,cues);
        AEGP_StreamVal2 v{};
        v.markerP=marker.marker;
        markers.setKey(ticks(time/120000.),v);
        ++result.written;
    }
    return result;
}
}

int clearEventMarkers(Instance& fx) {
    return applyMarkers(fx,{}).removed;
}

int clearMarkers(Instance& fx,const std::vector<std::string>& names) {
    Undo undo(fx.host,tr("清除 Spine 事件标记","Clear Spine Event Markers"));
    return applyMarkers(fx,selectedNames(names)).removed;
}

uint64_t readMarkerRevision(const Session& h,AEGP_LayerH layer,uint64_t legacyRevision) {
    Stream markers(h,layer,AEGP_LayerStream_MARKER);
    auto n=markers.count();
    if (!n) return 0;
    MarkerApi api(h.basic,kAEGPMarkerSuite,kAEGPMarkerSuiteVersion3);
    uint64_t revision=0;
    for (A_long i=0;i<n;++i) {
        auto name=readCueName(h,api,Value(h,markers,AEGP_KeyframeIndex(i)).data.val.markerP);
        if (!generated(name)) continue;
        uint64_t current=legacyRevision;
        if (name!=tag) {
            wchar_t* end=nullptr;
            current=std::wcstoull(name.c_str()+tagLen+1,&end,16);
            if (*end==L'/') return UINT64_MAX;
        }
        if (revision && revision!=current) return UINT64_MAX;
        revision=current;
    }
    return revision;
}

std::pair<double,double> eventRange(Instance& fx) {
    auto& h=fx.host;
    A_Time start{},duration{};
    SAE_CHECK(h.layers->AEGP_GetLayerInPoint(fx.layer,AEGP_LTimeMode_LayerTime,&start));
    SAE_CHECK(h.layers->AEGP_GetLayerDuration(fx.layer,AEGP_LTimeMode_LayerTime,&duration));
    return {seconds(start),seconds(start)+seconds(duration)};
}

uint64_t markerRevision(Instance& fx,const Timeline& timeline) {
    auto [from,to]=eventRange(fx);
    return timeline.markerRevision(from,to);
}

MarkerResult writeMarkers(Instance& fx,const std::vector<std::string>& names) {
    auto& h=fx.host;
    auto b=fx.read();
    auto source=sourceFor(h,b);
    Timeline timeline(source->rig(),fx.playback(b));
    auto [from,to]=eventRange(fx);
    auto revision=timeline.markerRevision(from,to);
    auto selected=selectedNames(names);
    Groups groups;
    for (auto& e:timeline.markers(from,to))
        if (e.time<to && (selected.empty() || selected.count(wide(e.name))))
            groups[tick(e.time)].push_back(eventCue(e,revision));
    Undo undo(h,tr("写入 Spine 事件","Write Spine Events"));
    return applyMarkers(fx,selected,std::move(groups));
}
}
