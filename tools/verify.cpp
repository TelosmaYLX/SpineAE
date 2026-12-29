#include "sae/engine.h"
#include "sae/render.h"
#include <algorithm>
#include <future>
#include <cstring>
#include <stdexcept>

using namespace sae;
namespace {
struct Result {
    std::vector<SaMatrix> bones;
    std::vector<SaColor> pixels;
    bool operator==(const Result& other) const {
        return bones.size()==other.bones.size() && pixels.size()==other.pixels.size() &&
            !std::memcmp(bones.data(),other.bones.data(),bones.size()*sizeof(SaMatrix)) &&
            !std::memcmp(pixels.data(),other.pixels.data(),pixels.size()*sizeof(SaColor));
    }
};
constexpr int size=160;
constexpr double target=.35;
Result draw(Player& player,const Source& source,const Timeline& timeline,Transform matrix) {
    auto frame=player.sample(timeline,target);
    Plan plan(size,size);
    plan.add(frame,matrix);
    plan.bin();
    Result result;
    result.bones.assign(frame.bones,frame.bones+frame.bone_count);
    // An inactive skin bone retains the last pose of its previous skin.
    for (auto& bone:result.bones) if (!bone.active) bone={};
    result.pixels.resize(size*size);
    renderCpu(plan,source.asset().textures,{result.pixels.data(),size,size,size*16,Format::rgba32f},false);
    return result;
}
}

bool verifyFrame(const std::shared_ptr<Source>& source) {
    auto& rig=source->rig();
    auto sequential=source->checkout();
    Playback playback=initialPlayback(*source);
    auto box=measure(sequential.sample(Timeline(rig,playback),target));
    if (!box.valid()) {
        for (auto& action:rig.actions) {
            playback.tracks[0].actions={{0,action.name}};
            box=measure(sequential.sample(Timeline(rig,playback),target));
            if (box.valid()) break;
        }
    }
    Timeline tl(rig,playback);
    auto t=fit(box,size,size);
    for (int tick=0;tick<21;++tick) sequential.sample(tl,tick/60.,SA_POSE);
    auto expected=draw(sequential,*source,tl,t);
    auto fresh=[&] {
        auto p=source->checkout();
        return draw(p,*source,tl,t);
    };
    auto concurrent=std::async(std::launch::async,fresh);
    auto direct=fresh();
    if (!(expected==direct)) throw std::runtime_error("跳帧不一致");
    if (!(expected==concurrent.get())) throw std::runtime_error("并发不一致");
    sequential.sample(tl,1.27);
    if (!(expected==draw(sequential,*source,tl,t))) throw std::runtime_error("倒退不一致");
    AssetLinks links;
    links.skeleton=source->asset().skeleton;
    auto reload=std::make_shared<Source>(loadAsset(source->asset().path,links));
    auto reloaded=reload->checkout();
    if (!(expected==draw(reloaded,*reload,Timeline(reload->rig(),playback),t)))
        throw std::runtime_error("重载不一致");
    return std::any_of(expected.pixels.begin(),expected.pixels.end(),[](auto c){return c.a>0;});
}
