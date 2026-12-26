#pragma once
#include "sae/engine.h"

// Two UVs on the same page, a point, an event, skin overrides and a moving root.
inline sae::Asset fixture() {
    std::string json=R"({
"skeleton":{"spine":"4.2.43","width":40,"height":20},
"bones":[{"name":"root"},{"name":"joint","parent":"root","x":5,"y":2}],
"slots":[{"name":"shape","bone":"root","attachment":"tile"},{"name":"pin","bone":"joint"}],
"skins":[
{"name":"default","attachments":{
  "shape":{"tile":{"width":40,"height":20,"sequence":{"count":2,"digits":2}}},
  "pin":{"target":{"type":"point","x":3,"y":4,"rotation":30}}
}},
{"name":"red","attachments":{"shape":{"tile":{"path":"tile01","width":40,"height":20,"color":"ff0000ff"}}}},
{"name":"blue","attachments":{"shape":{"tile":{"path":"tile02","width":40,"height":20,"color":"0000ffff"}}}}
],
"events":{"beat":{"audio":"sfx/beat.wav"}},
"animations":{
  "move":{
    "bones":{"root":{"translate":[{},{"time":1,"x":10}]}},
    "attachments":{"default":{"shape":{"tile":{"sequence":[{"index":0},{"time":0.5,"index":1}]}}}},
    "events":[{"time":0.3,"name":"beat","int":-7,"float":0.125,"string":"鼓","volume":0.75,"balance":-0.5}]
  },
  "idle":{"bones":{"root":{"rotate":[{},{"time":1,"value":90}]}}}
}})";
    sae::Asset a;
    a.header={sae::Version::v42,"4.2.43",false};
    a.bytes.assign(json.begin(),json.end());
    a.bytes.push_back(0);
    a.regions={{"tile01",0,0,0,1,1,1,1},{"tile02",0,1,0,1,1,1,1}};
    a.textures.push_back({{},2,1,false,{255,50,20,255,20,50,255,255}});
    return a;
}

inline sae::Asset mipFixture() {
    auto a=fixture();
    a.regions={{"tile01",0,0,0,64,64,64,64},{"tile02",0,64,0,64,64,64,64}};
    auto& t=a.textures[0];
    t.width=128;t.height=64;t.rgba.clear();
    for (int y=0;y<64;++y) for (int x=0;x<128;++x) {
        if (x>=64) t.rgba.insert(t.rgba.end(),{0,255,0,255});
        else if ((x+y)%2) t.rgba.insert(t.rgba.end(),{255,0,0,255});
        else t.rgba.insert(t.rgba.end(),{0,0,255,0});
    }
    sae::buildMipmaps(a);
    return a;
}

inline std::string springJson(sae::Version version,const std::string& tag) {
    using sae::Version;
    return R"({"skeleton":{"spine":")"+tag+R"("},
        "bones":[{"name":"root"},{"name":"spring","parent":"root","length":30}],
        ")"+(version==Version::v42?"physics":"constraints")+R"(":[
          {"name":"follow","type":"physics","bone":"spring","x":1,"rotate":1,"inertia":0.8,"fps":120,"damping":0.95}],
        "slots":[{"name":"tile","bone":"spring","attachment":"tile01"}],
        "skins":[{"name":"default","attachments":{"tile":{"tile01":{"width":20,"height":12}}}}],
        "animations":{
          "through":{"bones":{"root":{"translate":[{},{"time":0.48333333,"x":29,"curve":"stepped"},
              {"time":0.5,"x":90},{"time":1.5,"x":150}]}}},
          "travel":{"bones":{"root":{"translate":[{},{"time":2,"x":120}]}}},
          "shift":{"bones":{"root":{"translate":[{"x":90},{"time":1,"x":150}]}}},
          "turn":{"bones":{"root":{"rotate":[{"value":70},{"time":1,"value":70}]}}},
          "jump":{"bones":{"root":{"translate":[{"x":60},{"time":1,"x":60}]}}}
        }})";
}

inline void keySpringCut(std::string& json) {
    const std::string shift="\"shift\":{",turn="\"turn\":{";
    json.insert(json.find(shift)+shift.size(),
        R"("physics":{"follow":{"mix":[{"value":0}],"reset":[{}]}},)");
    json.insert(json.find(turn)+turn.size(),
        R"("physics":{"follow":{"mix":[{"value":0.25}]}},)");
}
