#import <Foundation/Foundation.h>
#include "shared/text.h"
#include <algorithm>

namespace sae::ae {
NSString* nsText(std::string_view text) {
    if (text.empty()) return @"";
    return [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding] ?: @"";
}
NSString* nsText(std::wstring_view text) {
    static_assert(sizeof(wchar_t)==4);
    if (text.empty()) return @"";
    return [[NSString alloc] initWithBytes:text.data() length:text.size()*sizeof(wchar_t)
                                 encoding:NSUTF32LittleEndianStringEncoding] ?: @"";
}
std::wstring wideText(NSString* text) {
    if (!text.length) return {};
    NSData* bytes=[text dataUsingEncoding:NSUTF32LittleEndianStringEncoding];
    if (!bytes.length) return {};
    return {static_cast<const wchar_t*>(bytes.bytes),bytes.length/sizeof(wchar_t)};
}
std::wstring wide(std::string_view text) { return wideText(nsText(text)); }
std::string utf8(std::wstring_view text) {
    NSData* bytes=[nsText(text) dataUsingEncoding:NSUTF8StringEncoding];
    if (!bytes.length) return {};
    return {static_cast<const char*>(bytes.bytes),bytes.length};
}

namespace {
NSString* const workAreaKey=@"SpineAE.BakeWorkArea";
NSString* const simplifyKey=@"SpineAE.SimplifyBake";
NSString* const autoImportKey=@"SpineAE.AutoImportMedia";
NSString* const languageKey=@"SpineAE.Language";
}
void savePreferences(BakeOptions options,bool autoImport,Language preferred) {
    auto prefs=NSUserDefaults.standardUserDefaults;
    [prefs setBool:options.workArea forKey:workAreaKey];
    [prefs setBool:options.simplify forKey:simplifyKey];
    [prefs setBool:autoImport forKey:autoImportKey];
    [prefs setInteger:int(preferred) forKey:languageKey];
}
BakeOptions bakeOptions() {
    BakeOptions options;
    auto prefs=NSUserDefaults.standardUserDefaults;
    if (NSNumber* area=[prefs objectForKey:workAreaKey]) options.workArea=area.boolValue;
    if (NSNumber* simplify=[prefs objectForKey:simplifyKey]) options.simplify=simplify.boolValue;
    return options;
}
bool autoImportMedia() {
    NSNumber* value=[NSUserDefaults.standardUserDefaults objectForKey:autoImportKey];
    return !value || value.boolValue;
}
Language preferredLanguage() {
    if (NSNumber* value=[NSUserDefaults.standardUserDefaults objectForKey:languageKey])
        return value.integerValue?Language::english:Language::chinese;
    return [NSLocale.preferredLanguages.firstObject hasPrefix:@"zh"]?Language::chinese:Language::english;
}
const char* pfText(const char* zh,const char* en) { return tr(zh,en); }
std::string platformText(std::string_view text,size_t maxBytes,std::string_view,unsigned) {
    auto n=std::min(text.size(),maxBytes);
    while (n && n<text.size() && (text[n]&0xc0)==0x80) --n;
    return std::string(text.substr(0,n));
}
}
