#include "sae/time.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sae {
// Partition at every authored key, action switch and local rate reversal.
// Solve the actual animation clock for the crossing, including loop numbers.
std::vector<Marker> Timeline::markers(double from,double to) const {
    double duration=settings_.sequenceDuration();
    if (duration<=0 || to<0 || from>to) return markersInRange(from,to);
    auto events=markersInRange(std::min(0.,from),duration);
    std::vector<Marker> result;
    for (auto& event:events) {
        if (event.time<0) { result.push_back(event);continue; }
        if (event.time>=duration-1e-9) continue;
        double first=std::max(0.,std::ceil((from-event.time-1e-9)/duration));
        for (double lap=first;;++lap) {
            double time=event.time+lap*duration;
            if (time>to+1e-9) break;
            result.push_back({time,event.track,event.name,event.values});
        }
    }
    std::stable_sort(result.begin(),result.end(),[](auto& a,auto& b){return a.time<b.time;});
    return result;
}

std::vector<Marker> Timeline::markersInRange(double from,double to) const {
    std::vector<Marker> out;
    if (!(from<=to)) return out;
    for (size_t n=0;n<clips_.size();++n) {
        const auto& t=settings_.tracks[n];
        const auto& clips=clips_[n];
        for (size_t k=0;k<clips.size();++k) {
            const auto& clip=clips[k];
            if (clip.events.empty()) continue;
            double start=std::max(from,clip.at);
            double next=k+1<clips.size()?clips[k+1].at:INFINITY;
            if (clip.range.length>0) next=std::min(next,clip.at+clip.range.length);
            double finish=std::min(to,next);
            if (finish<start || start==next) continue;
            std::vector<double> cuts{start,finish};
            for (auto* c : {&t.rate,&t.offset,&t.enabled,&t.loop})
                for (auto& key : c->keys()) if (key.at>start && key.at<finish) cuts.push_back(key.at);
            std::sort(cuts.begin(),cuts.end());
            auto push=[&](double when,const Event& event){
                if (when<next-1e-8 && when<=to+1e-9 && t.enabled.value(when)>=.5)
                    out.push_back({when,int(n),event.name,event.values});
            };
            for (size_t j=1;j<cuts.size();++j) {
                auto a=cuts[j-1],b=cuts[j];
                if (a==b && start!=finish) continue;
                const bool repeat=clip.range.repeats(t.loop.value(a)>=.5);
                const bool loop=repeat && clip.duration>0;
                auto at=[&](double time){ return clock(n,clip,time,repeat); };
                // Small partitions bound non-monotone eased curves. Straight tracks use one interval.
                const bool varying=t.rate.keys().size()>1 || t.offset.keys().size()>1;
                const int partitions=varying?std::max(1,int(std::ceil((b-a)*120))):1;
                for (int i=0;i<partitions;++i) {
                    double lo=a+(b-a)*i/partitions,hi=a+(b-a)*(i+1)/partitions;
                    double x=at(lo),y=at(hi);
                    bool forward=y>=x;
                    for (const auto& event : clip.events) {
                        double cycle=clip.duration;
                        auto first=loop?int64_t(std::ceil((std::min(x,y)-event.time)/cycle-1e-10)):0;
                        auto last=loop?int64_t(std::floor((std::max(x,y)-event.time)/cycle+1e-10)):0;
                        for (auto lap=first;lap<=last;++lap) {
                            double mark=event.time+lap*cycle;
                            if (std::abs(x-mark)<1e-10) {
                                if (lo==start) push(lo,event);
                                continue;
                            }
                            if (mark<std::min(x,y) || mark>std::max(x,y)) continue;
                            double left=lo,right=hi;
                            for (int iter=0;iter<44;++iter) {
                                double mid=(left+right)/2;
                                if ((at(mid)<mark)==forward) left=mid; else right=mid;
                            }
                            push(right,event);
                        }
                    }
                }
            }
        }
    }
    std::stable_sort(out.begin(),out.end(),[](auto& a,auto& b){return a.time<b.time;});
    return out;
}
}
