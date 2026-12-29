#include "model/picker.h"
#include <algorithm>
#include <cmath>
#include <mutex>

namespace sae::ae {
namespace {
std::mutex previewMutex;
std::weak_ptr<const BonePreview> active;
uint64_t nextPreview=1ull<<63;
}

std::shared_ptr<const BonePreview> BonePreview::begin(const Binding& b,int layer,const std::string& bone,const BoneEdit& change) {
    auto driver=std::find_if(b.boneDrivers.begin(),b.boneDrivers.end(),[&](auto& d) {
        return d.bone==bone && d.layer==change.control;
    });
    if (!change.control || driver==b.boneDrivers.end()) return {};
    auto edit=change;
    edit.slot=driver->slot;
    std::lock_guard lock(previewMutex);
    auto key=b.media.empty()?b.file.u8string():b.media;
    auto held=std::make_shared<const BonePreview>(BonePreview{edit,layer,std::move(key),bone,b.skeleton,nextPreview++});
    active=held;
    return held;
}

std::optional<BonePreview> BonePreview::current(const Binding& b,double time,double open,double close) {
    if (b.boneDrivers.empty()) return {};
    std::lock_guard lock(previewMutex);
    auto held=active.lock();
    auto key=b.media.empty()?b.file.u8string():b.media;
    if (!held || held->media!=key || held->skeleton!=b.skeleton || (b.owner && held->layer!=b.owner)) return {};
    double offset=time-held->change.time;
    if (std::abs(offset)>1e-5 && (offset<std::min(open,close)-1e-5 || offset>std::max(open,close)+1e-5)) return {};
    // The expression slot survives Ctrl+D. Its AE layer reference may have
    // been remapped independently of the serialized driver ID.
    if (std::none_of(b.boneDrivers.begin(),b.boneDrivers.end(),[&](auto& d) {
        return d.bone==held->bone && d.slot==held->change.slot;
    })) return {};
    return *held;
}

namespace {
constexpr float circle=6.28318530718f;
}

void BoneEdit::rotateTo(Vec2 target,bool snap) {
    float previous=angle();
    to=target;
    turns=0;
    float raw=angle();
    float rotation=raw+circle*std::round((previous-raw)/circle);
    if (snap) {
        rotation=std::round(rotation*24/circle)*(circle/24);
        float c=std::cos(rotation),s=std::sin(rotation);
        to={c*from.x-s*from.y,s*from.x+c*from.y};
    }
    turns=int(std::round((rotation-angle())/circle));
}

float BoneEdit::angle() const {
    return turns*circle+std::atan2(from.x*to.y-from.y*to.x,from.x*to.x+from.y*to.y);
}
float BoneEdit::ratio() const {
    return std::max(.01f,std::hypot(to.x,to.y)/std::hypot(from.x,from.y));
}
Vec2 BoneEdit::scaleFactors() const {
    float k=ratio();
    return {grip==Grip::scaleY?1.f:k,grip==Grip::scaleX?1.f:k};
}
BoneStyle BoneStyle::resolve(float refPx,float dpi,bool emphasize) {
    dpi=std::max(1.f,dpi);
    float s=std::clamp(refPx/60.f,.15f*dpi,dpi);
    float lineBase=emphasize?1.8f:1.3f,lineMin=emphasize?1.f:.75f;
    float tickBase=emphasize?2.2f:1.7f,tickMin=emphasize?1.f:.8f;
    return {s,dpi,std::clamp(.55f*s,.35f,.55f*dpi),
            std::clamp(lineBase*s,lineMin,lineBase*dpi),
            std::clamp(tickBase*s,tickMin,tickBase*dpi)};
}
float BoneStyle::jointRadius(float length,bool zero) const {
    if (zero) return std::clamp(3.f*scale,.75f,3.f*dpi);
    return std::clamp(std::min(4.2f*scale,length*.14f),.75f,4.2f*dpi);
}
float BoneStyle::jointBorder(float radius) const {
    return std::clamp(radius*.15f,.35f,.65f*dpi);
}
float BoneStyle::jointHole(float radius) const {
    return radius>=1.5f?std::min(radius*.69f,radius-.85f):0.f;
}
float BoneStyle::pointRadius() const {
    return std::clamp(5.f*scale,2.f,5.f*dpi);
}
void BoneStyle::zeroTicks(float radius,float& inner,float& outer) const {
    inner=std::max(radius+jointBorder(radius)+.8f*scale,5.5f*scale);
    outer=inner+std::max(1.8f,6.f*scale);
}
std::optional<std::array<Vec2,5>> BoneStyle::body(float length,float radius,bool hollow) const {
    if (length<=radius*2.f) return {};
    // Local X follows the bone. Flare out from the ring before tapering to the tip.
    float neck=.93f*radius;
    float shoulder=std::min(length*.55f,std::clamp(length*.048f,1.85f*radius,6.f*radius));
    float width=std::min(1.12f*radius,length*.18f);
    if (hollow) width-=std::min(lineWidth*.5f,width*.4f);
    float base=width*.36f;
    return std::array<Vec2,5>{{{neck,base},{shoulder,width},{length,0},{shoulder,-width},{neck,-base}}};
}
bool Gizmo::quadrant(float x,float y,float& u,float& v) const {
    float det=xAxis.x*yAxis.y-xAxis.y*yAxis.x;
    if (std::abs(det)<1e-4f) return false;
    u=(x*yAxis.y-y*yAxis.x)/det;
    v=(xAxis.x*y-xAxis.y*x)/det;
    return u>0 && v>0;
}
void Gizmo::arcSpan(float& startDeg,float& sweepDeg) const {
    constexpr float toDeg=360/circle;
    float ax=std::atan2(xAxis.y,xAxis.x)*toDeg;
    float ay=std::atan2(yAxis.y,yAxis.x)*toDeg;
    float diff=std::remainder(ay-ax,360.f);
    startDeg=diff>=0?ax:ay;
    if (startDeg<0) startDeg+=360;
    sweepDeg=std::abs(diff);
}
Grip Gizmo::hit(Vec2 p) const {
    if (!control) return Grip::none;
    float x=(p.x-pivot.x)/unit,y=(p.y-pivot.y)/unit;
    float r=std::hypot(x,y);
    if (r<=8.f) return Grip::scale;
    Grip box=Grip::none;
    float bestBox=1e9f;
    for (auto part:{Grip::scaleX,Grip::scaleY}) {
        auto d=direction(part);
        float along=x*d.x+y*d.y,across=std::abs(x*d.y-y*d.x);
        if (std::abs(along-scaleDistance)<=7.5f && across<=8.f) {
            float dist=std::hypot(along-scaleDistance,across);
            if (dist<bestBox) { bestBox=dist; box=part; }
        }
    }
    if (box!=Grip::none) return box;
    Grip arrow=Grip::none;
    float bestArrow=1e9f;
    for (auto part:{Grip::moveX,Grip::moveY}) {
        auto d=direction(part);
        float along=x*d.x+y*d.y,across=std::abs(x*d.y-y*d.x);
        bool onTip=along>=scaleDistance+7.5f && along<=axis+9.f && across<=9.5f;
        bool onShaft=along>=8.f && along<=scaleDistance+7.5f && across<=5.f;
        if ((onTip || onShaft) && across<bestArrow) { bestArrow=across; arrow=part; }
    }
    if (arrow!=Grip::none) return arrow;
    float u=0,v=0;
    if (quadrant(x,y,u,v)) {
        if (std::abs(r-radius)<=7.f) return Grip::rotate;
        if (u<=plane+5.f && v<=plane+5.f) return Grip::move;
    }
    return Grip::none;
}
Vec2 Gizmo::constrain(Grip part,Vec2 start,Vec2 p) const {
    if (part!=Grip::moveX && part!=Grip::moveY) return p;
    auto d=direction(part);
    float delta=(p.x-start.x)*d.x+(p.y-start.y)*d.y;
    return {start.x+delta*d.x,start.y+delta*d.y};
}
Vec2 Gizmo::scalePoint(Grip part,float factor) const {
    if (part==Grip::scale) return pivot;
    auto d=direction(part);
    float dist=scaleDistance*unit*factor;
    return {pivot.x+d.x*dist,pivot.y+d.y*dist};
}
float Gizmo::scale(Vec2 start,Vec2 p,bool snap,Grip part) const {
    float delta=0;
    if (part==Grip::scale) delta=((p.x-start.x)-(p.y-start.y))*.70710678f;
    else {
        auto d=direction(part);
        delta=(p.x-start.x)*d.x+(p.y-start.y)*d.y;
    }
    float factor=1+delta/(scaleDistance*unit);
    return std::max(.01f,snap?std::round(factor*10)/10:factor);
}
Gizmo Picker::gizmo(const std::vector<Target>& selection,bool local) const {
    if (selection.size()!=1 || !selection.front().slot.empty()) return {};
    for (auto& h:handles) if (h.control && h.target==selection.front()) {
        Gizmo tool{h.start,h.control};
        tool.local=local;
        auto unit=[&](Vec2 tip,Vec2 fallback) {
            float dx=tip.x-h.start.x,dy=tip.y-h.start.y,len=std::hypot(dx,dy);
            return len>1e-5f?Vec2{dx/len,dy/len}:fallback;
        };
        // AE scale is local. Only the translation arrows switch to world axes.
        tool.scaleX=unit(h.axis,tool.xAxis);
        Vec2 ortho{tool.scaleX.y,-tool.scaleX.x};
        tool.scaleY=unit(h.axisY,ortho);
        if (std::abs(tool.scaleX.x*tool.scaleY.y-tool.scaleX.y*tool.scaleY.x)<.2f) tool.scaleY=ortho;
        if (local) { tool.xAxis=tool.scaleX;tool.yAxis=tool.scaleY; }
        return tool;
    }
    return {};
}
std::vector<int> Picker::hits(Vec2 mouse) const {
    std::vector<std::pair<float,int>> near;
    for (size_t i=0;i<handles.size();++i) {
        auto& h=handles[i];
        float x=mouse.x-h.start.x,y=mouse.y-h.start.y;
        float dx=h.end.x-h.start.x,dy=h.end.y-h.start.y;
        float len=dx*dx+dy*dy;
        float t=len?std::clamp((x*dx+y*dy)/len,0.f,1.f):0;
        float distance=std::hypot(x-t*dx,y-t*dy);
        if (distance<=7*dpi) near.emplace_back(distance,int(i));
    }
    std::sort(near.begin(),near.end());
    std::vector<int> result;
    for (auto& hit:near) result.push_back(hit.second);
    return result;
}
int Picker::cycle(Vec2 mouse) {
    auto list=hits(mouse);
    if (!list.empty() && overlap==list && std::hypot(mouse.x-previous.x,mouse.y-previous.y)<=3*dpi)
        index=(index+1)%list.size();
    else index=0;
    previous=mouse;
    overlap=std::move(list);
    return overlap.empty()?-1:overlap[index];
}
static bool contains(Vec2 a,Vec2 b,Vec2 p) {
    return p.x>=std::min(a.x,b.x) && p.x<=std::max(a.x,b.x) &&
           p.y>=std::min(a.y,b.y) && p.y<=std::max(a.y,b.y);
}

void Picker::beginBox(Vec2 origin,bool toggle,const std::vector<Target>& selection) {
    dragging=true;
    toggleBox=toggle;
    hover=-1;
    start=end=origin;
    initiallySelected.clear();
    if (toggle) for (auto& h:handles)
        initiallySelected.push_back(std::find(selection.begin(),selection.end(),h.target)!=selection.end());
}

bool Picker::boxSelected(size_t index) const {
    return contains(start,end,handles[index].start)!=(toggleBox && initiallySelected[index]);
}

std::vector<Target> Picker::inside(Vec2 a,Vec2 b) const {
    std::vector<Target> targets;
    for (auto& h:handles) if (contains(a,b,h.start)) targets.push_back(h.target);
    return targets;
}
}
