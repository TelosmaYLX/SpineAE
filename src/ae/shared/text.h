#pragma once
#include "model/language.h"
#include <string>
#include <string_view>
#include <cstdint>

#ifdef __OBJC__
@class NSString;
#endif

namespace sae::ae {
#ifdef _WIN32
inline constexpr wchar_t preferences[]=LR"(Software\SpineAE\Console)";
bool englishPF(unsigned codePage);
#elif defined(__OBJC__)
NSString* nsText(std::string_view);
NSString* nsText(std::wstring_view);
std::wstring wideText(NSString*);
#endif
Language preferredLanguage();
struct BakeOptions { bool workArea=false,simplify=true; };
BakeOptions bakeOptions();
bool autoImportMedia();
#ifdef __APPLE__
void savePreferences(BakeOptions,bool autoImport,Language);
#endif
void loadLanguage();
const char* pfText(const char* zh,const char* en);
std::wstring wide(std::string_view text);
std::string utf8(std::wstring_view text);
std::string platformText(std::string_view text,size_t maxBytes=SIZE_MAX,std::string_view fallback={},unsigned codePage=0);
void label(char* target,size_t capacity,std::string_view text,std::string_view fallback={});
}
