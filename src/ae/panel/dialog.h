#pragma once
#include "model/console.h"
#include "model/labels.h"
#include "shared/window.h"
#ifdef _WIN32
#include "panel/popup.h"
#endif

namespace sae::ae::panel {
#ifdef _WIN32
struct Dialog {
    HWND window{},hot{};
    HFONT font{},heading{};
    HBRUSH background=CreateSolidBrush(theme::surface);
    int dpi=96;
    std::wstring title;
    enum class Field : UINT_PTR { button,close,choice,check,radio };
    virtual ~Dialog();
    int px(int n) const {return MulDiv(n,dpi,96);}
    void style(HWND,Field);
    HWND add(const wchar_t* cls,int id,const std::wstring&,DWORD style,int x,int y,int w,int h);
    void label(int id,const std::wstring&,int x,int y,int width);
    void button(int id,const wchar_t*,int x,int y,int width);
    HWND combo(int id,int x,int y,int width);
    void setup(HWND,const wchar_t* caption,int width,int height);
    static constexpr int header=44;
    RECT rail{};
    int first=0,pageLines=0,limit=0;
    virtual void scroll(int) {}
    virtual void init(HWND)=0;
    virtual void command(int,int)=0;
    INT_PTR show(HWND owner);
private:
    int wheel=0,grab=-1;
    RECT thumb() const;
    bool input(UINT,WPARAM,LPARAM);
    void drawContent(HDC);
    void draw(HDC);
    void drawField(HWND,HDC,Field);
    static LRESULT CALLBACK field(HWND,UINT,WPARAM,LPARAM,UINT_PTR,DWORD_PTR);
    static INT_PTR CALLBACK proc(HWND,UINT,WPARAM,LPARAM);
};

#endif

enum class SlotTextureAction { cancel, bindLayer, importFile, createComp, restore };
struct SlotTextureResult {
    SlotTextureAction action=SlotTextureAction::cancel;
    int layerId=0;
    fs::path importPath;
    int width=512,height=512;
    int textureMode=SA_INHERIT;
    bool hideLayer=true;
    bool includeReference=true;
    bool openComp=true;
};
using PickTextureFile=std::function<fs::path(NativeWindow)>;
std::wstring textureLayerLabel(int number,const std::wstring& name);
SlotTextureResult editSlotTexture(NativeWindow,const SlotTextureInfo&,const PickTextureFile& pickFile={});
bool editLayerName(NativeWindow,std::wstring&);
bool confirmClear(NativeWindow);
void missingSplit(NativeWindow);
void wrongJson(NativeWindow);
bool fileReport(NativeWindow,const std::wstring&,const wchar_t* action=nullptr);
void textureReport(NativeWindow,const std::wstring&);
void showError(NativeWindow,const std::wstring&);
}
