#include "panel/view.h"
#include <objidl.h>
#include <cstring>
#include <gdiplus.h>

namespace sae::ae::panel {
void View::clearSymbols() const {
    for (auto& item:symbols) DeleteObject(item.second);
    symbols.clear();
    if (symbolDC) DeleteDC(symbolDC);
    symbolDC=nullptr;
}
// Coordinates relative to the centre of the Figma symbols, in DIPs.
static void drawSymbol(Gdiplus::Graphics& g,int half,int dpi,Icon id,COLORREF tint) {
    using namespace Gdiplus;
    g.Clear(Color(0,0,0,0));
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.TranslateTransform(float(half),float(half));
    g.ScaleTransform(dpi/96.f,dpi/96.f);
    Color color(GetRValue(tint),GetGValue(tint),GetBValue(tint));
    Pen pen(color,id==Icon::tree || id==Icon::check?1.4f:1.1f);
    pen.SetLineJoin(LineJoinRound);
    pen.SetLineCap(LineCapSquare,LineCapSquare,DashCapFlat);
    SolidBrush brush(color);
    auto line=[&](std::initializer_list<PointF> p){g.DrawLines(&pen,p.begin(),int(p.size()));};
    auto shape=[&](std::initializer_list<PointF> p,bool filled=false) {
        if (filled) g.FillPolygon(&brush,p.begin(),int(p.size()));
        else g.DrawPolygon(&pen,p.begin(),int(p.size()));
    };
    // The header uses a common 11 DIP span plus the rounded toolbar stroke.
    constexpr float extent=5.5f;
    auto toolbarPen=[&] {
        pen.SetWidth(1.45f);
        pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
    };
    switch (id) {
    case Icon::axes: {
        g.TranslateTransform(-4.f,4.f);
        pen.SetWidth(1.6f);
        auto axis=[&](Color c) {
            pen.SetColor(c);
            g.DrawLine(&pen,0.f,0.f,7.5f,0.f);
            SolidBrush head(c);
            PointF tip[]={{7,-2.6f},{11.5f,0},{7,2.6f}};
            g.FillPolygon(&head,tip,3);
        };
        axis(Color(255,105,92));
        g.RotateTransform(-90.f);
        axis(Color(105,226,128));
        g.FillEllipse(&brush,-1.7f,-1.7f,3.4f,3.4f);
        break;
    }
    case Icon::lock:case Icon::unlock: {
        toolbarPen();
        g.DrawRectangle(&pen,-4.5f,-.5f,9.f,6.5f);
        float shoulder=id==Icon::unlock?-3.7f:-3.f;
        g.DrawLine(&pen,-2.8f,-.5f,-2.8f,shoulder);
        g.DrawArc(&pen,-2.8f,-6.f,5.6f,2*(6.f+shoulder),180.f,180.f);
        if (id==Icon::lock) g.DrawLine(&pen,2.8f,-3.f,2.8f,-.5f);
        g.DrawLine(&pen,0.f,2.1f,0.f,3.4f);
        break;
    }
    case Icon::undo:case Icon::redo: {
        toolbarPen();
        if (id==Icon::redo) g.ScaleTransform(-1.f,1.f);
        GraphicsPath turn;
        turn.AddLine(-extent,-2.f,2.f,-2.f);
        turn.AddArc(-1.5f,-2.f,7.f,7.f,-90.f,180.f);
        turn.AddLine(2.f,5.f,-1.5f,5.f);
        g.DrawPath(&pen,&turn);
        line({{-2.25f,-5.25f},{-extent,-2},{-2.25f,1.25f}});
        break;
    }
    case Icon::reload:
        toolbarPen();
        g.DrawArc(&pen,-extent,-extent,2*extent,2*extent,18.f,318.f);
        line({{extent,-extent},{extent,-1.75f},{1.75f,-1.75f}});
        break;
    case Icon::folder:
        toolbarPen();
        shape({{-extent,-5},{-1.5f,-5},{.5f,-3},{extent,-3},{extent,5},{-extent,5}});
        break;
    case Icon::gear:
        g.DrawEllipse(&pen,-4.f,-4.f,8.f,8.f);
        g.DrawEllipse(&pen,-1.5f,-1.5f,3.f,3.f);
        toolbarPen();
        for (int i=0;i<8;++i) {
            g.DrawLine(&pen,0.f,-4.f,0.f,-extent);
            g.RotateTransform(45.f);
        }
        break;
    case Icon::search:
        toolbarPen();
        g.DrawEllipse(&pen,-extent,-extent,8.5f,8.5f);
        line({{1.75f,1.75f},{extent,extent}});
        break;
    case Icon::clearSearch:
        toolbarPen();
        line({{-5,-5},{5,5}});
        line({{-5,5},{5,-5}});
        break;
    case Icon::plus:case Icon::close:
        toolbarPen();
        if (id==Icon::close) g.RotateTransform(45.f);
        g.DrawLine(&pen,-5.f,0.f,5.f,0.f);
        g.DrawLine(&pen,0.f,-5.f,0.f,5.f);
        break;
    case Icon::wide:
        toolbarPen();
        for (int i=0;i<2;++i) {
            line({{-5,-1},{-5,-5},{-1,-5}});
            g.DrawLine(&pen,-5,-5,-1,-1);
            g.RotateTransform(180.f);
        }
        break;
    case Icon::fitTime:
        toolbarPen();
        for (int i=0;i<2;++i) {
            line({{-3,-4},{-6,-4},{-6,4},{-3,4}});
            g.RotateTransform(180.f);
        }
        g.DrawLine(&pen,-2,0,2,0);
        break;
    case Icon::join:
        toolbarPen();
        g.DrawLine(&pen,0,-5,0,5);
        for (int i=0;i<2;++i) {
            g.DrawLine(&pen,2.f,0.f,6.f,0.f);
            line({{4.25f,-2.25f},{2,0},{4.25f,2.25f}});
            g.RotateTransform(180.f);
        }
        break;
    case Icon::magnet:
        g.TranslateTransform(-.75f,.75f);
        g.RotateTransform(45.f);
        pen.SetWidth(2.f);
        pen.SetLineCap(LineCapFlat,LineCapFlat,DashCapFlat);
        g.DrawArc(&pen,-3.75f,-3.f,7.5f,7.5f,0.f,180.f);
        for (float i:{-3.75f,3.75f}) {
            g.DrawLine(&pen,i,.75f,i,-2.f);
            g.DrawLine(&pen,i,-3.25f,i,-5.25f);
        }
        break;
    case Icon::tree:
        for (auto p:{PointF(0,-6.5f),PointF(-5,6),PointF(5,6)})
            g.DrawEllipse(&pen,p.X-2,p.Y-2,4.f,4.f);
        line({{0,-4.5f},{0,1},{-3.7f,4.3f}});line({{0,1},{3.7f,4.3f}});break;
    case Icon::bone:
        shape({{-5,5},{-5,1.6f},{5.5f,-5.5f},{-1.6f,5}},true);break;
    case Icon::zeroBone:
        for (int i=0;i<4;++i) {
            g.FillRectangle(&brush,-.85f,-5.5f,1.7f,3.2f);
            g.RotateTransform(90.f);
        }
        g.FillRectangle(&brush,-.7f,-.7f,1.4f,1.4f);break;
    case Icon::skins:case Icon::skin: {
        Pen edge(Color(120,15,15,15),1.35f);
        edge.SetLineJoin(LineJoinRound);
        if (id==Icon::skins) {
            // The small wire hanger is only part of the category glyph.
            PointF hook[]={{-1.5f,-6},{.8f,-6},{1.25f,-5.25f},{1,-4.6f},{0,-4},{0,-3.6f}};
            PointF arms[]={{-2.3f,-2.4f},{0,-3.8f},{2.3f,-2.4f}};
            Pen wire(Color(239,239,239),1.f);
            Pen shadow(Color(145,8,8,8),2.4f);
            for (auto stroke:{&shadow,&wire}) {
                g.DrawLines(stroke,hook,std::size(hook));
                g.DrawLines(stroke,arms,std::size(arms));
            }
        } else g.TranslateTransform(0.f,-1.f);
        PointF outline[]={{-3.5f,5},{-3.5f,.5f},{-4.8f,1.5f},{-6.5f,-1.3f},
                          {-4.1f,-3.7f},{-3.2f,-3.7f},{0,-.5f},{3.2f,-3.7f},{4.1f,-3.7f},
                          {6.5f,-1.3f},{4.8f,1.5f},{3.5f,.5f},{3.5f,5}};
        GraphicsPath shirt;
        shirt.AddLines(outline,std::size(outline));
        shirt.AddBezier(3.5f,5.f,3.5f,7.f,-3.5f,7.f,-3.5f,5.f);
        shirt.CloseFigure();
        LinearGradientBrush fabric(PointF(-7,0),PointF(7,0),color,Color(255,161,80));
        g.DrawPath(&edge,&shirt);
        g.FillPath(&fabric,&shirt);
        Pen seam(Color(115,155,66,36),.9f);
        for (auto x:{-3.f,3.f}) g.DrawLine(&seam,x,-2.5f,x,.5f);
        break;
    }
    case Icon::constraints: {
        Pen rim(Color(220,45,29,17),.85f),wire(Color(248,243,227),1.2f);
        Pen ring(Color(255,146,42),1.15f);
        g.DrawEllipse(&ring,-6.f,2.4f,8.f,3.6f);
        g.DrawLine(&wire,-2.f,4.f,1.f,-.7f);
        PointF pin[]={{1,-5.3f},{2,-6.4f},{3.8f,-6.1f},{6.3f,-4.3f},{6.4f,-3},
            {5.1f,-2.3f},{4.1f,-2.4f},{2.6f,-.2f},{2.3f,1.7f},{1.5f,2.2f},
            {-3.3f,-1},{-3.1f,-2},{-1.3f,-2.5f},{.9f,-4.2f}};
        LinearGradientBrush enamel(PointF(-2,-5),PointF(5,0),Color(255,193,59),Color(239,92,7));
        g.FillPolygon(&enamel,pin,std::size(pin));
        g.DrawPolygon(&rim,pin,std::size(pin));
        break;
    }
    case Icon::animation: {
        toolbarPen();
        g.FillEllipse(&brush,1.6f,-6.5f,3.6f,3.6f);
        line({{-5,-1.6f},{-2.8f,-4},{.8f,-3.2f}});
        line({{1,-2.4f},{3,-.5f},{5.6f,-2.3f}});
        line({{-1,.1f},{1.6f,1.4f},{-.6f,4.1f}});
        line({{-1,0},{-2.4f,2.5f},{-5.9f,5.6f}});
        pen.SetWidth(2.7f);
        g.DrawLine(&pen,1.2f,-2.9f,-1.1f,.2f);
        break;
    }
    case Icon::action: {
        // Five overlapping frames, with the leading dot at full brightness.
        constexpr float trail[][3]={{-5.8f,-3.5f,1.6f},{-4.f,0,2.f},{-1.5f,3.5f,2.f},
                                    {1.f,0,2.f},{4.8f,-2.5f,2.35f}};
        Pen rim(Color(232,30,34,37),.9f);
        for (int i=0;i<5;++i) {
            auto [x,y,r]=trail[i];
            RectF disk(x-r,y-r,2*r,2*r);
            SolidBrush dot(Color(BYTE(i==4?255:100+24*i),color.GetR(),color.GetG(),color.GetB()));
            g.FillEllipse(&dot,disk);
            g.DrawEllipse(&rim,disk);
        }
        break;
    }
    case Icon::events:case Icon::event: {
        bool group=id==Icon::events;
        if (group) g.TranslateTransform(0.f,-1.f);
        PointF outline[]={{-6,-3.5f},{-4.5f,-5},{4.5f,-5},{6,-3.5f},{6,1},{4.5f,2.5f},
                          {1.6f,2.5f},{0,5.9f},{-1.6f,2.5f},{-4.5f,2.5f},{-6,1}};
        GraphicsPath bubble;
        bubble.AddPolygon(outline,int(std::size(outline)));
        LinearGradientBrush violet(PointF(0,-6),PointF(0,5),Color(216,163,248),color);
        Pen rim(Color(175,36,20,48),.85f);
        rim.SetLineJoin(LineJoinRound);
        g.FillPath(&violet,&bubble);
        g.DrawPath(&rim,&bubble);
        if (group) {
            SolidBrush mark(Color(65,42,84)),tick(Color(239,239,239));
            g.FillRectangle(&mark,-.8f,-4.f,1.6f,3.f);
            g.FillEllipse(&mark,-.9f,-.3f,1.8f,1.8f);
            for (int i:{-6,-3,0,3,6}) g.FillRectangle(&tick,float(i)-.75f,6.f,1.5f,1.5f);
        }
        break;
    }
    case Icon::link:
        pen.SetWidth(1.4f);
        pen.SetLineCap(LineCapRound,LineCapRound,DashCapRound);
        g.RotateTransform(-45.f);
        g.DrawLine(&pen,-2.f,0.f,2.f,0.f);
        for (int i=0;i<2;++i) {
            g.DrawArc(&pen,-6.5f,-2.4f,4.8f,4.8f,90.f,180.f);
            g.DrawLine(&pen,-4.1f,-2.4f,-1.f,-2.4f);
            g.DrawLine(&pen,-4.1f,2.4f,-1.f,2.4f);
            g.RotateTransform(180.f);
        }
        break;
    case Icon::point:
        g.DrawEllipse(&pen,-4.f,-4.f,8.f,8.f);
        g.FillEllipse(&brush,-1.4f,-1.4f,2.8f,2.8f);
        for (int i=0;i<4;++i) {
            g.DrawLine(&pen,0.f,-6.f,0.f,-4.f);
            g.RotateTransform(90.f);
        }
        break;
    case Icon::control:
        g.DrawRectangle(&pen,-4.5f,-4.5f,9.f,9.f);
        for (int i=0;i<4;++i) {
            g.FillRectangle(&brush,-6.f,-6.f,3.f,3.f);
            g.RotateTransform(90.f);
        }
        g.FillEllipse(&brush,-1.65f,-1.65f,3.3f,3.3f);
        break;
    case Icon::baked: {
        Pen rim(Color(235,24,53,41),1.f);
        for (float x:{-3.f,0.f,3.f}) {
            PointF key[]={{x,-5},{x+3.9f,0},{x,5},{x-3.9f,0}};
            g.FillPolygon(&brush,key,4);
            g.DrawPolygon(&rim,key,4);
        }
        break;
    }
    case Icon::collapse:
    case Icon::expand:
        line({{-5,2},{-5,-5},{2,-5}});
        g.DrawRectangle(&pen,-2.5f,-2.5f,8.f,8.f);
        g.DrawLine(&pen,0.f,1.5f,3.f,1.5f);
        if (id==Icon::expand) g.DrawLine(&pen,1.5f,0.f,1.5f,3.f);
        break;
    case Icon::directory: {
        PointF outline[]={{-6,-4.8f},{-1.5f,-4.8f},{0,-3.3f},{6,-3.3f},{6,4.8f},{-6,4.8f}};
        LinearGradientBrush paper(PointF(0,-4),PointF(0,5),Color(255,255,200),color);
        Pen edge(Color(200,41,40,23),.9f);
        g.FillPolygon(&paper,outline,std::size(outline));
        g.DrawPolygon(&edge,outline,std::size(outline));
        g.DrawLine(&pen,-5.f,-2.5f,5.f,-2.5f);
        break;
    }
    case Icon::root:
        g.FillEllipse(&brush,-1.f,-6.6f,2.f,2.2f);
        shape({{-6,-5},{0,-4.6f},{6,-3.5f},{1,-3.5f},{1.9f,6.5f},{1,6.5f},
               {0,.8f},{-1.6f,6.5f},{-2.4f,6.5f},{-1,0},{-1,-3.6f}},true);break;
    case Icon::down: shape({{-2.6f,-1.5f},{2.6f,-1.5f},{0,1.6f}},true);break;
    case Icon::right: shape({{-1.5f,-2.6f},{-1.5f,2.6f},{1.6f,0}},true);break;
    case Icon::ik:
        shape({{-5,4},{-3,-3.5f},{0,-5},{-1,0}},true);
        shape({{.4f,-5},{5,1},{5,4},{2,3}},true);
        g.FillEllipse(&brush,-6.f,3.f,2.f,2.f);break;
    case Icon::clipping:
    case Icon::pathAttachment: {
        // The attachment symbols use a 13-pixel grid at 150% UI scale.
        g.ScaleTransform(2.f/3,2.f/3);
        GraphicsPath glyph;
        if (id==Icon::clipping) {
            glyph.AddEllipse(-6.f,0.f,3.f,2.f);
            glyph.AddEllipse(-4.f,-4.f,3.f,3.f);
            glyph.StartFigure();
            glyph.AddLine(-3.f,0.f,6.f,0.f);
            glyph.StartFigure();
            glyph.AddLine(-2.f,-1.f,3.f,4.f);
        } else {
            glyph.AddBezier(-2.5f,5.5f,-5.f,4.5f,-5.5f,2.f,-5.5f,-.5f);
            glyph.AddBezier(-5.5f,-.5f,-5.5f,-4.f,-3.f,-5.5f,-.5f,-5.5f);
            glyph.AddBezier(-.5f,-5.5f,3.f,-5.5f,5.5f,-4.f,5.5f,-1.5f);
            glyph.AddBezier(5.5f,-1.5f,5.5f,3.5f,.5f,4.f,-.5f,-.5f);
        }
        Pen edge(Color(105,0,0,0),2.8f);
        g.DrawPath(&edge,&glyph);
        pen.SetWidth(dpi<144?1.25f:1.f);
        g.DrawPath(&pen,&glyph);
        if (id==Icon::pathAttachment) {
            for (PointF p:{PointF(-3,5),PointF(-6,-1),PointF(-1,-6),PointF(5,-2),PointF(-1,-1)})
                g.FillRectangle(&brush,p.X-.5f,p.Y-.5f,2.f,2.f);
        }
        break;
    }
    case Icon::path:
        pen.SetWidth(.75f);
        line({{-4.5f,-4},{-2,-3},{2,3},{4.5f,4}});
        for (float i:{-4.5f,4.5f}) g.FillRectangle(&brush,i-1.25f,i-1.f,2.5f,2.f);
        shape({{-2,0},{0,-2},{2,0},{0,2}},true);break;
    case Icon::physics:
        pen.SetWidth(.85f);
        for (int i=0;i<3;++i) {
            g.DrawEllipse(&pen,-2.3f,-5.6f,4.6f,11.2f);
            g.FillEllipse(&brush,-1.2f,-6.8f,2.4f,2.4f);
            g.RotateTransform(120.f);
        }
        break;
    case Icon::slider:
        shape({{-6,-2},{-2,-2},{-3.5f,0},{-2,2},{-6,2}},true);
        shape({{2,-2},{6,-2},{6,2},{2,2},{3.5f,0}},true);
        g.FillRectangle(&brush,-1,-4,2,8);break;
    case Icon::transform:
        shape({{-5,5},{-5,2},{5,-5},{-2,5}},true);
        line({{-5,-3},{-3,-3}});line({{-4,-4},{-4,-2}});
        line({{2,3},{4,3}});line({{3,2},{3,4}});break;
    case Icon::layerStack:
        toolbarPen();
        shape({{-6,-3},{0,-6},{6,-3},{0,0}},true);
        line({{-5.8f,0},{0,3},{5.8f,0}});
        line({{-5.8f,3},{0,6},{5.8f,3}});
        break;
    case Icon::swapImage:
        toolbarPen();
        // Leave the lower corner of the image open for the incoming arrow.
        line({{-2,3},{-6,3},{-6,-5},{4,-5},{4,-1}});
        g.FillEllipse(&brush,-4.6f,-3.7f,2.2f,2.2f);
        shape({{-5.5f,1.4f},{-1,-2.3f},{1.6f,0},{-1.5f,1.4f}},true);
        line({{6,0},{6,3.5f},{-.5f,3.5f}});
        line({{1.8f,1.2f},{-.5f,3.5f},{1.8f,5.8f}});
        break;
    case Icon::order: {
        Pen rim(Color(225,28,46,68),.9f);
        for (float offset:{-2.5f,0.f,2.5f}) {
            RectF sheet(offset-3.8f,-offset-3.f,7.6f,6.f);
            g.FillRectangle(&brush,sheet);
            g.DrawRectangle(&rim,sheet);
        }
        break;
    }
    case Icon::missingFile: {
        toolbarPen();
        line({{9,-3},{9,-7},{2,-14},{-10,-14},{-10,12},{0,12}});
        line({{2,-14},{2,-7},{9,-7}});
        pen.SetColor(Color(255,174,92));
        pen.SetWidth(2.f);
        line({{4,3},{12,11}});
        line({{4,11},{12,3}});
        break;
    }
    case Icon::missingImage: {
        SolidBrush back(Color(36,36,36));
        g.FillEllipse(&back,-4.6f,-4.6f,9.2f,9.2f);
        pen.SetWidth(1.8f);
        line({{-2,-2},{2,2}});
        line({{-2,2},{2,-2}});
        break;
    }
    case Icon::slot: {
        SolidBrush inner(Color(165,165,165));
        Pen rim(Color(180,24,24,24),.9f);
        g.FillEllipse(&inner,-5.5f,-5.5f,11.f,11.f);
        g.DrawEllipse(&rim,-6.f,-6.f,12.f,12.f);
        g.DrawEllipse(&pen,-5.f,-5.f,10.f,10.f);
        g.FillEllipse(&brush,-2.3f,-2.3f,4.6f,4.6f);
        break;
    }
    case Icon::check: line({{-2.6f,0},{-.8f,1.8f},{2.6f,-2}});break;
    case Icon::solo: g.FillEllipse(&brush,-4.f,-4.f,8.f,8.f);break;
    case Icon::dot: case Icon::activeDot:
        if (id==Icon::activeDot) {
            SolidBrush rim(Color(18,18,18));
            g.FillEllipse(&rim,-3.3f,-3.3f,6.6f,6.6f);
        }
        g.FillEllipse(&brush,-2.5f,-2.5f,5.f,5.f);break;
    case Icon::eye: {
        GraphicsPath p(FillModeAlternate);
        p.AddBezier(-5.5f,0.f,-2.6f,-4.7f,2.6f,-4.7f,5.5f,0.f);
        p.AddBezier(5.5f,0.f,2.6f,4.7f,-2.6f,4.7f,-5.5f,0.f);
        p.CloseFigure();
        p.AddEllipse(-2.f,-2.f,4.f,4.f);
        g.FillPath(&brush,&p);
        break;
    }
    }
}
void View::icon(HDC dc,Icon id,int x,int y,COLORREF tint) const {
    using namespace Gdiplus;
    int half=px(13),side=2*half;
    // Custom skeleton colors can vary without bound between imports.
    if (symbols.size()>=256 && !symbols.count({id,tint})) clearSymbols();
    auto& bitmap=symbols[{id,tint}];
    if (!symbolDC) symbolDC=CreateCompatibleDC(dc);
    auto blit=[&] {
        auto old=SelectObject(symbolDC,bitmap);
        AlphaBlend(dc,x-half,y-half,side,side,symbolDC,0,0,side,side,{AC_SRC_OVER,0,255,AC_SRC_ALPHA});
        SelectObject(symbolDC,old);
    };
    if (bitmap && symbolDC) {blit();return;}
    if (!symbolDC) return;
    Bitmap image(side,side,PixelFormat32bppPARGB);
    { Graphics graphics(&image);drawSymbol(graphics,half,dpi,id,tint); }
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),side,-side,1,32,BI_RGB};
    void* pixels=nullptr;
    bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    BitmapData data{};
    Rect bounds(0,0,side,side);
    if (bitmap && image.LockBits(&bounds,ImageLockModeRead,PixelFormat32bppPARGB,&data)==Ok) {
        for (int i=0;i<side;++i)
            std::memcpy(static_cast<char*>(pixels)+i*side*4,static_cast<char*>(data.Scan0)+i*data.Stride,side*4);
        image.UnlockBits(&data);
        blit();
    } else {
        DeleteObject(bitmap);bitmap=nullptr;
        Graphics(dc).DrawImage(&image,x-half,y-half,side,side);
    }
}
}
