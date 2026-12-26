#include "shared/text.h"
#include <windows.h>
#include <algorithm>

namespace sae::ae {
BakeOptions bakeOptions() {
    BakeOptions options;
    auto read=[](const wchar_t* key,bool& enabled) {
        DWORD value=0,size=sizeof(value);
        if (RegGetValueW(HKEY_CURRENT_USER,preferences,key,RRF_RT_REG_DWORD,nullptr,&value,&size)==ERROR_SUCCESS)
            enabled=value!=0;
    };
    read(L"BakeWorkArea",options.workArea);
    read(L"SimplifyBake",options.simplify);
    return options;
}
bool autoImportMedia() {
    DWORD value=1,size=sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER,preferences,L"AutoImportMedia",RRF_RT_REG_DWORD,nullptr,&value,&size)==ERROR_SUCCESS)
        return value!=0;
    return true;
}
Language preferredLanguage() {
    DWORD value=0,size=sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER,preferences,L"Language",RRF_RT_REG_DWORD,nullptr,&value,&size)==ERROR_SUCCESS)
        return value?Language::english:Language::chinese;
    auto ui=GetUserDefaultUILanguage();
    return (ui==0x0804 || ui==0x1004) && (GetACP()==936 || GetACP()==CP_UTF8)
        ?Language::chinese:Language::english;
}
void loadLanguage() {
    static const auto loaded=language=preferredLanguage();
}
bool englishPF(unsigned codePage) {
    return language==Language::english || (codePage!=936 && codePage!=CP_UTF8);
}
const char* pfText(const char* zh,const char* en) {
    return englishPF(GetACP())?en:zh;
}
std::wstring wide(std::string_view s) {
    int size=MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),nullptr,0);
    std::wstring out(size,0);
    MultiByteToWideChar(CP_UTF8,0,s.data(),int(s.size()),out.data(),size);
    return out;
}
std::string utf8(std::wstring_view s) {
    int size=WideCharToMultiByte(CP_UTF8,0,s.data(),int(s.size()),nullptr,0,nullptr,nullptr);
    std::string out(size,0);
    WideCharToMultiByte(CP_UTF8,0,s.data(),int(s.size()),out.data(),size,nullptr,nullptr);
    return out;
}
// Legacy PF labels and menu choices use the Windows code page. Project data stays UTF-8.
std::string platformText(std::string_view text,size_t maxBytes,std::string_view fallback,unsigned codePage) {
    if (!codePage) codePage=GetACP();
    bool unicode=codePage==CP_UTF8 || codePage==54936;
    auto flags=unicode?0:WC_NO_BEST_FIT_CHARS;
    auto w=wide(text);
    auto n=std::min(w.size(),maxBytes);
    while (n) {
        if (IS_HIGH_SURROGATE(w[n-1])) { --n; continue; }
        int size=WideCharToMultiByte(codePage,flags,w.data(),int(n),nullptr,0,nullptr,nullptr);
        if (size_t(size)<=maxBytes) {
            std::string result(size,0);
            BOOL replaced=false;
            WideCharToMultiByte(codePage,flags,w.data(),int(n),result.data(),size,nullptr,unicode?nullptr:&replaced);
            if (replaced && !fallback.empty()) return platformText(fallback,maxBytes,{},codePage);
            return result;
        }
        --n;
    }
    return {};
}
void label(char* target,size_t capacity,std::string_view source,std::string_view fallback) {
    if (!capacity) return;
    auto name=platformText(source,capacity-1,fallback);
    if (name.empty() && !source.empty()) name=platformText("SpineAE error",capacity-1);
    std::memcpy(target,name.c_str(),name.size()+1);
}
}
