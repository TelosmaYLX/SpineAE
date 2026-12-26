#pragma once
#include "effect/effect.h"

namespace sae::ae::effect {
struct MotionSource {
    AEGP_LayerIDVal layer{};
    AEGP_TimeStamp stamp{};
};
uint64_t stateSerial(const PF_State&,const std::function<bool(const PF_State&)>& matches);
uint64_t stateSerial(const std::vector<PF_State>&,const std::function<bool(const PF_State&,const PF_State&)>& matches,
                     MotionSource motion={});
std::shared_ptr<const Binding> cachedBinding(SPBasicSuite*,std::string_view);
void prepareTextures(SPBasicSuite*,Frame&,const WorkingSpace&);
std::shared_ptr<Geometry> sampleGeometry(SPBasicSuite*,Frame&,const Timeline&,double time,const Transform&);
}
