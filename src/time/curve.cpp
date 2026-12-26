#include "sae/language.h"
#include "sae/time.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace sae {
namespace {
struct Cubic {
    double c[4];
    Cubic(double a,double b,double d,double e) :
        c{a,3*(b-a),3*(d-2*b+a),e-3*d+3*b-a} {}
    double at(double t) const { return ((c[3]*t+c[2])*t+c[1])*t+c[0]; }
    double inverse(double value) const {
        double low=0,high=1;
        for (int i=0;i<48;++i) {
            double mid=(low+high)*0.5;
            if (at(mid)<value) low=mid; else high=mid;
        }
        return (low+high)*0.5;
    }
    // Integral of y(u) * x'(u). Both curves are cubic, so the antiderivative is exact.
    double area(const Cubic& x,double u) const {
        double coeff[6]={};
        for (int i=0;i<4;++i)
            for (int j=1;j<4;++j)
                coeff[i+j-1]+=c[i]*j*x.c[j]/(i+j);
        double result=0;
        for (int i=5;i>=0;--i) result=(result+coeff[i])*u;
        return result;
    }
};

double segment(const Key& a,const Key& b,double dx,bool integrate) {
    double dt=b.at-a.at;
    if (a.interpolation==Interpolation::hold) return integrate?a.value*dx:a.value;
    if (a.interpolation==Interpolation::linear) {
        double dy=(b.value-a.value)*dx/dt;
        return integrate?dx*(a.value+0.5*dy):a.value+dy;
    }
    Cubic x(0,a.outTime,dt-b.inTime,dt);
    Cubic y(a.value,a.value+a.outValue,b.value-b.inValue,b.value);
    double u=dx>=dt?1:dx<=0?0:x.inverse(dx);
    return integrate?y.area(x,u):y.at(u);
}
}

Curve::Curve(double value) : keys_{{0,value}},prefix_{0} {}

Curve::Curve(std::vector<Key> keys) : keys_(std::move(keys)),prefix_(keys_.size()) {
    if (keys_.empty()) throw std::invalid_argument(sae::tr("曲线为空","Empty curve"));
    for (size_t i=0;i<keys_.size();++i) {
        auto& b=keys_[i];
        if (!std::isfinite(b.at) || !std::isfinite(b.value)) throw std::invalid_argument(sae::tr("曲线数值无效","Invalid curve value"));
        if (!i) continue;
        auto& a=keys_[i-1];
        if (!(b.at>a.at)) throw std::invalid_argument(sae::tr("关键帧时间必须递增","Key times must increase"));
        double dt=b.at-a.at;
        if (a.interpolation==Interpolation::bezier &&
            (a.outTime<0 || b.inTime<0 || a.outTime>dt || b.inTime>dt))
            throw std::invalid_argument(sae::tr("缓动手柄越界","Easing handle out of range"));
        prefix_[i]=prefix_[i-1]+segment(a,b,dt,true);
    }
}

double Curve::evaluate(double time,bool integrate) const {
    auto it=std::upper_bound(keys_.begin(),keys_.end(),time,[](double t,const Key& k){return t<k.at;});
    if (it==keys_.begin()) return keys_.front().value*(integrate?time-keys_.front().at:1);
    auto& a=it[-1];
    size_t index=size_t(it-keys_.begin()-1);
    if (it==keys_.end()) return integrate?prefix_[index]+(time-a.at)*a.value:a.value;
    return (integrate?prefix_[index]:0)+segment(a,*it,time-a.at,integrate);
}
double Curve::value(double time) const { return evaluate(time,false); }
double Curve::integral(double from,double to) const { return evaluate(to,true)-evaluate(from,true); }
}
