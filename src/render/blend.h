#pragma once
// Included by pixel.h on all backends. All inputs and outputs are PMA.
// Special modes work on straight RGB as in the upstream render/blend.inc shader.
SAE_INLINE float low(Color c) { return fminf(c.r,fminf(c.g,c.b)); }
SAE_INLINE float high(Color c) { return fmaxf(c.r,fmaxf(c.g,c.b)); }
SAE_INLINE float luma(Color c) { return .30f*c.r+.59f*c.g+.11f*c.b; }
SAE_INLINE Color setLuma(Color c,float y) {
    float delta=y-luma(c);
    c.r+=delta; c.g+=delta; c.b+=delta;
    float lo=low(c),hi=high(c);
    Color gray={y,y,y,0};
    if (lo<0) c=lerp(gray,c,y/(y-lo));
    if (hi>1) c=lerp(gray,c,(1-y)/(hi-y));
    return c;
}
SAE_INLINE Color setChroma(Color c,Color reference) {
    float lo=low(c),range=high(c)-lo;
    float factor=range>0?(high(reference)-low(reference))/range:0;
    return rgba((c.r-lo)*factor,(c.g-lo)*factor,(c.b-lo)*factor,0);
}
SAE_INLINE float burn(float d,float s) { return saturate(1-(1-d)/fmaxf(s,.0001f)); }
SAE_INLINE float dodge(float d,float s) { return saturate(d/fmaxf(1-s,.0001f)); }
SAE_INLINE float hardLight(float d,float s) { return s<.5f?2*d*s:1-2*(1-d)*(1-s); }

SAE_INLINE float channel(float d,float s,int mode,float amount) {
    float shift=(2*s-1)*amount;
    switch (mode) {
    case SA_COLOR_BURN: return burn(d,1-(1-s)*amount);
    case SA_COLOR_DODGE: return dodge(d,s*amount);
    case SA_OVERLAY: return hardLight(s,d);
    case SA_SOFT_LIGHT: return d+(2*s-1)*(s<.5f?d*(1-d):sqrtf(fmaxf(0.f,d))-d);
    case SA_HARD_LIGHT: return hardLight(d,s);
    case SA_VIVID_LIGHT: return shift<0?burn(d,1+shift):dodge(d,shift);
    case SA_LINEAR_LIGHT: return saturate(d+shift);
    case SA_PIN_LIGHT: return shift<0?fminf(d,1+shift):fmaxf(d,shift);
    case SA_HARD_MIX: return amount<1?saturate((d-amount*(1-s))/(1-amount)):(float)(d+s>=1-.5f/255);
    case SA_DIFFERENCE: return fabsf(d-s*amount);
    case SA_DIVIDE: {
        float divisor=1-(1-s)*amount;
        return divisor<.0001f?1:saturate(d/divisor);
    }
    default: return d;
    }
}
SAE_INLINE Color straightBlend(Color d,Color s,int mode,float amount) {
    switch (mode) {
    case SA_DARKER_COLOR: return s.r+s.g+s.b<d.r+d.g+d.b?s:d;
    case SA_LIGHTER_COLOR: return s.r+s.g+s.b<d.r+d.g+d.b?d:s;
    case SA_HUE: return setLuma(setChroma(s,d),luma(d));
    case SA_SATURATION: return setLuma(setChroma(d,s),luma(d));
    case SA_COLOR: return setLuma(s,luma(d));
    case SA_LUMINOSITY: return setLuma(d,luma(s));
    default: return rgba(channel(d.r,s.r,mode,amount),channel(d.g,s.g,mode,amount),
                     channel(d.b,s.b,mode,amount),0);
    }
}

#ifdef __CUDACC__
#define SAE_BLEND_FN __device__ __noinline__
#else
#define SAE_BLEND_FN SAE_INLINE
#endif
SAE_BLEND_FN Color backdrop(Color dst,Color src,int mode,float amount,bool spill) {
    // Additive RGB may exceed alpha. Count it as coverage when unpremultiplying.
    float sa=fmaxf(high(src),src.a),da=fmaxf(high(dst),dst.a);
    if (sa<=0) return dst;
    if (da<=0) {
        if (spill) return rgba(src.r,src.g,src.b,sa);
        return dst;
    }
    Color rgb=straightBlend(scale(dst,1/da),scale(src,1/sa),mode,amount);
    Color out=plus(scale(dst,1-sa),scale(rgb,sa*da));
    if (spill) out=plus(out,scale(src,1-da));
    out.a=spill?sa+dst.a*(1-sa):dst.a;
    return out;
}

SAE_INLINE float simple(float d,float s,float alpha,int mode) {
    switch (mode) {
    case SA_MULTIPLY2: return d*(2*s+1-alpha);
    case SA_DARKEN: return fminf(d,s+1-alpha);
    case SA_LIGHTEN: return fmaxf(d,s);
    case SA_SUBTRACT: return d-s;
    case SA_EXCLUSION: return d+s-2*d*s;
    case SA_LINEAR_BURN: return d+s-alpha;
    default: return d;
    }
}

SAE_INLINE Color blend(Color dst,Color src,int flags,float amount SAE_DEFAULT(1)) {
    int mode=flags&SA_MODE_MASK;
    if (mode==SA_HIDDEN) return dst;
    if (mode>=SA_DARKER_COLOR) return backdrop(dst,src,mode,amount,(flags&SA_SPILL)!=0);
    float inv=1-src.a;
    bool keep=(flags&SA_KEEP_ALPHA)!=0;
    float a=keep?dst.a:src.a+dst.a*inv;
    Color out;
    switch (mode) {
    case SA_NORMAL:
        return rgba(src.r+dst.r*inv,src.g+dst.g*inv,src.b+dst.b*inv,a);
    case SA_ADDITIVE: {
        if (!keep) return rgba(src.r+dst.r,src.g+dst.g,src.b+dst.b,saturate(src.a+dst.a));
        float pass=1-src.a*(1-amount);
        out=rgba(src.r+dst.r*pass,src.g+dst.g*pass,src.b+dst.b*pass,1-(1-dst.a)*pass);
        break;
    }
    case SA_MULTIPLY:
        out=rgba(dst.r*(src.r+inv),dst.g*(src.g+inv),dst.b*(src.b+inv),a);
        break;
    case SA_SCREEN:
        out=rgba(src.r+dst.r*(1-src.r),src.g+dst.g*(1-src.g),src.b+dst.b*(1-src.b),a);
        break;
    default:
        out=rgba(simple(dst.r,src.r,src.a,mode),simple(dst.g,src.g,src.a,mode),
             simple(dst.b,src.b,src.a,mode),a);
    }
    if (keep) { out.r=saturate(out.r); out.g=saturate(out.g); out.b=saturate(out.b); }
    return out;
}
#undef SAE_BLEND_FN
