#pragma once
#include "model/binding.h"
#include <memory>
#include <optional>
#include <functional>

namespace sae::ae {
struct Handle {
    Target target;
    Vec2 start,end;
    int control=0;
    uint32_t rgba=0;
    enum Shape { solid, hollow, zero } shape=solid;
    Vec2 axis{},axisY{}; // Points on the posed bone axes, projected with the pivot.
    bool hoverHighlight(bool selected) const { return !selected || !target.slot.empty(); }
};

enum class Grip { none, move, moveX, moveY, rotate, scale, scaleX, scaleY };
inline bool scaling(Grip part) { return part==Grip::scale || part==Grip::scaleX || part==Grip::scaleY; }
struct BoneEdit {
    Grip grip=Grip::none;
    int control=0;
    double time=0;
    Vec2 from{},to{}; // Layer vectors for move/rotate, relative lengths for scale.
    int turns=0;
    int slot=-1;
    void rotateTo(Vec2 target,bool snap);
    float angle() const;
    float ratio() const;
    Vec2 scaleFactors() const;
};

// The viewer owns the current drag. Render threads take a value snapshot per frame.
struct BonePreview {
    BoneEdit change;
    int layer;
    std::string media,bone,skeleton;
    uint64_t revision;
    static std::shared_ptr<const BonePreview> begin(const Binding&,int layer,const std::string& bone,const BoneEdit&);
    static std::optional<BonePreview> current(const Binding&,double time,double open=0,double close=0);
};

struct BoneStyle {
    float scale=1,dpi=1,border=.85f,lineWidth=1.3f,tickWidth=1.7f;
    static BoneStyle resolve(float refPx,float dpi=1,bool emphasize=false);
    float jointRadius(float length,bool zero) const;
    float jointBorder(float radius) const;
    float jointHole(float radius) const;
    float pointRadius() const;
    void zeroTicks(float radius,float& inner,float& outer) const;
    std::optional<std::array<Vec2,5>> body(float length,float radius,bool hollow) const;
};

struct Gizmo {
    static constexpr float axis=62,scaleDistance=42,radius=30,plane=13;
    static Grip operation(Grip part) { return part==Grip::moveX || part==Grip::moveY?Grip::move:part; }
    Vec2 pivot{};
    int control=0;
    float unit=1;
    bool local=false;
    Vec2 xAxis{1,0},yAxis{0,-1};
    Vec2 scaleX{1,0},scaleY{0,-1};
    Vec2 direction(Grip part) const {
        if (part==Grip::scaleX) return scaleX;
        if (part==Grip::scaleY) return scaleY;
        return part==Grip::moveX?xAxis:yAxis;
    }
    bool quadrant(float x,float y,float& u,float& v) const;
    void arcSpan(float& startDeg,float& sweepDeg) const;
    Grip hit(Vec2 p) const;
    Vec2 constrain(Grip part,Vec2 start,Vec2 p) const;
    float scale(Vec2 start,Vec2 p,bool snap,Grip part=Grip::scale) const;
    Vec2 scalePoint(Grip part=Grip::scale,float factor=1) const;
};

// Coordinates here are viewer pixels, including the user's pan and zoom.
struct Picker {
    float dpi=1;
    std::vector<Handle> handles;
    Gizmo gizmo(const std::vector<Target>& selection,bool local=false) const;
    std::vector<int> hits(Vec2 mouse) const;
    void beginBox(Vec2 origin,bool toggle,const std::vector<Target>& selection);
    bool boxSelected(size_t index) const;
    std::vector<Target> inside(Vec2 a,Vec2 b) const;
    int cycle(Vec2 mouse);
    int hover=-1;
    bool dragging=false,toggleBox=false;
    Vec2 start{},end{};
private:
    std::vector<bool> initiallySelected;
    Vec2 previous{};
    std::vector<int> overlap;
    size_t index=0;
};

struct GuideHover {
    Target pin;
    std::string slot;
    std::vector<Target> bones;
    bool empty() const { return pin.name.empty() && slot.empty() && bones.empty(); }
    bool operator==(const GuideHover& other) const { return pin==other.pin && slot==other.slot && bones==other.bones; }
};

// Borrowed only during a host UI event.
struct PickPanel {
    bool localAxes=true;
    std::function<bool(const BoneEdit&)> canEditBone;
    virtual int selectedControl() const=0;
    virtual bool constraintPage() const=0;
    virtual bool slotPage() const=0;
    virtual void pickSlot(const std::string& name,bool toggle)=0;
    virtual GuideHover hoveredGuide() const=0;
    virtual const std::vector<Target>& pickedTargets() const=0;
    virtual const std::vector<std::string>& pickedSlots() const=0;
    virtual void picked(std::vector<Target> targets,bool toggle)=0;
    virtual std::shared_ptr<const BonePreview> previewBone(const BoneEdit& change)=0;
    virtual void editBone(const BoneEdit& change)=0;
protected:
    ~PickPanel()=default;
};
}
