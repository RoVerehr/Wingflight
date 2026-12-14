#pragma once
#include <algorithm>
#include <cmath>

namespace RE { class PlayerCharacter; }
namespace wingflight {
class Wings;
namespace wake {
inline float ramp(float x){
    x=std::clamp(x,0.f,1.f);
    return x*x*(3-2*x);
}
// Ratios refer to the actor's configured sprint speed. A tight turn or a
// pull-up loads the wings even when airspeed is below dive speed.
inline float air(float ratio,float turn,float lift,float fold,float span,float glide){
    if(!std::isfinite(ratio+turn+lift+fold+span+glide))return 0;
    // Spread at the peak of a power stroke must not seed a vortex.
    const float visible=ramp((glide-.35f)/.55f)*ramp((span-1.3f)/1.8f)*(1-ramp(fold/.72f));
    const float energy=ramp((ratio-.63f)/.42f);
    return visible*energy*std::clamp(.31f+.54f*ramp((ratio-.98f)/.56f)+
        .52f*std::abs(turn)+.6f*std::max(0.f,lift),0.f,1.f);
}
// Distance in metres to the actual surface, evaluated independently for
// the body and each tip. Pressure from the body travels a little farther.
inline float skim(float speed,float height,bool body){
    if(!std::isfinite(speed+height)||height<-.85f)return 0;
    const float proximity=1-ramp((height-.06f)/(body?2.15f:2.00f));
    return proximity*ramp((speed-2.8f)/6.f)*(body?.8f:1.f);
}
inline constexpr unsigned segments=16,rings=10,puffs=7;
inline constexpr unsigned pieces=2*segments+3*(2*rings+puffs);
inline constexpr float interval=.035f;
}
void resetFlightEffects();
void updateFlightEffects(RE::PlayerCharacter*,Wings&,float dt,float cruise,
                         float vx,float vy,float vz,float fold,float glide,bool logging);
}
