#pragma once
#include <shellapi.h>
#include <shlobj.h>

inline void dropFiles(HWND window,const std::vector<std::wstring>& files) {
    std::wstring names;
    for (auto& file:files) names+=file+L'\0';
    auto bytes=(names.size()+1)*sizeof(wchar_t);
    auto block=GlobalAlloc(GHND,sizeof(DROPFILES)+bytes);
    auto drop=static_cast<DROPFILES*>(GlobalLock(block));
    drop->pFiles=sizeof(DROPFILES);
    drop->fWide=TRUE;
    std::memcpy(drop+1,names.c_str(),bytes);
    GlobalUnlock(block);
    SendMessageW(window,WM_DROPFILES,WPARAM(block),0);
}
