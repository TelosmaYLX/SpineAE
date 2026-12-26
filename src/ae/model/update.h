#pragma once
#include "model/console.h"

namespace sae::ae {
enum class ReplaceMode { cancel, restart, keep };
enum class Change { action, duration, bone, point, skin, split, fixed, ik, slider, path, transform, texture };
struct Conflict {
    Change kind;
    Target old;
    double before=0,after=0;
    int choice=-1; // Keep the original reference until a replacement is chosen.
};
struct AssetUpdate {
    int added=0,pins=0;
    bool cycles=false,refresh=false;
    std::vector<Conflict> rows;
    std::map<Change,std::vector<Target>> options;
    AssetUpdate(const Binding& before,const Lanes&,const Rig&);
    // Rebinding keeps the editable null in place. Its current world transform
    // in skeleton coordinates is the new zero for additive offsets.
    static void rebaseControls(const Binding& before,Binding& next,const Timeline& controls,double at);
    // Work on copies. A rejected plan must never write into AE.
    void apply(const Binding& before,Binding& next,Lanes&) const;
};
}
