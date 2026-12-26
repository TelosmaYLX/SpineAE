#pragma once
#include <windows.h>

namespace sae::ae::panel {
constexpr COLORREF gray(int v) { return RGB(v,v,v); }
constexpr COLORREF timelineBar=gray(37),white=gray(255),green=RGB(84,194,132),
                   amber=RGB(255,208,128),orange=RGB(252,122,75),purple=RGB(162,100,204),blue=RGB(79,163,245);
inline void fill(HDC dc,RECT r,COLORREF color) {
    SetDCBrushColor(dc,color);
    FillRect(dc,&r,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
inline void surface(HDC dc,RECT r,COLORREF bg,COLORREF border,int radius) {
    SetDCBrushColor(dc,bg);SetDCPenColor(dc,border);
    auto prev=SelectObject(dc,GetStockObject(DC_BRUSH));
    auto pen=SelectObject(dc,GetStockObject(DC_PEN));
    RoundRect(dc,r.left,r.top,r.right,r.bottom,radius,radius);
    SelectObject(dc,pen);SelectObject(dc,prev);
}
}
