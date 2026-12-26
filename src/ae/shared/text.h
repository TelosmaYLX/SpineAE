#pragma once
#include "model/language.h"
#include <string>
#include <string_view>

namespace sae::ae {
inline constexpr wchar_t preferences[]=LR"(Software\SpineAE\Console)";
Language preferredLanguage();
struct BakeOptions { bool workArea=false,simplify=true; };
BakeOptions bakeOptions();
bool autoImportMedia();
void loadLanguage();
bool englishPF(unsigned codePage);
const char* pfText(const char* zh,const char* en);
std::wstring wide(std::string_view text);
std::string utf8(std::wstring_view text);
std::string platformText(std::string_view text,size_t maxBytes=SIZE_MAX,std::string_view fallback={},unsigned codePage=0);
void label(char* target,size_t capacity,std::string_view text,std::string_view fallback={});
}
