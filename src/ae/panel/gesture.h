#pragma once
#include "model/console.h"
#include <algorithm>
#include <cmath>
#include <optional>

namespace sae::ae::panel {
enum class Gesture { none, pick, drop, move, trim, trimIn, pending, scrub, navigate, box, batch, resizeTracks };

// Capture-scoped state. The selected track and the edit being submitted outlive
// WM_CAPTURECHANGED, which AE can deliver synchronously inside ReleaseCapture.
struct TimelineGesture {
    Gesture kind=Gesture::none;
    bool valid=false,occupied=false,replacing=false;
    int snapped=0;
    bool stepping=false,stepLimited=false;
    std::optional<double> seam;

    void target(int track,size_t previous,bool precise,bool force) {
        occupied=false;
        valid=track>=0;
        stepping=kind==Gesture::trim && precise && force;
        stepLimited=false;
        snapped=0;
        if (track!=int(previous) || precise || replacing) seam.reset();
    }
    // Round each candidate from the clip start. Rounding each lap separately
    // introduces drift for periods that are not an integer number of frames.
    double wholeCycles(const Arrangement& lane,int index,double period,int count,double raw) {
        double start=lane.clips[index].at,limit=lane.end;
        if (index+1<int(lane.clips.size())) limit=std::min(limit,lane.clips[index+1].at);
        int available=int(std::round((limit-start)/period));
        if (lane.snap(start+available*period)>limit+1e-8) --available;
        if (available<1) return raw;
        stepLimited=count>available;
        snapped=std::clamp(count,1,available);
        return lane.snap(start+snapped*period);
    }
};
}
