#include "model/pins.h"
namespace sae::ae {
Trajectories trajectories(Source& source,const Timeline& timeline,const Binding& b,Reader& reader,
                          int width,int height,const std::vector<Link>& links,const std::vector<double>& times) {
    std::vector<int> indices;
    Trajectories out(links.size());
    for (auto& l:links) indices.push_back(targetIndex(source.rig(),l.target));
    for (auto& pins:out) pins.reserve(times.size());
    auto player=source.checkout();
    for (auto t:times) {
        auto frame=player.sample(timeline,t,SA_POSE);
        auto m=reader.placement(t,width,height,timeline).matrix(b.reference);
        for (size_t i=0;i<links.size();++i) {
            auto values=links[i].target.slot.empty()?frame.bones:frame.points;
            auto pin=decompose(values[indices[i]],m);
            if (!out[i].empty()) pin.rotation=unwrap(out[i].back().rotation,pin.rotation);
            out[i].push_back(pin);
        }
    }
    return out;
}
}
