#include "effect/projection.h"
#include <adobesdk/DrawbotSuite.h>
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <map>

namespace sae::ae::effect {
namespace {
struct Overlay : Picker {
    unsigned flags=0;
    int control=0;
    double boxTime=0;
    bool constraints=false;
    // Keep the clipped picking surface per viewer, never in the panel selection.
    ViewCache<SlotProbe> surface;
    std::optional<Vec2> cursor;
    std::string hoverSlot;
    void leaveSlots() { surface={};cursor.reset();hoverSlot.clear(); }
    ViewCache<Guides> guides;
    GuideHover preview;
    std::vector<Target> selection;
    std::vector<std::string> slots;
    float guideRef=60.f;
    Gizmo tool;
    BoneEdit drag;
    Grip hot=Grip::none;
    std::shared_ptr<const BonePreview> live;
    void cancel() { live.reset();dragging=false;drag={};hot=Grip::none;hover=-1; }
    bool moved() const {
        if (drag.grip==Grip::rotate) return std::abs(drag.angle())*Gizmo::radius>=2;
        if (scaling(drag.grip)) return drag.from.x && std::abs(drag.ratio()-1)*Gizmo::scaleDistance>=2;
        return std::hypot(end.x-start.x,end.y-start.y)>=2*tool.unit;
    }
};

void draw(PF_InData& in,PF_EventExtra& event,const Overlay& ui,const ViewerTransform& view) {
    const auto& guides=ui.guides.value;
    auto basic=in.pica_basicP;
    auto context=event.contextH;
    Suite<PF_EffectCustomUISuite2> custom(basic,kPFEffectCustomUISuite,kPFEffectCustomUISuiteVersion2);
    Suite<DRAWBOT_DrawbotSuite1> bot(basic,kDRAWBOT_DrawSuite,kDRAWBOT_DrawSuite_Version1);
    Suite<DRAWBOT_SupplierSuite1> supply(basic,kDRAWBOT_SupplierSuite,kDRAWBOT_SupplierSuite_Version1);
    Suite<DRAWBOT_PathSuite1> path(basic,kDRAWBOT_PathSuite,kDRAWBOT_PathSuite_Version1);
    Suite<DRAWBOT_SurfaceSuite2> surface(basic,kDRAWBOT_SurfaceSuite,kDRAWBOT_SurfaceSuite_Version2);
    DRAWBOT_DrawRef drawing{};
    DRAWBOT_SurfaceRef dest{};
    DRAWBOT_SupplierRef supplier{};
    SAE_CHECK(custom->PF_GetDrawingReference(context,&drawing));
    SAE_CHECK(bot->GetSupplier(drawing,&supplier));
    SAE_CHECK(bot->GetSurface(drawing,&dest));
    auto api=const_cast<DRAWBOT_SupplierSuite1*>(supply.operator->());
    DRAWBOT_ColorRGBA cyan{0,1,1,1},blue{.31f,.68f,1,1},white{1,1,1,1},gray{.83f,.83f,.83f,.72f},dark{.06f,.06f,.06f,.8f};
    DRAWBOT_FontP font(api,supplier,13*ui.dpi);
    DRAWBOT_BrushP shadow(api,supplier,&dark),ink(api,supplier,&white);
    auto text=[&](const std::wstring& name,float x,float y) {
        DRAWBOT_PointF32 p{x+1,y+1};
        auto str=reinterpret_cast<const DRAWBOT_UTF16Char*>(name.c_str());
        surface->DrawString(dest,shadow,font,str,&p,kDRAWBOT_TextAlignment_Left,kDRAWBOT_TextTruncation_None,0);
        p={x,y};
        surface->DrawString(dest,ink,font,str,&p,kDRAWBOT_TextAlignment_Left,kDRAWBOT_TextTruncation_None,0);
    };
    auto strokeLines=[&](DRAWBOT_PathRef lines,DRAWBOT_ColorRGBA color,float width) {
        DRAWBOT_PenP outline(api,supplier,&dark,width+2);
        DRAWBOT_PenP pen(api,supplier,&color,width);
        surface->StrokePath(dest,outline,lines);
        surface->StrokePath(dest,pen,lines);
    };
    auto drawMesh=[&](const Guides::Mesh& mesh,DRAWBOT_ColorRGBA tint) {
        if (mesh.vertices.empty()) return;
        constexpr float radius=2.3f;
        DRAWBOT_PathP dots(api,supplier);
        std::vector<Vec2> points;
        points.reserve(mesh.vertices.size());
        for (auto vertex:mesh.vertices) {
            auto p=view.project(vertex);
            points.push_back(p);
            DRAWBOT_PointF32 center{p.x,p.y};
            path->MoveTo(dots,p.x+radius,p.y);
            path->AddArc(dots,&center,radius,0,360);
            path->Close(dots);
        }
        auto meshLines=[&](const auto& edges,DRAWBOT_ColorRGBA color,float width,bool dashed=false) {
            if (edges.empty()) return;
            DRAWBOT_PathP lines(api,supplier);
            for (auto edge:edges) {
                auto a=points[edge[0]],b=points[edge[1]];
                path->MoveTo(lines,a.x,a.y);path->LineTo(lines,b.x,b.y);
            }
            DRAWBOT_PenP pen(api,supplier,&color,width);
            if (dashed) {
                Suite<DRAWBOT_PenSuite1> pens(basic,kDRAWBOT_PenSuite,kDRAWBOT_PenSuite_Version1);
                constexpr float pattern[]={5,3};
                pens->SetDashPattern(pen,pattern,2);
            }
            surface->StrokePath(dest,pen,lines);
        };
        meshLines(mesh.interior,{.8f,.8f,.8f,.68f},1.2f,true);
        meshLines(mesh.manual,{1,.67f,0,1},1.7f);
        meshLines(mesh.boundary,tint,1.5f);
        DRAWBOT_PenP border(api,supplier,&dark,2);
        DRAWBOT_BrushP fill(api,supplier,&tint);
        surface->StrokePath(dest,border,dots);
        surface->FillPath(dest,fill,dots,kDRAWBOT_FillType_Winding);
    };
    drawMesh(guides.preview,white);
    drawMesh(guides.mesh,cyan);
    if (!guides.edges.empty()) {
        DRAWBOT_PathP lines(api,supplier);
        for (auto& edge:guides.edges) {
            auto a=view.project(edge[0]),b=view.project(edge[1]);
            path->MoveTo(lines,a.x,a.y);path->LineTo(lines,b.x,b.y);
        }
        strokeLines(lines,{1,.43f,.28f,.9f},1.5f);
    }
    for (const auto& guide:guides.paths) {
        auto rgba=guide.rgba;
        if (!(rgba&255)) continue;
        DRAWBOT_ColorRGBA tint{(rgba>>24)/255.f,((rgba>>16)&255)/255.f,((rgba>>8)&255)/255.f,(rgba&255)/255.f};
        DRAWBOT_PathP lines(api,supplier),arrow(api,supplier);
        bool first=true;
        for (const auto& curve:guide.curves) {
            DRAWBOT_PointF32 p[4];
            for (int j=0;j<4;++j) {
                auto v=view.project(curve[j]);
                p[j]={v.x,v.y};
            }
            if (first) {
                first=false;
                path->MoveTo(lines,p[0].x,p[0].y);
                float dx=p[1].x-p[0].x,dy=p[1].y-p[0].y,len=std::hypot(dx,dy);
                if (len>0) {
                    dx/=len; dy/=len;
                    float x=p[0].x+8*dy,y=p[0].y-8*dx;
                    path->MoveTo(arrow,x+11*dx,y+11*dy);
                    path->LineTo(arrow,x-3*dy,y+3*dx);
                    path->LineTo(arrow,x+3*dy,y-3*dx);
                    path->Close(arrow);
                }
            }
            path->BezierTo(lines,p+1,p+2,p+3);
        }
        DRAWBOT_PenP pen(api,supplier,&tint,2),border(api,supplier,&dark,1.5f);
        DRAWBOT_BrushP arrowFill(api,supplier,&cyan);
        surface->StrokePath(dest,pen,lines);
        surface->StrokePath(dest,border,arrow);
        surface->FillPath(dest,arrowFill,arrow,kDRAWBOT_FillType_Winding);
    }
    // Batch by exported color, then draw selection and hover above all other bones.
    constexpr uint64_t selected=1ull<<32,selectedBone=selected+1,hovered=selectedBone+1;
    std::map<uint64_t,std::vector<const Handle*>> batches;
    for (int i=0;i<int(ui.handles.size());++i) {
        auto& h=ui.handles[i];
        bool picked=ui.dragging?ui.boxSelected(i):std::find(ui.selection.begin(),ui.selection.end(),h.target)!=ui.selection.end();
        if (!ui.dragging && (std::find(ui.preview.bones.begin(),ui.preview.bones.end(),h.target)!=ui.preview.bones.end() ||
            ((i==ui.hover || h.target==ui.preview.pin) && h.hoverHighlight(picked)))) batches[hovered].push_back(&h);
        else if (picked) batches[h.target.slot.empty()?selectedBone:selected].push_back(&h);
        else if (ui.flags & (h.target.slot.empty()?Bones:Points)) batches[h.rgba].push_back(&h);
    }
    if (!batches.empty()) {
        DRAWBOT_SaveAndRestoreStateStack state(const_cast<DRAWBOT_SurfaceSuite2*>(surface.operator->()),dest);
        (void)surface->SetAntiAliasPolicy(dest,kDRAWBOT_AntiAliasPolicy_High);
        auto addCircle=[&](DRAWBOT_PathRef target,float cx,float cy,float rad) {
            DRAWBOT_PointF32 center{cx,cy};
            path->MoveTo(target,cx+rad,cy);
            path->AddArc(target,&center,rad,0,360);
            path->Close(target);
        };
        for (auto& [id,items]:batches) {
            auto style=BoneStyle::resolve(ui.guideRef,ui.dpi,id>=selected);
            DRAWBOT_PathP lines(api,supplier),bodies(api,supplier),ticks(api,supplier),
                          jointBg(api,supplier),jointRing(api,supplier),jointHole(api,supplier);
            bool filled=false,hasJoints=false,hasHoles=false,hasTicks=false,outlined=false;
            for (auto item:items) {
                auto& h=*item;
                float x=h.start.x,y=h.start.y;
                if (!h.target.slot.empty()) {
                    float d=style.pointRadius();
                    path->MoveTo(lines,x,y-d);path->LineTo(lines,x+d,y);
                    path->LineTo(lines,x,y+d);path->LineTo(lines,x-d,y);path->Close(lines);
                    outlined=true;
                    continue;
                }
                bool zero=h.shape==Handle::zero;
                auto tip=zero?h.axis:h.end;
                float dx=tip.x-x,dy=tip.y-y,len=std::hypot(dx,dy);
                float nx=len?dx/len:1,ny=len?dy/len:0;
                float radius=style.jointRadius(len,zero);
                if (zero) {
                    float inner=0,outer=0;
                    style.zeroTicks(radius,inner,outer);
                    // Four separate strokes follow the bone even when it has no visible shaft.
                    for (int i=0;i<4;++i) {
                        path->MoveTo(ticks,x+inner*nx,y+inner*ny);
                        path->LineTo(ticks,x+outer*nx,y+outer*ny);
                        float old=nx;nx=-ny;ny=old;
                    }
                    hasTicks=true;
                } else {
                    bool hollow=h.shape!=Handle::solid;
                    if (auto contour=style.body(len,radius,hollow)) {
                        auto body=hollow?lines.Get():bodies.Get();
                        for (size_t i=0;i<contour->size();++i) {
                            auto p=(*contour)[i];
                            float px=x+p.x*nx-p.y*ny,py=y+p.x*ny+p.y*nx;
                            if (i) path->LineTo(body,px,py);
                            else path->MoveTo(body,px,py);
                        }
                        path->Close(body);
                        if (hollow) outlined=true;
                        else filled=true;
                    }
                }
                addCircle(jointBg,x,y,radius+style.jointBorder(radius));
                addCircle(jointRing,x,y,radius);
                if (float hole=style.jointHole(radius); hole>0) {
                    addCircle(jointHole,x,y,hole);
                    hasHoles=true;
                }
                hasJoints=true;
            }
            DRAWBOT_ColorRGBA tint{((id>>24)&255)/255.f,((id>>16)&255)/255.f,((id>>8)&255)/255.f,1};
            auto color=id==selectedBone?cyan:id==hovered?white:id==selected?blue:(id&255)?tint:gray;
            // Gently recede non-selected background bones when the transform gizmo is active so handles stay crisp.
            bool dim=ui.tool.control && !ui.dragging && id<selected;
            float fade=dim?(ui.drag.grip!=Grip::none?.16f:.28f):1.f;
            color.alpha*=fade;
            auto edgeDark=dark;
            edgeDark.alpha*=fade;
            auto strokeDim=[&](DRAWBOT_PathRef linesPath,float w) {
                DRAWBOT_PenP outline(api,supplier,&edgeDark,w+2*style.border);
                DRAWBOT_PenP pen(api,supplier,&color,w);
                surface->StrokePath(dest,outline,linesPath);
                surface->StrokePath(dest,pen,linesPath);
            };
            if (filled) {
                DRAWBOT_BrushP brush(api,supplier,&color);
                DRAWBOT_PenP border(api,supplier,&edgeDark,2*style.border);
                surface->StrokePath(dest,border,bodies);
                surface->FillPath(dest,brush,bodies,kDRAWBOT_FillType_Winding);
            }
            if (outlined) strokeDim(lines,style.lineWidth);
            if (hasTicks) strokeDim(ticks,style.tickWidth);
            if (hasJoints) {
                DRAWBOT_BrushP bgBrush(api,supplier,&edgeDark),ringBrush(api,supplier,&color);
                surface->FillPath(dest,bgBrush,jointBg,kDRAWBOT_FillType_Winding);
                surface->FillPath(dest,ringBrush,jointRing,kDRAWBOT_FillType_Winding);
                if (hasHoles) surface->FillPath(dest,bgBrush,jointHole,kDRAWBOT_FillType_Winding);
            }
        }
    }
    if (!ui.dragging) for (auto& label:guides.names) {
        if (ui.tool.control && ui.selection.front().name==label.name) continue;
        auto p=view.project(label.center);
        text(wide(label.name),p.x+6,p.y-8);
    }
    if (!ui.dragging) for (int i=0;i<int(ui.handles.size());++i) {
        auto& h=ui.handles[i];
        if ((ui.flags&Names) && h.target.slot.empty()) continue;
        if (ui.tool.control && h.target==ui.selection.front()) continue;
        if (i==ui.hover || h.target==ui.preview.pin || std::find(ui.preview.bones.begin(),ui.preview.bones.end(),h.target)!=ui.preview.bones.end() ||
            std::find(ui.selection.begin(),ui.selection.end(),h.target)!=ui.selection.end())
            text(wide(h.target.name),h.start.x+9,h.start.y-8);
    }
    if (ui.tool.control && !ui.dragging) {
        DRAWBOT_SaveAndRestoreStateStack state(const_cast<DRAWBOT_SurfaceSuite2*>(surface.operator->()),dest);
        (void)surface->SetAntiAliasPolicy(dest,kDRAWBOT_AntiAliasPolicy_High);
        const auto& tool=ui.tool;
        auto mode=ui.drag.grip;
        auto hot=ui.hot;
        float u=tool.unit,r=Gizmo::radius*u;
        float x=tool.pivot.x,y=tool.pivot.y;
        float sx=.85f*u,sy=1.35f*u; // Subtle floating drop shadow offset (no harsh black outlines)
        DRAWBOT_ColorRGBA dropShadow{0,0,0,.40f},gold{1,.90f,.30f,1},
            red{1,.28f,.34f,1},green{.18f,.90f,.44f,1},azure{.24f,.66f,1,1},
            muted{.78f,.84f,.92f,.52f},planeLine{.76f,.83f,.92f,.70f},
            pillBg{.07f,.08f,.11f,.84f},pillEdge{1,1,1,.16f};
        constexpr float pi=3.14159265359f;
        constexpr float originR=4.0f,boxHalf=3.8f;
        auto pt=[&](float ox,float oy,float alongX,float alongY) {
            return Vec2{ox+u*(alongX*tool.xAxis.x+alongY*tool.yAxis.x),
                        oy+u*(alongX*tool.xAxis.y+alongY*tool.yAxis.y)};
        };
        auto stroke=[&](DRAWBOT_PathRef lines,DRAWBOT_ColorRGBA color,float width,bool dashed=false) {
            DRAWBOT_PenP pen(api,supplier,&color,width*u);
            if (dashed) {
                Suite<DRAWBOT_PenSuite1> pens(basic,kDRAWBOT_PenSuite,kDRAWBOT_PenSuite_Version1);
                float pattern[]={3.5f*u,2.5f*u};
                pens->SetDashPattern(pen,pattern,2);
            }
            surface->StrokePath(dest,pen,lines);
        };
        auto segment=[&](Vec2 a,Vec2 b,DRAWBOT_ColorRGBA color,float width,bool shadowed=false,bool dashed=false) {
            if (shadowed) {
                DRAWBOT_PathP sh(api,supplier);
                path->MoveTo(sh,a.x+sx,a.y+sy);path->LineTo(sh,b.x+sx,b.y+sy);
                DRAWBOT_PenP shPen(api,supplier,&dropShadow,(width+.7f)*u);
                surface->StrokePath(dest,shPen,sh);
            }
            DRAWBOT_PathP line(api,supplier);
            path->MoveTo(line,a.x,a.y);path->LineTo(line,b.x,b.y);
            stroke(line,color,width,dashed);
        };
        auto addRoundedBox=[&](DRAWBOT_PathRef shape,Vec2 center,Vec2 ex,Vec2 ey,float hw,float hh,float cr) {
            cr=std::min({cr,hw,hh});
            float ax=hw-cr,ay=hh-cr,k=cr*.55228475f;
            auto p=[&](float lx,float ly) {
                return DRAWBOT_PointF32{center.x+lx*ex.x+ly*ey.x,center.y+lx*ex.y+ly*ey.y};
            };
            auto move=[&](float lx,float ly){auto q=p(lx,ly);path->MoveTo(shape,q.x,q.y);};
            auto line=[&](float lx,float ly){auto q=p(lx,ly);path->LineTo(shape,q.x,q.y);};
            auto arc=[&](float x1,float y1,float x2,float y2,float x3,float y3) {
                auto p1=p(x1,y1),p2=p(x2,y2),p3=p(x3,y3);
                path->BezierTo(shape,&p1,&p2,&p3);
            };
            move(-ax,hh);line(ax,hh);arc(ax+k,hh,hw,ay+k,hw,ay);
            line(hw,-ay);arc(hw,-ay-k,ax+k,-hh,ax,-hh);
            line(-ax,-hh);arc(-ax-k,-hh,-hw,-ay-k,-hw,-ay);
            line(-hw,ay);arc(-hw,ay+k,-ax-k,hh,-ax,hh);
            path->Close(shape);
        };
        auto addSector=[&](DRAWBOT_PathRef shape,Vec2 center,float rad,float a0,float sweep) {
            int steps=std::max(12,int(std::ceil(std::abs(sweep)*36/360)));
            path->MoveTo(shape,center.x,center.y);
            for (int i=0;i<=steps;++i) {
                float a=(a0+sweep*i/steps)*(pi/180);
                path->LineTo(shape,center.x+rad*std::cos(a),center.y+rad*std::sin(a));
            }
            path->Close(shape);
        };
        auto addQuad=[&](DRAWBOT_PathRef shape,Vec2 center,Vec2 dir,float half) {
            Vec2 perp{-dir.y,dir.x};
            auto c=[&](float ax,float ay) {
                return Vec2{center.x+half*(ax*dir.x+ay*perp.x),center.y+half*(ax*dir.y+ay*perp.y)};
            };
            Vec2 c0=c(-1,-1),c1=c(1,-1),c2=c(1,1),c3=c(-1,1);
            path->MoveTo(shape,c0.x,c0.y);path->LineTo(shape,c1.x,c1.y);
            path->LineTo(shape,c2.x,c2.y);path->LineTo(shape,c3.x,c3.y);
            path->Close(shape);
        };
        auto drawScaleBox=[&](Vec2 center,Vec2 dir,bool active,DRAWBOT_ColorRGBA color) {
            float half=(active?4.5f:boxHalf)*u;
            if (!active) {
                DRAWBOT_PathP sh(api,supplier);
                addQuad(sh,{center.x+sx,center.y+sy},dir,half+.35f*u);
                DRAWBOT_BrushP shBrush(api,supplier,&dropShadow);
                surface->FillPath(dest,shBrush,sh,kDRAWBOT_FillType_Winding);
            }
            DRAWBOT_PathP box(api,supplier);
            addQuad(box,center,dir,half);
            auto fillCol=active?gold:color;
            DRAWBOT_BrushP fillBrush(api,supplier,&fillCol);
            surface->FillPath(dest,fillBrush,box,kDRAWBOT_FillType_Winding);
        };
        auto drawOrigin=[&](Vec2 center,bool active) {
            float rad=(active?4.8f:originR)*u;
            DRAWBOT_PointF32 sc{center.x+sx,center.y+sy},c{center.x,center.y};
            if (!active) {
                DRAWBOT_PathP sh(api,supplier);
                float sr=rad+.45f*u;
                path->MoveTo(sh,sc.x+sr,sc.y);path->AddArc(sh,&sc,sr,0,360);
                DRAWBOT_BrushP shBrush(api,supplier,&dropShadow);
                surface->FillPath(dest,shBrush,sh,kDRAWBOT_FillType_Winding);
            }
            DRAWBOT_PathP dot(api,supplier);
            path->MoveTo(dot,center.x+rad,center.y);
            path->AddArc(dot,&c,rad,0,360);
            DRAWBOT_BrushP fillBrush(api,supplier,active?&gold:&white);
            surface->FillPath(dest,fillBrush,dot,kDRAWBOT_FillType_Winding);
        };
        auto drawArrowhead=[&](Vec2 baseOrigin,Vec2 dir,bool active,DRAWBOT_ColorRGBA color) {
            float tipU=active?Gizmo::axis+1.6f:Gizmo::axis;
            float wingU=active?Gizmo::axis-10.8f:Gizmo::axis-10.2f;
            float notchU=Gizmo::axis-8.0f;
            float wingW=active?4.6f:3.9f;
            auto makeHead=[&](DRAWBOT_PathRef shape,Vec2 origin) {
                auto at=[&](float along,float across=0) {
                    return Vec2{origin.x+u*(along*dir.x-across*dir.y),
                                origin.y+u*(along*dir.y+across*dir.x)};
                };
                auto a=at(tipU),b=at(wingU,wingW),c=at(notchU),ePt=at(wingU,-wingW);
                path->MoveTo(shape,a.x,a.y);path->LineTo(shape,b.x,b.y);
                path->LineTo(shape,c.x,c.y);path->LineTo(shape,ePt.x,ePt.y);path->Close(shape);
            };
            if (!active) {
                DRAWBOT_PathP sh(api,supplier);
                makeHead(sh,{baseOrigin.x+sx,baseOrigin.y+sy});
                DRAWBOT_BrushP shBrush(api,supplier,&dropShadow);
                surface->FillPath(dest,shBrush,sh,kDRAWBOT_FillType_Winding);
            }
            DRAWBOT_PathP head(api,supplier);
            makeHead(head,baseOrigin);
            auto fillCol=active?gold:color;
            DRAWBOT_BrushP brush(api,supplier,&fillCol);
            surface->FillPath(dest,brush,head,kDRAWBOT_FillType_Winding);
        };
        auto drawXYPlane=[&](Vec2 baseOrigin,bool active) {
            float L=Gizmo::plane;
            Vec2 p0=pt(baseOrigin.x,baseOrigin.y,0,0),p1=pt(baseOrigin.x,baseOrigin.y,L,0),
                 p2=pt(baseOrigin.x,baseOrigin.y,L,L),p3=pt(baseOrigin.x,baseOrigin.y,0,L);
            DRAWBOT_PathP quad(api,supplier);
            path->MoveTo(quad,p0.x,p0.y);path->LineTo(quad,p1.x,p1.y);
            path->LineTo(quad,p2.x,p2.y);path->LineTo(quad,p3.x,p3.y);path->Close(quad);
            DRAWBOT_ColorRGBA wash=active?gold:DRAWBOT_ColorRGBA{.76f,.84f,.94f,.16f};
            DRAWBOT_BrushP washBrush(api,supplier,&wash);
            surface->FillPath(dest,washBrush,quad,kDRAWBOT_FillType_Winding);
            if (active) return;
            DRAWBOT_PathP corner(api,supplier);
            path->MoveTo(corner,p1.x,p1.y);path->LineTo(corner,p2.x,p2.y);path->LineTo(corner,p3.x,p3.y);
            stroke(corner,planeLine,1.2f);
        };

        if (mode==Grip::none) {
            drawXYPlane(tool.pivot,hot==Grip::move);
            {
                bool active=hot==Grip::rotate;
                float startDeg=0,sweepDeg=90;
                tool.arcSpan(startDeg,sweepDeg);
                float trim=sweepDeg>12?1.6f:0.f;
                float sDeg=startDeg+trim,swDeg=sweepDeg-2*trim;
                float aw=active?2.5f:1.9f;
                if (!active) {
                    DRAWBOT_PathP shArc(api,supplier);
                    DRAWBOT_PointF32 shOrigin{x+sx,y+sy};
                    path->AddArc(shArc,&shOrigin,r,sDeg,swDeg);
                    DRAWBOT_PenP shPen(api,supplier,&dropShadow,(aw+.7f)*u);
                    surface->StrokePath(dest,shPen,shArc);
                }
                DRAWBOT_PathP arcPath(api,supplier);
                DRAWBOT_PointF32 origin{x,y};
                path->AddArc(arcPath,&origin,r,sDeg,swDeg);
                stroke(arcPath,active?gold:azure,aw);
            }
            for (auto [part,col]:std::array<std::pair<Grip,DRAWBOT_ColorRGBA>,2>{{
                    {Grip::moveX,red},{Grip::moveY,green}}}) {
                bool active=hot==part;
                auto d=tool.direction(part);
                float notchU=Gizmo::axis-8.0f;
                Vec2 tipBase{x+u*notchU*d.x,y+u*notchU*d.y};
                segment(tool.pivot,tipBase,active?gold:col,active?2.4f:1.9f,!active);
                drawArrowhead(tool.pivot,d,active,col);
            }
            drawScaleBox(tool.scalePoint(Grip::scaleX),tool.direction(Grip::scaleX),hot==Grip::scaleX,red);
            drawScaleBox(tool.scalePoint(Grip::scaleY),tool.direction(Grip::scaleY),hot==Grip::scaleY,green);
            drawOrigin(tool.pivot,hot==Grip::scale);
        } else if (mode==Grip::rotate) {
            DRAWBOT_PointF32 origin{x,y};
            DRAWBOT_PathP dial(api,supplier);
            path->MoveTo(dial,x+r,y);path->AddArc(dial,&origin,r,0,360);
            stroke(dial,{.82f,.88f,.96f,.36f},1.05f);
            DRAWBOT_PathP ticks(api,supplier);
            for (int i=0;i<24;++i) {
                float a=i*(pi/12),inner=(i%6==0?r-4.0f*u:r-2.0f*u);
                path->MoveTo(ticks,x+inner*std::cos(a),y+inner*std::sin(a));
                path->LineTo(ticks,x+r*std::cos(a),y+r*std::sin(a));
            }
            DRAWBOT_ColorRGBA tickCol{.84f,.90f,.98f,.46f};
            DRAWBOT_PenP tickPen(api,supplier,&tickCol,.95f*u);
            surface->StrokePath(dest,tickPen,ticks);
            float sx0=ui.start.x-x,sy0=ui.start.y-y,ex=ui.end.x-x,ey=ui.end.y-y;
            float sl=std::hypot(sx0,sy0),el=std::hypot(ex,ey);
            if (sl>1e-3f && el>1e-3f) {
                float a0=std::atan2(sy0,sx0)*(180/pi);
                float sweep=std::clamp(ui.drag.angle()*(180/pi),-360.f,360.f);
                if (std::abs(sweep)>.1f) {
                    DRAWBOT_PathP wedge(api,supplier);
                    addSector(wedge,tool.pivot,r,a0,sweep);
                    auto wash=gold;wash.alpha=.26f;
                    DRAWBOT_BrushP fillBrush(api,supplier,&wash);
                    surface->FillPath(dest,fillBrush,wedge,kDRAWBOT_FillType_Winding);
                    DRAWBOT_PathP swept(api,supplier);
                    float arcStart=sweep>=0?a0:a0+sweep;
                    if (arcStart<0) arcStart+=360;
                    path->AddArc(swept,&origin,r,arcStart,std::abs(sweep));
                    stroke(swept,gold,2.2f);
                }
                Vec2 pStart{x+sx0*(r/sl),y+sy0*(r/sl)},pEnd{x+ex*(r/el),y+ey*(r/el)};
                segment(tool.pivot,pStart,muted,1.05f);
                segment(tool.pivot,pEnd,gold,1.5f);
                DRAWBOT_PathP knob(api,supplier);
                DRAWBOT_PointF32 ep{pEnd.x,pEnd.y};
                float kr=3.2f*u;
                path->MoveTo(knob,ep.x+kr,ep.y);path->AddArc(knob,&ep,kr,0,360);
                DRAWBOT_BrushP fillBrush(api,supplier,&gold);
                surface->FillPath(dest,fillBrush,knob,kDRAWBOT_FillType_Winding);
            }
            drawOrigin(tool.pivot,false);
        } else if (mode==Grip::scale) {
            float k=ui.drag.ratio();
            DRAWBOT_PointF32 origin{x,y};
            DRAWBOT_PathP baseRing(api,supplier);
            path->MoveTo(baseRing,x+r,y);path->AddArc(baseRing,&origin,r,0,360);
            stroke(baseRing,{.86f,.90f,.96f,.38f},1.05f,true);
            float liveR=std::clamp(r*k,8*u,210*u);
            DRAWBOT_PathP liveRing(api,supplier);
            path->MoveTo(liveRing,x+liveR,y);path->AddArc(liveRing,&origin,liveR,0,360);
            stroke(liveRing,gold,1.5f);
            for (auto part:{Grip::scaleX,Grip::scaleY}) {
                auto endPt=tool.scalePoint(part,k);
                segment(tool.pivot,endPt,gold,1.7f);
                drawScaleBox(endPt,tool.direction(part),true,gold);
            }
            drawOrigin(tool.pivot,true);
        } else if (scaling(mode)) {
            auto d=tool.direction(mode);
            Vec2 perp{-d.y,d.x};
            auto basePt=tool.scalePoint(mode,1);
            segment({basePt.x-perp.x*4.5f*u,basePt.y-perp.y*4.5f*u},{basePt.x+perp.x*4.5f*u,basePt.y+perp.y*4.5f*u},muted,1.2f);
            auto curPt=tool.scalePoint(mode,ui.drag.ratio());
            segment(tool.pivot,curPt,gold,2.0f);
            drawScaleBox(curPt,d,true,gold);
            drawOrigin(tool.pivot,false);
        } else if (mode==Grip::move) {
            Vec2 cur{x+ui.end.x-ui.start.x,y+ui.end.y-ui.start.y};
            segment(tool.pivot,cur,gold,1.3f,false,true);
            DRAWBOT_PathP ghost(api,supplier);
            DRAWBOT_PointF32 o{x,y};
            float gr=2.8f*u;
            path->MoveTo(ghost,x+gr,y);path->AddArc(ghost,&o,gr,0,360);
            DRAWBOT_BrushP fillBrush(api,supplier,&muted);
            surface->FillPath(dest,fillBrush,ghost,kDRAWBOT_FillType_Winding);
            if (hot==Grip::moveX || hot==Grip::moveY) {
                auto d=tool.direction(hot);
                float notchU=Gizmo::axis-8.0f;
                segment(cur,{cur.x+u*notchU*d.x,cur.y+u*notchU*d.y},gold,2.1f);
                drawArrowhead(cur,d,true,gold);
            } else drawXYPlane(cur,true);
            drawOrigin(cur,true);
            x=cur.x;y=cur.y;
        }
        bool down=(tool.xAxis.y+tool.yAxis.y)>.4f;
        float lx=x+9*u,ly=down?y-14*u:y+20*u;
        if (mode==Grip::none) text(wide(ui.selection.front().name),lx,ly);
        if (mode!=Grip::none && ui.moved()) {
            wchar_t label[64]{};
            auto& change=ui.drag;
            if (mode==Grip::move)
                std::swprintf(label,64,tr(L"移动  %.1f, %.1f",L"Move  %.1f, %.1f"),change.to.x-change.from.x,change.to.y-change.from.y);
            else if (mode==Grip::rotate)
                std::swprintf(label,64,tr(L"旋转  %.1f°",L"Rotate  %.1f°"),change.angle()*57.29577951308232);
            else {
                auto format=mode==Grip::scaleX?tr(L"X 缩放  %.1f%%",L"Scale X  %.1f%%"):
                            mode==Grip::scaleY?tr(L"Y 缩放  %.1f%%",L"Scale Y  %.1f%%"):
                                               tr(L"等比缩放  %.1f%%",L"Uniform scale  %.1f%%");
                std::swprintf(label,64,format,change.ratio()*100);
            }
            std::wstring caption(label);
            float estW=0;
            for (wchar_t ch:caption) estW+=ch>127?13.5f:6.5f;
            float padX=8.f*u,pillH=22.f*u,pillW=estW*u+padX*2;
            DRAWBOT_PathP pill(api,supplier);
            addRoundedBox(pill,{lx-padX+pillW*.5f,ly-4.5f*u},{1,0},{0,1},pillW*.5f,pillH*.5f,5.f);
            DRAWBOT_BrushP bgBrush(api,supplier,&pillBg);
            DRAWBOT_PenP edgePen(api,supplier,&pillEdge,1.f);
            surface->FillPath(dest,bgBrush,pill,kDRAWBOT_FillType_Winding);
            surface->StrokePath(dest,edgePen,pill);
            text(caption,lx,ly);
        }
    }
    if (ui.dragging) {
        DRAWBOT_RectF32 r{std::min(ui.start.x,ui.end.x),std::min(ui.start.y,ui.end.y),
                          std::abs(ui.start.x-ui.end.x),std::abs(ui.start.y-ui.end.y)};
        DRAWBOT_PathP box(api,supplier);
        path->AddRect(box,&r);
        auto edge=ui.toggleBox?cyan:blue;
        auto wash=edge;
        wash.alpha=.09f;
        DRAWBOT_BrushP brush(api,supplier,&wash);
        surface->FillPath(dest,brush,box,kDRAWBOT_FillType_Winding);
        strokeLines(box,edge,1.2f);
    }
}
}

void pickerEvent(PF_InData& in,PF_OutData& out,PF_ParamDef** params,PF_EventExtra& e) try {
    if (!e.contextH || (*e.contextH)->w_type!=PF_Window_COMP) return;
    auto type=e.e_type;
    if (type==PF_Event_DO_CLICK && e.u.do_click.send_drag) type=PF_Event_DRAG;
    auto& data=(*e.contextH)->plugin_state[0];
    if (type==PF_Event_NEW_CONTEXT) {data=0;return;}
    auto ui=reinterpret_cast<Overlay*>(data);
    auto rerender=[&] {
        out.out_flags|=PF_OutFlag_FORCE_RERENDER;
        e.evt_out_flags|=PF_EO_ALWAYS_UPDATE|PF_EO_UPDATE_NOW;
    };
    auto cancel=[&] {
        if (ui->live) rerender();
        ui->cancel();
    };
    if (type==PF_Event_CLOSE_CONTEXT) {if (ui) cancel();delete ui;data=0;return;}
    if (e.evt_in_flags&PF_EI_DONT_DRAW) {
        if (ui) {cancel();ui->leaveSlots();}
        return;
    }
    std::optional<ViewerTransform> transform;
    auto view=[&]() -> const ViewerTransform& {
        if (!transform) transform.emplace(in,e);
        return *transform;
    };
    auto receiver=static_cast<HWND>(GetPropW(mainWindow(in.pica_basicP),consoleKey));
    auto layer=effectLayerId(in);
    auto panel=receiver?reinterpret_cast<PickPanel*>(SendMessageW(receiver,pickMessage,0,layer)):nullptr;
    unsigned flags=0;
    if (params) for (auto item:guideParams) if (params[item.param]->u.bd.value) flags|=item.flag;
    const std::vector<Target> empty;
    const auto& selection=panel?panel->pickedTargets():empty;
    const std::vector<std::string> noSlots;
    const auto& slots=panel?panel->pickedSlots():noSlots;
    auto preview=panel && (type==PF_Event_DRAW || type==PF_Event_IDLE)?panel->hoveredGuide():GuideHover{};
    bool order=panel && panel->slotPage();
    bool constraints=panel && panel->constraintPage();
    bool enabled=!order && !constraints && (flags&(Bones|Points));
    int control=panel && enabled && (flags&Bones)?panel->selectedControl():0;
    bool visible=order || flags || !selection.empty() || !slots.empty() || !preview.empty();
    auto choose=[&](std::vector<Target> targets,bool toggle) {
        if (panel) panel->picked(std::move(targets),toggle);
        else if (receiver && !targets.empty()) SendMessageW(receiver,pickMessage,WPARAM(&targets),layer);
    };
    // Cursor and focus notifications can arrive without an invalidatable view.
    auto refresh=[&] { out.out_flags|=PF_OutFlag_REFRESH_UI; };
    auto point=[](PF_Point p){return Vec2{float(p.h),float(p.v)};};
    if (ui && ui->dragging) {
        if (!enabled || flags!=ui->flags || selection!=ui->selection || slots!=ui->slots ||
            ui->boxTime!=double(in.current_time)/in.time_scale) cancel();
        else if (type==PF_Event_DRAW) {
            // A marquee changes only the overlay. Reuse the projected pose until release.
            draw(in,e,*ui,view());
            e.evt_out_flags|=PF_EO_HANDLED_EVENT;
            return;
        } else if (type==PF_Event_ADJUST_CURSOR || type==PF_Event_IDLE) return;
    }
    if (ui && ui->drag.grip!=Grip::none && (!panel || !enabled || ui->flags!=flags ||
        selection!=ui->selection || ui->drag.control!=control || ui->drag.time!=double(in.current_time)/in.time_scale)) cancel();
    if (ui && ui->cursor && (!order || !preview.slot.empty() ||
        type==PF_Event_MOUSE_EXITED || type==PF_Event_DEACTIVATE)) {
        bool erase=!ui->hoverSlot.empty();
        ui->leaveSlots();
        if (erase && type!=PF_Event_DRAW) refresh();
    }
    if (order && type==PF_Event_ADJUST_CURSOR) {
        if (!ui) {ui=new Overlay;data=reinterpret_cast<A_intptr_t>(ui);}
        ui->cursor=point(e.u.adjust_cursor.screen_point);
        if (!ui->surface.value.source) slotProbe(in,ui->surface);
        auto name=ui->surface.value.at(view().toLayer(*ui->cursor));
        if (name!=ui->hoverSlot) {
            ui->hoverSlot=std::move(name);
            refresh();
        }
        return;
    }
    if (type==PF_Event_DRAW) {
        if (receiver && layer) notifyConsoleTime(in,receiver,layer);
        if (!visible) {if (ui) cancel();delete ui;data=0;return;}
        if (!ui) {ui=new Overlay;data=reinterpret_cast<A_intptr_t>(ui);}
        if (!enabled || ui->flags!=flags || ui->selection!=selection || ui->slots!=slots) cancel();
        ui->flags=flags;
        ui->control=control;
        ui->constraints=constraints;
        ui->selection=selection;
        ui->slots=slots;
        ui->preview=preview;
        // Reproject after zoom, animation or an edit, even for a stationary mouse.
        if (order && ui->cursor) {
            slotProbe(in,ui->surface);
            ui->hoverSlot=ui->surface.value.at(view().toLayer(*ui->cursor));
        }
        const auto& hoverSlot=ui->cursor?ui->hoverSlot:preview.slot;
        if (!flags && selection.empty() && slots.empty() && preview.empty() && hoverSlot.empty()) {
            ui->handles.clear();
            ui->guides={};
            return;
        }
        // Redraw the posed skeleton, keeping the original gesture pivot fixed.
        {
            auto show=flags;
            if (constraints && (!selection.empty() || !preview.bones.empty())) show|=Bones;
            else if (!flags && (!selection.empty() || !preview.pin.name.empty())) show=Bones|Points;
            poseGuides(in,ui->guides,show,slots,hoverSlot);
            // Always start with layer coordinates, never the previous zoom's pixels.
            ui->handles=ui->guides.value.handles;
            for (auto& h:ui->handles) {
                // The panel reads AE's live layer streams, including deletion and Ctrl+D remapping.
                h.control=control && h.target==selection.front()?control:0;
                bool axes=h.control!=0;
                if (axes || h.shape==Handle::zero) h.axis=view().project(h.axis);
                if (axes) h.axisY=view().project(h.axisY);
                h.start=view().project(h.start);
                h.end=view().project(h.end);
            }
            HWND host=receiver?receiver:mainWindow(in.pica_basicP);
            ui->dpi=host?std::max(1.f,GetDpiForWindow(host)/96.f):1.f;
            if (!ui->handles.empty()) {
                auto& reference=ui->guides.value.reference;
                auto refO=view().project(reference[0]);
                auto refX=view().project(reference[1]);
                auto refY=view().project(reference[2]);
                float sx=std::hypot(refX.x-refO.x,refX.y-refO.y),sy=std::hypot(refY.x-refO.x,refY.y-refO.y);
                ui->guideRef=(sx>0 && sy>0)?std::sqrt(sx*sy):std::max(sx,sy);
            }
            if (ui->drag.grip==Grip::none) {
                ui->tool=(flags&Bones) && enabled && panel?ui->gizmo(ui->selection,panel->localAxes):Gizmo{};
                if (ui->tool.control) ui->tool.unit=ui->dpi;
            }
        }
        draw(in,e,*ui,view());
        e.evt_out_flags|=PF_EO_HANDLED_EVENT;
        return;
    }
    if (type==PF_Event_IDLE) {
        bool axesChanged=ui && panel && ui->tool.control && ui->drag.grip==Grip::none && ui->tool.local!=panel->localAxes;
        if (axesChanged || visible!=bool(ui) || (visible && (control!=ui->control || constraints!=ui->constraints || flags!=ui->flags || selection!=ui->selection || slots!=ui->slots || !(preview==ui->preview))))
            refresh();
        return;
    }
    if (order) {
        if (type==PF_Event_DO_CLICK) {
            auto& click=e.u.do_click;
            if (click.modifiers&PF_Mod_OPT_ALT_KEY) return;
            bool extend=click.modifiers&PF_Mod_CMD_CTRL_KEY;
            if (!ui) {ui=new Overlay;data=reinterpret_cast<A_intptr_t>(ui);}
            slotProbe(in,ui->surface);
            auto name=ui->surface.value.at(view().toLayer(point(click.screen_point)));
            if (name.empty() && (extend || slots.empty())) return;
            panel->pickSlot(name,extend);
        } else if (type==PF_Event_KEYDOWN && e.u.key_down.keycode==PF_ControlCode_Escape && !slots.empty())
            panel->pickSlot({},false);
        else return;
        e.evt_out_flags|=PF_EO_HANDLED_EVENT|PF_EO_NEVER_UPDATE;
        refresh();
        return;
    }
    if (!enabled || !ui || ui->flags!=flags || selection!=ui->selection) return;
    if (type==PF_Event_ADJUST_CURSOR) {
        const auto& cursor=e.u.adjust_cursor;
        auto mouse=point(cursor.screen_point);
        auto hot=ui->drag.grip!=Grip::none?ui->hot:
            cursor.modifiers&(PF_Mod_SHIFT_KEY|PF_Mod_CMD_CTRL_KEY)?Grip::none:ui->tool.hit(mouse);
        auto list=hot==Grip::none?ui->hits(mouse):std::vector<int>{};
        int hover=list.empty()?-1:list.front();
        if (hover!=ui->hover || hot!=ui->hot) {ui->hover=hover;ui->hot=hot;refresh();}
        return;
    }
    if (type==PF_Event_MOUSE_EXITED || type==PF_Event_DEACTIVATE) {
        if (ui->hover>=0 || ui->hot!=Grip::none || ui->dragging || ui->drag.grip!=Grip::none) {
            cancel();refresh();
        }
        return;
    }
    if (type==PF_Event_KEYDOWN && e.u.key_down.keycode==PF_ControlCode_Escape) {
        if (ui->drag.grip!=Grip::none || ui->dragging) cancel();
        else if (!selection.empty()) choose({},false);
        else return;
    } else if (type==PF_Event_DO_CLICK || type==PF_Event_DRAG) {
        auto& click=e.u.do_click;
        if (type==PF_Event_DO_CLICK && (click.modifiers&PF_Mod_OPT_ALT_KEY)) return;
        auto p=point(click.screen_point);
        auto grip=click.modifiers&PF_Mod_CMD_CTRL_KEY?Grip::none:ui->tool.hit(p);
        if (type==PF_Event_DO_CLICK && (click.modifiers&PF_Mod_SHIFT_KEY)) {
            ui->beginBox(p,click.modifiers&PF_Mod_CMD_CTRL_KEY,selection);
            ui->boxTime=double(in.current_time)/in.time_scale;
            ui->hot=Grip::none;
            click.send_drag=true;
        } else if (type==PF_Event_DO_CLICK && grip!=Grip::none) {
            BoneEdit change{Gizmo::operation(grip),ui->tool.control,double(in.current_time)/in.time_scale};
            if (!panel || control!=change.control || !panel->canEditBone || !panel->canEditBone(change)) {
                e.evt_out_flags|=PF_EO_HANDLED_EVENT|PF_EO_NEVER_UPDATE;
                refresh();
                return;
            }
            ui->start=ui->end=p;
            ui->hot=grip;
            ui->hover=-1;
            ui->drag=change;
            if (scaling(grip)) ui->drag.from=ui->drag.to={1,0};
            else {
                auto a=view().toLayer(p),o=view().toLayer(ui->tool.pivot);
                ui->drag.from=ui->drag.to={a.x-o.x,a.y-o.y};
            }
            click.send_drag=true;
        } else if (type==PF_Event_DRAG && ui->drag.grip!=Grip::none) {
            bool snap=click.modifiers&PF_Mod_SHIFT_KEY;
            auto& tool=ui->tool;
            auto& drag=ui->drag;
            p=tool.constrain(ui->hot,ui->start,p);
            if (scaling(drag.grip)) {
                drag.to.x=tool.scale(ui->start,p,snap,drag.grip);
                ui->end=tool.scalePoint(drag.grip,drag.to.x);
            } else if (drag.grip==Grip::move || std::hypot(p.x-tool.pivot.x,p.y-tool.pivot.y)>10*tool.unit) {
                auto b=view().toLayer(p),o=view().toLayer(tool.pivot);
                Vec2 target{b.x-o.x,b.y-o.y};
                if (drag.grip==Grip::rotate) {
                    drag.rotateTo(target,snap);
                    ui->end=view().project({o.x+drag.to.x,o.y+drag.to.y});
                } else {
                    drag.to=target;
                    ui->end=p;
                }
            }
            if (click.last_time) {
                auto change=drag;
                bool moved=ui->moved(),center=ui->hot==Grip::scale;
                if (moved) {
                    panel->editBone(change);
                    ui->cancel(); // The queued edit now owns the preview until the write completes.
                } else cancel();
                if (!moved && center) {
                    int hit=ui->cycle(p);
                    if (hit>=0) choose({ui->handles[hit].target},false);
                }
            } else {
                click.send_drag=true;
                if (ui->moved()) {
                    auto last=ui->live.get();
                    if (last && last->change.to.x==drag.to.x && last->change.to.y==drag.to.y &&
                        last->change.turns==drag.turns) {
                        // A stationary or snapped pointer can generate many drag events.
                        // Leave the outstanding composition refresh alone.
                        e.evt_out_flags|=PF_EO_HANDLED_EVENT;
                        return;
                    }
                    ui->live=panel->previewBone(drag);
                    rerender();
                } else if (ui->live) {
                    ui->live.reset();
                    rerender();
                }
            }
        } else if (type==PF_Event_DRAG && ui->dragging) {
            click.send_drag=!click.last_time;
            if (!click.last_time && p.x==ui->end.x && p.y==ui->end.y) {
                e.evt_out_flags|=PF_EO_HANDLED_EVENT|PF_EO_NEVER_UPDATE;
                return;
            }
            ui->end=p;
            if (click.last_time) {
                ui->dragging=false;
                auto targets=ui->inside(ui->start,p);
                if (!ui->toggleBox || !targets.empty()) choose(std::move(targets),ui->toggleBox);
            }
        } else if (type==PF_Event_DO_CLICK) {
            ui->hover=ui->cycle(p);
            if (ui->hover<0) {
                if (!selection.empty()) choose({},false);
                return;
            }
            choose({ui->handles[ui->hover].target},click.modifiers&PF_Mod_CMD_CTRL_KEY);
        } else return;
    } else return;
    e.evt_out_flags|=PF_EO_HANDLED_EVENT;
    if (!(e.evt_out_flags&PF_EO_ALWAYS_UPDATE)) e.evt_out_flags|=PF_EO_NEVER_UPDATE;
    refresh();
} catch (const NoProjection&) {
    auto ui=reinterpret_cast<Overlay*>((*e.contextH)->plugin_state[0]);
    if (!ui) return;
    if (ui->live) {
        out.out_flags|=PF_OutFlag_FORCE_RERENDER;
        e.evt_out_flags|=PF_EO_ALWAYS_UPDATE;
    }
    ui->cancel();
    ui->leaveSlots();
    ui->handles.clear();
    ui->tool={};
}
}
