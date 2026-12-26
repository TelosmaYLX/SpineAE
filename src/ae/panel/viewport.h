#pragma once
#include "model/console.h"
#include <algorithm>
#include <cmath>

namespace sae::ae::panel {
// Normalized visible interval. The coordinate system survives resizing and
// changing lanes. A drag always starts from a copy of the original interval.
struct Viewport {
    double left=0,span=1;
    double start(const Arrangement& lane) const { return lane.start+left*(lane.end-lane.start); }
    double end(const Arrangement& lane) const { return start(lane)+span*(lane.end-lane.start); }
    static double minimum(const Arrangement& lane) {
        if (lane.end<=lane.start) return 1;
        return std::clamp(4*lane.frame/(lane.end-lane.start),.00001,1.);
    }
    void moveTo(double position) { left=std::clamp(position,0.,1.-span); }
    void zoom(const Arrangement& lane,double factor,double anchor) {
        double previous=span;
        span=std::clamp(previous*factor,minimum(lane),1.);
        moveTo(left+anchor*(previous-span));
    }
    void trimLeft(const Arrangement& lane,double delta) {
        double right=std::min(1.,left+span);
        left=std::clamp(left+delta,0.,std::max(0.,right-minimum(lane)));
        span=right-left;
    }
    void trimRight(const Arrangement& lane,double delta) {
        span=std::clamp(span+delta,std::min(span,minimum(lane)),1.-left);
    }
    int offset(const Arrangement& lane,double time,int width) const {
        if (lane.end<=lane.start) return 0;
        double ratio=(time-start(lane))/(end(lane)-start(lane));
        return int(std::round(std::clamp(ratio,0.,1.)*width));
    }
    double timeAt(const Arrangement& lane,int offset,int width) const {
        double at=lane.snap(start(lane)+offset*(end(lane)-start(lane))/std::max(1,width));
        if (at>=lane.end-1e-8) at-=lane.frame;
        if (at<lane.start-1e-8) at+=lane.frame;
        return std::max(lane.start,at);
    }
};
}
