#pragma once

namespace sae {
// Selected once at host startup, before any worker evaluates a source.
enum class Language { chinese,english };
inline Language language=Language::chinese;
template<class Char>
const Char* tr(const Char* zh,const Char* en) {
    return language==Language::english?en:zh;
}
}
