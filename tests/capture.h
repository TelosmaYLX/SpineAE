#pragma once
static std::vector<uint8_t> capture(HWND root,fs::path dest={},HWND popup=nullptr) {
    RECT r{};
    if (GetWindowLongW(root,GWL_STYLE)&WS_CAPTION) { GetWindowRect(root,&r);r.right-=r.left;r.bottom-=r.top; }
    else GetClientRect(root,&r);
    RECT primary{},drop{},both{};
    if (popup) {
        GetWindowRect(root,&primary);GetWindowRect(popup,&drop);
        UnionRect(&both,&primary,&drop);
        r.right=both.right-both.left;r.bottom=both.bottom-both.top;
    }
    int w=r.right,h=r.bottom;
    HDC dc=CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader.biSize=sizeof(info.bmiHeader);
    info.bmiHeader.biWidth=w;info.bmiHeader.biHeight=-h;
    info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
    void* data=nullptr;
    auto bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&data,nullptr,0);
    CHECK(bitmap && data);
    auto old=SelectObject(dc,bitmap);
    if (popup) {
        RECT canvas{0,0,w,h};
        FillRect(dc,&canvas,HBRUSH(GetStockObject(DKGRAY_BRUSH)));
        SetViewportOrgEx(dc,primary.left-both.left,primary.top-both.top,nullptr);
    }
    SendMessageW(root,WM_PRINT,WPARAM(dc),PRF_ERASEBKGND|PRF_CLIENT|PRF_CHILDREN|
        ((GetWindowLongW(root,GWL_STYLE)&WS_CAPTION)?PRF_NONCLIENT:0));
    if (popup) {
        SetViewportOrgEx(dc,drop.left-both.left,drop.top-both.top,nullptr);
        SendMessageW(popup,WM_PRINTCLIENT,WPARAM(dc),PRF_CLIENT);
    }
    GdiFlush();
    std::vector<uint8_t> rgba(w*h*4);
    for (size_t i=0;i<rgba.size();i+=4) {
        auto* pixel=static_cast<uint8_t*>(data)+i;
        rgba[i]=pixel[2];rgba[i+1]=pixel[1];rgba[i+2]=pixel[0];rgba[i+3]=255;
    }
    SelectObject(dc,old);DeleteObject(bitmap);DeleteDC(dc);
    if (!dest.empty()) writePng(dest,w,h,rgba.data());
    return rgba;
}
