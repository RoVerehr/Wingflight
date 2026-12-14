#pragma once
#include <algorithm>
#include <cmath>

namespace wingflight::pose {
// Clockwise in the actor's horizontal plane. The last quadrant wraps left -> forward.
enum class Cardinal : unsigned {forward, right, back, left};
struct DirectionPair {
    Cardinal first{Cardinal::forward}, second{Cardinal::right};
    float fraction{};
};
inline DirectionPair flightDirection(float right,float forward) {
    constexpr float quadrant=1.570796326795f;
    float angle=std::atan2(right,forward)/quadrant;
    if(angle<0)angle+=4;
    const unsigned sector=static_cast<unsigned>(angle);
    return {static_cast<Cardinal>(sector%4),static_cast<Cardinal>((sector+1)%4),angle-sector};
}
// Actor-space stick intent is the small anticipation before the actual
// travel drives the full pose. A zero cruise speed keeps legacy blending.
struct TravelInput {
    float right{},forward{},cruiseSpeed{};
};
inline float bankInput(float yawDelta,float sideInput,bool directional) {
    if(!directional)return yawDelta+sideInput*.5f;
    // A/D is translation. The directional animation supplies the lateral lean.
    return std::abs(sideInput)>.001f?0.f:yawDelta;
}
}

