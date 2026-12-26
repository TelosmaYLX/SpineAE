#pragma once
#include "sae/engine.h"
#include <string>

// Every pair occupies its own four-pixel cell. The texture is opaque white.
// Dark blue (0.2,0.4,0.6) underneath orange (0.8,0.4,0.2).
inline constexpr const char* blendNames[]={
    "normal","additive","multiply","multiply2","screen","darken","lighten","subtract",
    "exclusion","linearBurn","darkerColor","colorBurn","lighterColor","colorDodge",
    "overlay","softLight","hardLight","vividLight","linearLight","pinLight","hardMix",
    "difference","divide","hue","saturation","color","luminosity","hidden"
};
inline constexpr int blendWidth=4*int(sizeof(blendNames)/sizeof(*blendNames));
inline sae::Asset blendFixture() {
    std::string slots,skin;
    int x=2;
    for (auto name:blendNames) {
        for (bool upper:{false,true}) {
            std::string id=(upper?"top":"base")+std::string(name);
            if (!slots.empty()) { slots+=","; skin+=","; }
            slots+=R"({"name":")"+id+R"(","bone":"root","groups":["all"],"attachment":"tile","color":")"
                +(upper?"cc6633ff":"336699ff")+R"(","blend":")"+(upper?name:"normal")+R"("})";
            skin+="\""+id+R"(":{"tile":{"width":4,"height":4,"x":)"+std::to_string(x)+R"(,"y":2}})";
        }
        x+=4;
    }
    std::string json=R"({"skeleton":{"spine":"5.0.00"},"bones":[{"name":"root"}],
        "groups":[{"name":"all","combine":true}],"slots":[)"+slots+R"(],
        "skins":[{"name":"default","attachments":{)"+skin+"}}]}";
    sae::Asset a;
    a.header={sae::Version::v50,"5.0.00",false};
    a.bytes.assign(json.begin(),json.end());
    a.bytes.push_back(0);
    a.regions={{"tile",0,0,0,1,1,1,1}};
    a.textures.push_back({{},1,1,false,{255,255,255,255}});
    return a;
}
