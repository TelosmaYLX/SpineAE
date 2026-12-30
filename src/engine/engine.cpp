#include "sae/language.h"
#include "sae/engine.h"
#include <algorithm>
#include <exception>
#include <thread>
#include <stdexcept>

namespace sae {
namespace {
const SaApi& route(Version version) {
    const SaApi* api=nullptr;
    switch (version) {
#define SAE_LINE(id, line) case Version::v##id: api=sae_get_api##id(SAE_ABI); break;
#include "sae/versions.inc"
#undef SAE_LINE
    }
    if (!api || api->version!=uint32_t(version) || api->size!=sizeof(SaApi) || api->abi!=SAE_ABI)
        throw std::runtime_error(sae::tr("Spine 运行库版本不匹配","Spine runtime version mismatch"));
    return *api;
}

void describe(Rig& rig,const SaInfo& info) {
    rig.x=info.x; rig.y=info.y; rig.width=info.width; rig.height=info.height;
    Constraint* constraint=nullptr;
    for (uint32_t i=0;i<info.count;++i) {
        const auto& item=info.items[i];
        std::string name=item.name?item.name:"";
        switch(item.kind) {
            case SA_ACTION: rig.actions.push_back({name,item.value}); break;
            case SA_SKIN: rig.skins.push_back(name); break;
            case SA_BONE: rig.bones.push_back({name,item.parent,item.value,item.rgba}); break;
            case SA_SLOT:
            case SA_SLOT_HIDDEN: rig.slots.push_back({name,item.parent,int(item.value),item.kind==SA_SLOT_HIDDEN}); break;
            case SA_POINT: rig.points.push_back({name,item.parent}); break;
            case SA_IK: constraint=&rig.ik.emplace_back(Constraint{name,item.value,item.parent}); break;
            case SA_TRANSFORM_CONSTRAINT: constraint=&rig.transform.emplace_back(Constraint{name}); break;
            case SA_PATH_CONSTRAINT: constraint=&rig.path.emplace_back(Constraint{name,0,item.parent}); break;
            case SA_SLIDER: constraint=&rig.slider.emplace_back(Constraint{name,item.value,item.parent}); break;
            case SA_CONSTRAINT_BONE: constraint->bones.push_back(item.parent); break;
            case SA_AUDIO_DIRECTORY: rig.audioDirectory=name; break;
            case SA_EVENT_DEFINITION: rig.events.push_back(name); break;
            case SA_PATH_ATTACHMENT: rig.slots.at(item.parent).hasPath=true; break;
            case SA_MISSING_SLOT: rig.slots.at(item.parent).missingImage=true; break;
            case SA_CLIP: rig.clipping.push_back({item.parent,int(item.value)}); break;
            case SA_MISSING: rig.missing.push_back(name); break;
            case SA_EVENT: {
                auto& e=item.event;
                rig.actions.at(item.parent).events.push_back({name,item.value,
                    {e.integer,e.number,e.text?e.text:"",e.audio?e.audio:"",e.volume,e.balance}});
                break;
            }
            case SA_PHYSICS: constraint=&rig.physics.emplace_back(Constraint{name,item.value}); break;
        }
    }
}
uint64_t simulationRevision(const Timeline& timeline,bool hasPhysics) {
    auto& p=timeline.settings();
    if (hasPhysics && p.physics &&
        ((p.motion && !p.motionRevision) ||
         ((!p.iks.empty() || !p.bones.empty() || !p.constraints.empty()) && !p.controlRevision)))
        return 0;
    // The two AE callbacks often share a state serial. Hash them in order:
    // XORing the serials together would erase every controller edit.
    auto revision=timeline.revision();
    for (uint64_t serial:{p.motionRevision,p.controlRevision}) {
        for (unsigned shift=0;shift<64;shift+=8)
            revision=(revision^uint8_t(serial>>shift))*1099511628211ull;
    }
    return revision;
}
struct Query {
    const Timeline& timeline;
    std::vector<SaKey>& keys;
    std::vector<SaIkTarget>& iks;
    std::vector<SaSlider>& sliders;
    std::vector<SaBoneControl>& bones;
    std::exception_ptr error;
    std::vector<SaConstraintControl> constraints;
    std::vector<CubicPath> paths;
    static int32_t constraintsAt(void* user,double time,const SaConstraintControl** out) noexcept {
        auto& q=*static_cast<Query*>(user);
        try {
            q.timeline.constraintsAt(time,q.constraints,q.paths);
            *out=q.constraints.data();
            return int32_t(q.constraints.size());
        } catch (...) { q.error=std::current_exception();return -1; }
    }
    static int32_t motion(void* user,double previous,double time,SaMotion* out) noexcept {
        auto& q=*static_cast<Query*>(user);
        try {
            *out=q.timeline.settings().motion(q.timeline,previous,time);
            return 1;
        } catch (...) { q.error=std::current_exception();return 0; }
    }
    static int32_t resolve(void* user,double time,double previous,const SaKey** keys) noexcept {
        auto& q=*static_cast<Query*>(user);
        try {
            q.timeline.resolve(time,previous,q.keys);
            *keys=q.keys.data();
            return int32_t(q.keys.size());
        } catch (...) { q.error=std::current_exception();return -1; }
    }
    static int32_t skinsAt(void* user,double time,const int32_t** out) noexcept {
        auto& q=*static_cast<Query*>(user);
        try {
            auto& items=q.timeline.skinsAt(time);
            *out=items.data();
            return int32_t(items.size());
        } catch (...) { q.error=std::current_exception();return -1; }
    }
    static int32_t hiddenAt(void* user,double time,const int32_t** out) noexcept {
        auto& q=*static_cast<Query*>(user);
        try {
            auto& items=q.timeline.hiddenAt(time);
            *out=items.data();
            return int32_t(items.size());
        } catch (...) { q.error=std::current_exception();return -1; }
    }
    static int32_t controlsAt(void* user,double time,const SaIkTarget** ik,int32_t* ikCount,
                              const SaSlider** sliders,int32_t* sliderCount,SaForces* forces,
                              const SaBoneControl** bones,int32_t* boneCount) noexcept {
        auto& q=*static_cast<Query*>(user);
        try {
            q.timeline.controlsAt(time,q.iks,q.sliders,*forces,q.bones);
            *ik=q.iks.data(); *ikCount=int32_t(q.iks.size());
            *sliders=q.sliders.data(); *sliderCount=int32_t(q.sliders.size());
            *bones=q.bones.data(); *boneCount=int32_t(q.bones.size());
            return 1;
        } catch (...) { q.error=std::current_exception();return 0; }
    }
};
}

SaRuntime* Source::create() const {
    std::vector<SaRegion> regions;
    regions.reserve(asset_.regions.size());
    for (auto& r : asset_.regions) {
        auto& tex=asset_.textures.at(r.page);
        regions.push_back({r.name.c_str(),r.page,tex.width,tex.height,r.x,r.y,r.width,r.height,
                           r.originalWidth,r.originalHeight,r.offsetX,r.offsetY,r.degrees,r.mip,!tex.available()});
    }
    SaInput input{asset_.bytes.data(),int32_t(asset_.bytes.size()-1),asset_.header.binary,
                  regions.data(),uint32_t(regions.size())};
    SaError error{};
    auto* handle=api_.create(&input,&error);
    if (!handle) throw std::runtime_error(error.text);
    return handle;
}

Source::Source(Asset asset) : asset_(std::move(asset)),api_(route(asset_.header.version)) {
    std::unique_ptr<SaRuntime,decltype(api_.destroy)> first(create(),api_.destroy);
    auto info=api_.info(first.get());
    imported_=info.import_bytes;
    // Each runtime owns mutable attachments and its own import arena.
    // Limit idle copies, without blocking simultaneous render checkouts.
    size_t threads=std::clamp(std::thread::hardware_concurrency(),16u,64u);
    slots_=std::clamp<size_t>((128ull<<20)/std::max<size_t>(1,imported_),1,threads);
    pool_.reserve(slots_);
    describe(rig_,info);
    rig_.missing.insert(rig_.missing.end(),asset_.missing.begin(),asset_.missing.end());
    std::sort(rig_.missing.begin(),rig_.missing.end());
    rig_.missing.erase(std::unique(rig_.missing.begin(),rig_.missing.end()),rig_.missing.end());
    pool_.push_back({first.release(),0});
}
Source::~Source() {
    for (auto& idle:pool_) api_.destroy(idle.runtime);
}
Player Source::checkout(const Timeline* timeline) {
    auto owner=shared_from_this();
    auto revision=timeline?simulationRevision(*timeline,!rig_.physics.empty()):0;
    std::unique_lock lock(mutex_);
    auto match=[&](uint64_t id) {
        return std::find_if(pool_.rbegin(),pool_.rend(),[&](auto& e){return e.revision==id;});
    };
    auto it=match(revision);
    if (it==pool_.rend()) it=match(0);
    if (it==pool_.rend()) {
        if (pool_.empty() || instances_.load(std::memory_order_relaxed)<slots_) {
            lock.unlock();
            auto* runtime=create();
            instances_.fetch_add(1,std::memory_order_relaxed);
            return Player(std::move(owner),runtime);
        }
        it=std::prev(pool_.rend());
    }
    auto* runtime=it->runtime;
    pool_.erase(std::prev(it.base()));
    return Player(std::move(owner),runtime);
}
void Source::recycle(SaRuntime* runtime,uint64_t revision) {
    std::unique_lock lock(mutex_);
    SaRuntime* retired=nullptr;
    if (pool_.size()==slots_) {
        instances_.fetch_sub(1,std::memory_order_relaxed);
        retired=pool_.front().runtime;
        pool_.erase(pool_.begin());
    }
    pool_.push_back({runtime,revision});
    lock.unlock();
    if (retired) api_.destroy(retired);
}
Player::Player(std::shared_ptr<Source> source,SaRuntime* runtime) : owner_(std::move(source)),runtime_(runtime) {}
Player::~Player() { if (runtime_) owner_->recycle(runtime_,revision_); }

Playback initialPlayback(Source& source) {
    const auto& rig=source.rig();
    Playback settings;
    auto idle=std::find_if(rig.actions.begin(),rig.actions.end(),[](const Action& a){
        return a.name=="Idle" || a.name=="idle" || a.name=="IDLE";
    });
    if (!rig.actions.empty())
        settings.tracks[0].actions={{0,(idle==rig.actions.end()?rig.actions.front():*idle).name}};
    auto player=source.checkout();
    auto count=[&] {return player.sample(Timeline(rig,settings),0).draw_count;};
    // No default attachments, e.g. mix-and-match exports. Pick a complete skin.
    if (!rig.skins.empty() && !count()) {
        std::vector<std::string> chosen;
        uint32_t best=0;
        for (auto& name : rig.skins) {
            settings.skins={name};
            auto n=count();
            if (n>best) { chosen=settings.skins; best=n; }
        }
        settings.skins=std::move(chosen);
    }
    // Pick the normal starting skin before applying editor visibility.
    for (auto& slot:rig.slots) if (slot.hidden) settings.hiddenSlots.push_back(slot.name);
    return settings;
}

SaFrame Player::sample(const Timeline& timeline,double seconds,SaSampleMode mode,const std::string& previewSlot,
                       const std::vector<SaTexturePlacement>& placements) {
    if (!runtime_) throw std::runtime_error(sae::tr("求值上下文已失效","Evaluation context expired"));
    const auto& p=timeline.settings();
    Query query{timeline,keys_,iks_,sliders_,bones_,{}};
    auto physics=!p.physics?SA_PHYSICS_OFF:p.continuousPhysics?SA_PHYSICS_CONTINUOUS:SA_PHYSICS_AUTHORED;
    auto& initialSkins=timeline.skinsAt(seconds);
    auto revision=simulationRevision(timeline,!owner_->rig_.physics.empty());
    revision_=p.physics && !owner_->rig_.physics.empty() && revision && (p.controlRevision || p.motionRevision)?revision:0;
    SaSample s{seconds,p.warmup,timeline.cycleWarmup(),revision,physics,mode,
               initialSkins.data(),uint32_t(initialSkins.size()),Query::resolve,&query,
               p.motion?Query::motion:nullptr,
               timeline.hasDynamicSkins()?Query::skinsAt:nullptr,
               timeline.hasHiddenSlots()?Query::hiddenAt:nullptr,
               timeline.hasControls()?Query::controlsAt:nullptr,
               p.constraints.empty()?nullptr:Query::constraintsAt,0,
               placements.data(),uint32_t(placements.size())};
    if (mode==SA_MESH_GUIDES && !previewSlot.empty()) {
        const auto& slots=owner_->rig_.slots;
        auto it=std::find_if(slots.begin(),slots.end(),[&](auto& slot){return slot.name==previewSlot;});
        if (it!=slots.end()) s.preview_slot=int32_t(it-slots.begin())+1;
    }
    SaFrame frame{};
    SaError error{};
    if (!owner_->api_.sample(runtime_,&s,&frame,&error)) {
        owner_->api_.destroy(runtime_);
        runtime_=nullptr;
        if (query.error) std::rethrow_exception(query.error);
        throw std::runtime_error(error.text);
    }
    return frame;
}
}
