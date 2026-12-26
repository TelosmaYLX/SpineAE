#pragma once
#include "sae/render.h"
#include <array>

namespace sae {
// Ordered, unique texture bindings for the draw list. A zero rectangle
// binds an ordinary resident page. Otherwise only that region needs pixels.
struct Bindings {
    using Key=std::array<int,5>;
    std::vector<Key> keys;
    std::vector<Material> materials;
    std::vector<std::shared_ptr<const Texture>> held;
    std::vector<const Texture*> pages;
    bool streamed=false;
    Bindings(const Plan&,const std::vector<Texture>&,size_t externalCount=0);
    void resolve(size_t slot);
    PageView view(size_t slot,const unsigned char* data) const {
        return pageView(*pages[slot],data,keys[slot][3]!=0);
    }
};
}
