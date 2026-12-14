#pragma once
#include "lower_body_policy.hpp"

namespace wingflight::legs {
inline bool flightBankWanted(bool enabled,bool fullFlight,bool armed,bool armedEnabled,bool attacking,bool blocking) {
    return enabled&&fullFlight&&(!armed||armedEnabled)&&!attacking&&!blocking;
}
// Shared by armed and unarmed flight, with separate eligibility switches.
class FlightBankMotion {
public:
    void reset(){value_=filtered_=0;}
    // The yaw error stays small as the actor follows the camera. Map that
    // residual continuously to a share of the existing blend, reserving a
    // narrow neutral band for tiny camera corrections. The final smoothstep
    // still eases both the start and the end of a bank.
    static float turnShare(float turn){
        constexpr float radians=.01745329252f;
        constexpr float neutral=.5f*radians,full=8.f*radians;
        if(!std::isfinite(turn))return 0;
        const float x=std::clamp((std::abs(turn)-neutral)/(full-neutral),0.f,1.f);
        return std::copysign(x*(2-x),turn);
    }
    float update(float dt,float turn,bool wanted,float maximum,float seconds) {
        if(!std::isfinite(maximum)||maximum<=0){reset();return 0;}
        if(std::isfinite(dt)&&dt>0&&std::isfinite(seconds)&&seconds>0) {
            dt=std::min(dt,.1f);
            const float target=wanted?turnShare(turn):0.f;
            // Smooth individual mouse samples before the rate limit. The
            // existing limit still governs full turns and reversals.
            const float response=std::min(.06f,.16f*seconds);
            filtered_=target+(filtered_-target)*std::exp(-dt/response);
            if(std::abs(filtered_-target)<.0001f)filtered_=target;
            const float step=maximum*dt/seconds;
            value_+=std::clamp(maximum*filtered_-value_,-step,step);
        }
        const float phase=std::clamp(std::abs(value_)/maximum,0.0f,1.0f);
        return std::copysign(maximum*phase*phase*(3-2*phase),value_);
    }
private:
    float value_{},filtered_{};
};
inline Quaternion bankAroundAxis(Quaternion source,float degrees,float x,float y,float z) {
    const float length=std::sqrt(x*x+y*y+z*z);
    if(!std::isfinite(length)||length<0.00001f||!std::isfinite(degrees)){
        diagnostic::report("body.overlay-axis-invalid","retain source rotation",nullptr,
            !std::isfinite(degrees)?"degrees":"axis length",!std::isfinite(degrees)?degrees:length);return source;}
    const float half=degrees*0.00872664626f,s=std::sin(half)/length;
    return multiply({x*s,y*s,z*s,std::cos(half)},source);
}
}
