#pragma once
#include "model/params.h"
#include <algorithm>
namespace sae::ae {
// Samples are uniformly spaced in comp time. Keep both edges of every pause.
template<class Same,class Linear>
std::vector<size_t> bakeFrames(size_t count,bool simplify,bool keepEnd,Same same,Linear linear) {
    std::vector<size_t> frames;
    if (!count) return frames;
    frames.push_back(0);
    if (count==1) return frames;
    bool still=simplify && same(0,1);
    for (size_t i=1;i+1<count;++i) {
        bool next=simplify && same(i,i+1);
        if (!simplify || still!=next || (!still && !linear(frames.back(),i+1)))
            frames.push_back(i);
        still=next;
    }
    if (keepEnd || frames.size()>1 || !still) frames.push_back(count-1);
    return frames;
}

template<class Sample>
std::vector<size_t> pinFrames(size_t count,bool simplify,bool keepEnd,Sample sample) {
    Vector3 low{},high{};
    return bakeFrames(count,simplify,keepEnd,[&](size_t i,size_t j) {
        auto a=sample(i),b=sample(j);
        return a.x==b.x && a.y==b.y && a.z==b.z;
    },[&](size_t first,size_t last) {
        // Intersect the slopes that reproduce every interior sample within 0.0001
        // units. Recheck the endpoint against that interval in constant time.
        auto a=sample(first),b=sample(last-1),c=sample(last);
        double n=double(last-first);
        auto fits=[&](double x,double y,double z,double& lo,double& hi) {
            constexpr double tolerance=.0001;
            double minSlope=(y-x-tolerance)/(n-1),maxSlope=(y-x+tolerance)/(n-1);
            lo=n==2?minSlope:std::max(lo,minSlope);
            hi=n==2?maxSlope:std::min(hi,maxSlope);
            double slope=(z-x)/n;
            return lo<=slope && slope<=hi;
        };
        return fits(a.x,b.x,c.x,low.x,high.x) && fits(a.y,b.y,c.y,low.y,high.y) &&
               fits(a.z,b.z,c.z,low.z,high.z);
    });
}

using Trajectories=std::vector<std::vector<Pin>>;
// Each requested layer time is evaluated once, irrespective of how many pins were selected.
Trajectories trajectories(Source&,const Timeline&,const Binding&,Reader&,int width,int height,
                          const std::vector<Link>& links,const std::vector<double>& times);
}
