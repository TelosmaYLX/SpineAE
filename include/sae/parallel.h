#pragma once
#ifdef __APPLE__
#include <dispatch/dispatch.h>
#else
#include <algorithm>
#include <execution>
#endif

namespace sae {
// Both calls join before returning. Jobs must be independent and non-throwing.
template<class Range,class Action>
void parallelForEach(const Range& range,Action action) {
#ifdef __APPLE__
    auto apply=[&](size_t i) { action(range[i]); };
    dispatch_apply_f(range.size(),DISPATCH_APPLY_AUTO,&apply,[](void* context,size_t i) {
        (*static_cast<decltype(apply)*>(context))(i);
    });
#else
    std::for_each(std::execution::par,range.begin(),range.end(),action);
#endif
}
}
