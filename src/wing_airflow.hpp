#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace wingflight::airflow {
// Bind once on player wings. Only rotate the outer joints. The shoulder,
// upper arm and forearm continue to follow the authored stroke exactly.
enum class Joint { none, wrist, finger, tip };
inline Joint joint(std::string_view name){
    if(!name.starts_with("NPC L")&&!name.starts_with("NPC R"))return Joint::none;
    const auto part=name.substr(5);
    if(part=="Hand")return Joint::wrist;
    if(part.size()!=8||!part.starts_with("Finger")||part[6]<'1'||part[6]>'4')return Joint::none;
    return part[7]=='1'?Joint::finger:part[7]=='2'?Joint::tip:Joint::none;
}

// In wing-root space the chest faces forward in hover and down in a sprint.
// Project the measured wrist displacement onto the current up direction.
// A changing torso pitch on its own must not count as a stroke.
struct Wrist { float y{},z{}; }; // shoulder-to-wrist unit vector components
struct Plane { float forwardY{1},forwardZ{}; };
inline Plane plane(float sprint){
    const float tilt=1.570796327f*std::clamp(sprint,0.f,1.f);
    return {std::cos(tilt),std::sin(tilt)};
}
inline float exposure(float fold,float brake,float stunt){
    const float u=std::clamp(fold/.68f,0.f,1.f);
    return (1-u*u*(3-2*u))*(1-std::clamp(brake,0.f,1.f))*(1-std::clamp(stunt,0.f,1.f));
}

class Motion {
    struct Side {
        Wrist previous{};
        bool primed{};
        float drag{},tipDrag{};
        std::array<float,3> bend{};
    };
    Side sides_[2]{};
    float time_{},pending_{},speed_{},turn_{},load_{},gain_{};
public:
    void reset(){*this={};}
    bool enabled()const{return gain_>0;}
    bool pending()const{return pending_>0;}

    // Advance once per player update. Several scene passes can display the
    // same frame. Only one may advance the wrist history.
    void update(float dt,float speedRatio,float turn,float load,float weight){
        if(!(weight>0)||!std::isfinite(weight)||!std::isfinite(speedRatio)||
           !std::isfinite(turn)||!std::isfinite(load)||!std::isfinite(dt)){
            reset();return;
        }
        if(!(dt>0))return;
        dt=std::min(.1f,dt);
        pending_=std::min(.1f,pending_+dt);
        const float follow=-std::expm1(-dt/.15f);
        speed_+=follow*(std::clamp(speedRatio,0.f,2.5f)-speed_);
        load_+=follow*(std::clamp(load,-1.f,1.f)-load_);
        turn_+=follow*(std::clamp(turn,-1.f,1.f)-turn_);
        gain_+=follow*(std::min(weight,1.f)-gain_);
        // The three harmonics have a common period of 20*pi.
        time_+=dt*(.82f+.22f*speed_);
        if(time_>=62.83185307f)time_-=62.83185307f;
    }

    void observe(Plane plane,Wrist left,Wrist right){
        if(!pending())return;
        const float dt=pending_;
        pending_=0;
        const float air=.22f+.78f*std::min(1.42f,speed_);
        for(int i=0;i<2;++i){
            auto& side=sides_[i];
            const float sign=i?1.f:-1.f;
            const Wrist now=i?right:left;
            if(!std::isfinite(now.y)||!std::isfinite(now.z)){side={};continue;}
            const float travel=(now.z-side.previous.z)*plane.forwardY-(now.y-side.previous.y)*plane.forwardZ;
            const float lag=side.primed?std::clamp(-travel/(dt*4.f),-1.f,1.f):0.f;
            side.previous=now;side.primed=true;
            side.drag+=(-std::expm1(-dt/.066f))*(lag-side.drag);
            side.tipDrag+=(-std::expm1(-dt/.074f))*(side.drag-side.tipDrag);
            // Pressure builds more on the outside of a turn. A small
            // asymmetric wave travels from the wrist to the distal joints.
            const float pressure=air*(.76f*load_-.44f*sign*turn_);
            for(int k=0;k<3;++k){
                const float t=time_-.066f*k;
                const float ripple=.64f*std::sin(3.6f*t+sign*.56f)+.28f*std::sin(7.1f*t+sign*1.1f)
                                  +.18f*std::sin(12.4f*t+sign*.7f);
                const float drag=std::lerp(side.drag,side.tipDrag,.5f*k);
                const float bend=std::clamp(pressure+air*ripple+1.08f*drag,-2.7f,2.7f);
                constexpr float shares[]{.48f,.30f,.22f};
                side.bend[k]=-sign*gain_*shares[k]*bend;
            }
        }
    }
    float degrees(int side,Joint joint)const{
        if(!side||joint==Joint::none)return 0;
        return sides_[side>0].bend[static_cast<unsigned>(joint)-1];
    }
};
}
