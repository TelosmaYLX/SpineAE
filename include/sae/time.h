#pragma once
#include "sae/rig.h"
#include "sae/runtime.h"
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace sae {
enum class Interpolation { linear, hold, bezier };
struct Key {
    double at, value;
    Interpolation interpolation=Interpolation::linear;
    // Cubic handles in seconds and value units, relative to each endpoint.
    double inTime=0, inValue=0, outTime=0, outValue=0;
};
class Curve {
public:
    Curve(double value=0);
    explicit Curve(std::vector<Key> keys);
    double value(double time) const;
    double integral(double from,double to) const;
    const std::vector<Key>& keys() const { return keys_; }
private:
    std::vector<Key> keys_;
    std::vector<double> prefix_;
    double evaluate(double time,bool integrate) const;
};

double actionPeriod(double duration);
struct ActionSpan {
    double length=0;  // Zero extends to the next switch.
    int loop=-1;      // -1 inherits the track.
    int flip=0;       // Horizontal bit 1, vertical bit 2.
    double in=0;      // Clip in-point offset in action seconds.
    double rate=1;    // Per-clip speed multiplier (negative plays in reverse).
    double fadeOut=0; // Fade-out duration at clip end in seconds.
    bool repeats(bool fallback) const { return loop<0?fallback:loop!=0; }
    bool operator==(const ActionSpan& b) const {
        return length==b.length && loop==b.loop && flip==b.flip &&
               in==b.in && rate==b.rate && fadeOut==b.fadeOut;
    }
};
struct Switch {
    double at;
    std::string name;
    double mix=-1;
    ActionSpan range;
    bool natural=false; // Computed from the action duration, not an authored trim.
    bool ended(double time) const { return range.length>0 && time>=at+range.length-1e-8; }
    struct Transition { double duration; bool fade=false; };
    Transition transition(double global,const Switch* prior,bool overlay,double frame) const;
    bool operator==(const Switch& other) const { return at==other.at && name==other.name && mix==other.mix && range==other.range && natural==other.natural; }
};
// Only an explicitly authored first-clip mix connects the previous lap.
// Negative means the main track does not meet both ends of the sequence.
double loopTransition(const std::vector<Switch>& clips,double period);
struct Track {
    std::vector<Switch> actions;
    Curve rate{1}, offset, weight{1}, enabled{1}, loop{1}, additive;
    double mix=0; // Zero follows clip overlap.
};
class Timeline;
struct SkinKey {
    double at=0;
    std::vector<std::string> skins;
};
struct HiddenKey {
    double at=0;
    std::vector<std::string> slots;
};
struct CubicPath {
    std::vector<float> vertices;
    bool closed=false;
};
struct ConstraintDrive {
    std::string name;
    bool path=false;
    Curve mix{1},position,spacing;
    std::function<CubicPath(const Timeline&,double)> mask;
    Curve takeover;
};
struct SliderDrive {
    std::string name;
    Curve value; // Progress 0..1 mapped to slider animation duration.
    Curve mix{1},mode{SA_BONE_TAKEOVER};
};
struct IkDrive {
    std::string name;
    Curve mix;  // 0..1 blend weight.
    Curve mode{SA_BONE_ADDITIVE}; // SaBoneMode at layer time.
    // Returns skeleton-space world target (takeover) or world delta (additive), or NaN if neutral/unavailable.
    std::function<std::pair<float,float>(const Timeline&,double,int)> target;
};
struct BoneDrive {
    std::string name;
    Curve mix;  // 0..1 blend weight.
    Curve mode; // SaBoneMode at layer time.
    // Returns skeleton-space world matrix or additive delta at layer time, or x=NaN if unavailable.
    std::function<SaBoneControl(const Timeline&,double,int)> pose;
};
inline constexpr size_t trackCapacity=6;
struct Playback {
    std::array<Track,trackCapacity> tracks;
    std::vector<std::string> skins;
    std::vector<SkinKey> skinKeys;
    std::vector<std::string> soloSlots;
    std::vector<std::string> hiddenSlots;
    std::vector<HiddenKey> hiddenKeys;
    double frame=0; // Host frame length in layer seconds.
    bool physics=true,continuousPhysics=true;
    double warmup=0;
    int warmupCycles=0; // Positive counts replace the held-pose warm-up.
    Curve wind, gravity; // Additive physics forces for Spine 4.2+.
    std::vector<SliderDrive> sliders;
    std::vector<ConstraintDrive> constraints;
    std::vector<IkDrive> iks;
    std::vector<BoneDrive> bones;
    bool repeatSequence=false;
    bool allowMissing=false; // Preserve named gaps when the external asset changes.
    // Sampled on the absolute layer clock, even when the action sequence repeats.
    std::function<SaMotion(const Timeline&,double,double)> motion;
    uint64_t motionRevision=0;
    uint64_t controlRevision=0;
    double sequenceDuration() const;
    static double sequenceTime(double time,double duration);
    double sequenceTime(double time) const { return sequenceTime(time,sequenceDuration()); }
};
struct Marker { double time; int track; std::string name; EventValues values; };

class Timeline {
public:
    Timeline(const Rig& rig,Playback settings);
    int flips(double time) const;
    double nextActionTime(double limit,size_t track=0,int passes=1) const;
    uint64_t markerRevision(double from,double to) const;
    uint64_t revision() const { return revision_; }
    uint64_t baseRevision() const { return baseRevision_; }
    const Playback& settings() const { return settings_; }
    double cycleWarmup() const { return cycleWarmup_; }
    const std::vector<int32_t>& skins() const { return skins_; }
    const std::vector<int32_t>& skinsAt(double time) const;
    const std::vector<int32_t>& hiddenAt(double time) const;
    bool hasDynamicSkins() const { return skinKeys_.size()>1; }
    bool hasHiddenSlots() const;
    bool hasControls() const;
    void constraintsAt(double,std::vector<SaConstraintControl>&,std::vector<CubicPath>&) const;
    void controlsAt(double time,std::vector<SaIkTarget>& iks,std::vector<SaSlider>& sliders,
                    SaForces& forces,std::vector<SaBoneControl>& bones) const;
    void resolve(double time,double previous,std::vector<SaKey>& keys) const;
    std::vector<Marker> markers(double from,double to) const;
private:
    struct Clip {
        double at, duration, mix;
        int action;
        std::vector<Event> events;
        ActionSpan range;
        bool fade;
        double holdFrom=at;
    };
    struct ResolvedSet { double at; std::vector<int32_t> items; };
    struct ResolvedSlider { int32_t index; float duration; size_t source; };
    struct ResolvedIk { int32_t index,target; size_t source; };
    struct ResolvedBone { int32_t index; size_t source; };
    Playback settings_;
    double loopMix_=0,cycleWarmup_=0;
    std::array<std::vector<Clip>,trackCapacity> clips_;
    std::vector<int32_t> skins_;
    std::vector<ResolvedSet> skinKeys_;
    std::vector<int32_t> hidden_;
    std::vector<ResolvedSet> hiddenKeys_;
    std::vector<ResolvedSlider> sliders_;
    std::vector<std::pair<int32_t,size_t>> constraints_;
    std::vector<ResolvedIk> iks_;
    std::vector<ResolvedBone> bones_;
    uint64_t revision_=14695981039346656037ull;
    uint64_t baseRevision_=14695981039346656037ull;
    std::vector<Marker> markersInRange(double from,double to) const;
    double clock(size_t track,const Clip& clip,double time,bool loop) const;
};
}
