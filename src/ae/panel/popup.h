#pragma once
#include "shared/window.h"
#include <string>
#include <vector>

namespace sae::ae::panel {
std::vector<std::string> chooseSkeletons(NativeWindow parent,const std::vector<std::string>& names,bool allowAll);
#ifdef _WIN32
namespace theme {
constexpr COLORREF surface=RGB(43,43,43),title=RGB(36,36,36),field=RGB(31,31,31),rim=RGB(78,78,78),
    text=RGB(228,228,228),muted=RGB(172,172,172),blue=RGB(84,172,250),accent=RGB(36,109,174),
    hover=RGB(68,68,68),warning=RGB(243,181,105);
int scaledDpi(int dpi);
void buffered(HWND w);
HFONT font(int dpi,int size=14,int weight=FW_NORMAL);
void box(HDC,RECT,COLORREF fill,COLORREF edge,int radius=0);
void stroke(HDC,int x,int y,int u,int v,COLORREF,int width=1);
void roundWindow(HWND,int width,int height,int radius);
INT_PTR modal(HWND owner,DLGPROC proc,void* data);
}

void editMenu(HWND edit,LPARAM location);
struct Menu {
    struct Item { UINT flags;int id;std::wstring label; };
    std::vector<Item> items;
    void add(UINT flags,int id,const wchar_t* label) { items.push_back({flags,id,label?label:L""}); }
    static Menu choices(const std::vector<std::string>& names,int current);
    int show(HWND owner,POINT anchor,bool alignRight=false,int minWidth=0,int above=0) const;
};
#endif
}
