#include "shared/text.h"
#include <cstring>

namespace sae::ae {
void loadLanguage() {
    static const auto loaded=language=preferredLanguage();
}
void label(char* target,size_t capacity,std::string_view source,std::string_view fallback) {
    if (!capacity) return;
    auto name=platformText(source,capacity-1,fallback);
    if (name.empty() && !source.empty()) name=platformText("SpineAE error",capacity-1);
    std::memcpy(target,name.c_str(),name.size()+1);
}
}
