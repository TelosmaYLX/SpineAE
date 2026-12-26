#include "model/params.h"
#include "model/picker.h"
#include <cmath>
#include <limits>
#include <optional>

namespace sae::ae {
namespace {
Vector3 operator+(Vector3 a,Vector3 b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
Vector3 operator-(Vector3 a,Vector3 b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
Vector3 operator*(Vector3 a,double s) { return {a.x*s,a.y*s,a.z*s}; }
double dot(Vector3 a,Vector3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; }

struct Space {
    Vector3 center,x,y;
    Vec2 pivot;
    bool mirrored;
};

// The point that AE places at the layer anchor plus X/Y is also the
// rotation pivot. Convert that point to Spine coordinates just once.
Space space(Reader& reader,const Timeline& timeline,Bounds reference,double at) {
    int h=reader.layerHeight();
    auto p=reader.placement(at,0,h,timeline);
    p.y-=h*.5f;
    auto m=p.matrix(reference);
    auto u=reader.world(WorldX,at),v=reader.world(WorldY,at);
    return {reader.world(WorldCenter,at)+u*p.x+v*p.y,
            u*m.a+v*m.c,u*m.b+v*m.d,p.pivot(reference),p.flipX!=p.flipY};
}

SaMotion delta(const Space& before,const Space& now,double move,double turn) {
    // Project world displacement onto the current skeleton plane. The two
    // axes may be non-orthogonal under a non-uniformly scaled parent.
    double xx=dot(now.x,now.x),xy=dot(now.x,now.y),yy=dot(now.y,now.y);
    double det=xx*yy-xy*xy;
    if (!(det>1e-12*xx*yy) || xx<1e-12 || yy<1e-12) return {};
    auto x=(now.x*yy-now.y*xy)*(1/det);
    auto y=(now.y*xx-now.x*xy)*(1/det);
    auto travel=now.center-before.center;
    double angle=0;
    if (turn && before.mirrored==now.mirrored) {
        double a=dot(x,before.x),b=dot(x,before.y),c=dot(y,before.x),d=dot(y,before.y);
        if (a*d>b*c) angle=std::atan2(b-c,a+d)*57.29577951308232;
    }
    return {float(dot(x,travel)*move),float(dot(y,travel)*move),float(angle*turn),now.pivot.x,now.pivot.y};
}
}

void Reader::enableMotion(Playback& p,Bounds reference,uint64_t revision) {
    if (!p.physics) return;
    auto off=[](const Curve& c){return c.keys().size()==1 && c.keys().front().value==0;};
    auto enabled=curve(MotionEnabled);
    if (off(enabled)) return;
    auto move=curve(MoveInfluence,.01),turn=curve(TurnInfluence,.01);
    if (off(move) && off(turn)) return;
    p.motionRevision=revision;
    // Reader and its checkouts only live for this render or bake. No AE
    // objects or expression values are retained in the runtime's snapshots.
    p.motion=[this,reference,enabled=std::move(enabled),move=std::move(move),turn=std::move(turn),
              last=std::optional<Space>{},stamp=0.]
            (const Timeline& timeline,double previous,double at) mutable {
        if (!enabled.value(at)) return SaMotion{};
        auto before=last && stamp==previous?*last:space(*this,timeline,reference,previous);
        last=space(*this,timeline,reference,at);
        stamp=at;
        return delta(before,*last,move.value(at),turn.value(at));
    };
}

void Reader::enableControls(Playback& p,const Binding& binding,Bounds reference,uint64_t revision,const BoneEdit* preview) {
    if (binding.ikDrivers.empty() && binding.boneDrivers.empty()) return;
    p.controlRevision=revision;
    auto validWorld=[](const Vector3& v) {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && v.z>-900000.;
    };
    for (auto& driver:binding.ikDrivers) {
        if (driver.slot<0 || size_t(driver.slot)>=driverSlots) continue;
        Param posParam=ikPosParam(size_t(driver.slot));
        Param mixParam=ikMixParam(size_t(driver.slot));
        Param modeParam=ikModeParam(size_t(driver.slot));
        p.iks.push_back({driver.constraint,curve(mixParam,.01),curve(modeParam),
            [this,reference,posParam,driver,validWorld](const Timeline& timeline,double at,int mode)->std::pair<float,float> {
                auto nan=std::numeric_limits<float>::quiet_NaN();
                auto target=world(posParam,at);
                if (!validWorld(target)) return {nan,nan};
                auto s=space(*this,timeline,reference,at);
                double xx=dot(s.x,s.x),xy=dot(s.x,s.y),yy=dot(s.y,s.y);
                double det=xx*yy-xy*xy;
                if (!(det>1e-12*xx*yy) || xx<1e-12 || yy<1e-12) return {nan,nan};
                auto invX=(s.x*yy-s.y*xy)*(1/det);
                auto invY=(s.y*xx-s.x*xy)*(1/det);
                auto travel=target-s.center;
                float wx=float(s.pivot.x+dot(invX,travel));
                float wy=float(s.pivot.y+dot(invY,travel));
                if (mode==SA_BONE_ADDITIVE) {
                    float dx=wx-driver.refX,dy=wy-driver.refY;
                    // A neutral null must not alter the animation or trigger an extra constraint pass.
                    if (std::abs(dx)<1e-4f && std::abs(dy)<1e-4f) return {nan,nan};
                    return {dx,dy};
                }
                return {wx,wy};
            }});
    }
    for (auto& driver:binding.boneDrivers) {
        if (driver.slot<0 || size_t(driver.slot)>=boneDriverSlots) continue;
        Param mixParam=boneMixParam(size_t(driver.slot));
        Param modeParam=boneModeParam(size_t(driver.slot));
        Param posParam=bonePosParam(size_t(driver.slot));
        Param xParam=boneXParam(size_t(driver.slot));
        Param yParam=boneYParam(size_t(driver.slot));
        auto edit=preview && preview->slot==driver.slot?*preview:BoneEdit{};
        p.bones.push_back({driver.bone,curve(mixParam,.01),curve(modeParam),
            [this,reference,posParam,xParam,yParam,driver,validWorld,edit]
            (const Timeline& timeline,double at,int mode)->SaBoneControl {
                SaBoneControl nan{};
                nan.x=std::numeric_limits<float>::quiet_NaN();
                auto pos=world(posParam,at),vx=world(xParam,at),vy=world(yParam,at);
                if (!validWorld(pos) || !validWorld(vx) || !validWorld(vy)) return nan;
                auto s=space(*this,timeline,reference,at);
                double xx=dot(s.x,s.x),xy=dot(s.x,s.y),yy=dot(s.y,s.y);
                double det=xx*yy-xy*xy;
                if (!(det>1e-12*xx*yy) || xx<1e-12 || yy<1e-12) return nan;
                auto invX=(s.x*yy-s.y*xy)*(1/det);
                auto invY=(s.y*xx-s.x*xy)*(1/det);
                auto travel=pos-s.center;
                float wx=float(s.pivot.x+dot(invX,travel));
                float wy=float(s.pivot.y+dot(invY,travel));
                float wa=float(dot(invX,vx)),wc=float(dot(invY,vx));
                float wb=float(dot(invX,vy)),wd=float(dot(invY,vy));
                // Apply the temporary null transform before either control mode mixes it.
                if (edit.grip==Grip::move) {
                    auto m=placement(at,0,0,timeline).matrix(reference);
                    float dx=edit.to.x-edit.from.x,dy=edit.to.y-edit.from.y;
                    auto divisor=m.a*m.d-m.b*m.c;
                    wx+=float((dx*m.d-dy*m.b)/divisor);
                    wy+=float((dy*m.a-dx*m.c)/divisor);
                } else if (edit.grip==Grip::rotate) {
                    float angle=s.mirrored?edit.angle():-edit.angle();
                    float c=std::cos(angle),sn=std::sin(angle);
                    auto rotate=[&](float& x,float& y) {
                        float old=x;
                        x=c*x-sn*y;
                        y=sn*old+c*y;
                    };
                    rotate(wa,wc);
                    rotate(wb,wd);
                } else if (scaling(edit.grip)) {
                    auto k=edit.scaleFactors();
                    wa*=k.x;wc*=k.x;
                    wb*=k.y;wd*=k.y;
                }
                if (mode==SA_BONE_ADDITIVE) {
                    float dx=wx-driver.refX,dy=wy-driver.refY;
                    float sx0=std::hypot(driver.refA,driver.refC);
                    float sy0=sx0>1e-6f?(driver.refA*driver.refD-driver.refB*driver.refC)/sx0:std::hypot(driver.refB,driver.refD);
                    float sx1=std::hypot(wa,wc);
                    float sy1=sx1>1e-6f?(wa*wd-wb*wc)/sx1:std::hypot(wb,wd);
                    float drot=(sx0>1e-6f && sx1>1e-6f)
                        ?float(std::remainder((std::atan2(wc,wa)-std::atan2(driver.refC,driver.refA))*57.29577951308232,360.))
                        :0.f;
                    float mulX=std::fabs(sx0)>1e-6f?sx1/sx0:1.f;
                    float mulY=std::fabs(sy0)>1e-6f?sy1/sy0:1.f;
                    // A neutral null must not trigger an extra Spine constraint pass.
                    // Allow for the float round trip through AE world coordinates.
                    if (std::abs(dx)<1e-4f && std::abs(dy)<1e-4f && std::abs(drot)<1e-4f &&
                        std::abs(mulX-1)<1e-5f && std::abs(mulY-1)<1e-5f) return nan;
                    return {0,SA_BONE_ADDITIVE,dx,dy,drot,mulX,mulY,0.f,0.f};
                }
                return {0,mode,wx,wy,wa,wb,wc,wd,0.f};
            }});
    }
}
}
