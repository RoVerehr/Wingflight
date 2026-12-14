#pragma once
#include "stunt_flight.hpp"

namespace wingflight::stunt {
// Sample actual pointing direction, independent of strafe, TDM or the actor's
// delayed lean. Raw vertical look is needed only at the camera's pitch limit.
struct Look {
    bool tap{};
    float mouseUp{},stickUp{};
};
class Gestures {
    float lastYaw_{},turn_{},idle_{},pending_{},yawRate_{};
    float lastElevation_{},raised_{},extra_{},recentUp_{};
    bool primed_{},locked_{};
public:
    void reset(){*this={};}
    Input read(Look look,float yaw,float pitch,float dt,bool sprinting,bool jump,
               bool spread,bool active,bool pulling){
        if(!sprinting||!(dt>0)||dt>.1f||!std::isfinite(yaw)||!std::isfinite(pitch)){
            reset();return {};
        }
        const float elevation=-pitch/degree;
        const float dx=primed_?std::remainder(yaw-lastYaw_,tau)/degree:0;
        const float from=primed_?lastElevation_:elevation;
        primed_=true;lastYaw_=yaw;lastElevation_=elevation;
        if(std::abs(dx)>54.f){turn_=pending_=yawRate_=0;}
        else{
            // The tap consumes the direction gesture. Keep tracking signed
            // camera speed independently through the entire manoeuvre.
            const float rate=dx/std::max(dt,.00001f);
            yawRate_=std::lerp(yawRate_,rate,1.f-std::exp(-dt/.090f));
            if(std::abs(dx)>.08f&&dx*turn_<0)turn_=0;
            turn_=turn_*std::exp(-dt/.115f)+dx;
        }
        idle_=std::abs(dx)>.02f?0.f:idle_+dt;
        if(idle_>.115f)turn_=0;
        if(!jump||elevation<28.f){locked_=false;raised_=extra_=recentUp_=0;}
        if(active){
            // Committed rolls need no held buttons. During a loop the player
            // retains control by holding Jump. Centre the camera to see the
            // recovery without aborting it. A tap near the top picks a side.
            pending_=0;
            if(!pulling)return {false,0,0,yawRate_};
            const float side=look.tap&&std::abs(turn_)>=1.f?std::copysign(1.f,turn_):0;
            return {jump||side!=0,side,jump?1.f:0.f};
        }
        if(look.tap)pending_=.255f;
        if(pending_>0){
            pending_=std::max(0.f,pending_-dt);
            if(std::abs(turn_)>=1.20f){
                const float side=std::copysign(1.f,turn_);
                turn_=pending_=0;raised_=extra_=recentUp_=0;
                return {true,side,0.f,yawRate_};
            }
        }
        if(locked_||!jump)return {};
        if(elevation<40.f){raised_=extra_=recentUp_=0;return {};}
        // Count only the additional motion above 40 degrees. Reaching an
        // already-high static look on a fresh Jump cannot trigger a loop.
        float rise=elevation-std::max(from,40.f);
        float push=from>=40.f?std::clamp(look.mouseUp,-180.f,180.f)+
            std::clamp(look.stickUp,-1.f,1.f)*330.f*dt:0.f;
        if(rise<-.4f||push<-3.f)raised_=extra_=recentUp_=0;
        if(rise>.01f||push>0)recentUp_=.23f;
        else recentUp_=std::max(0.f,recentUp_-dt);
        if(recentUp_<=0){raised_=extra_=0;return {};}
        raised_=std::clamp(raised_+rise,0.f,45.f);
        extra_=std::clamp(extra_+push,0.f,300.f);
        if(spread&&pending_<=0&&((elevation>=50.f&&raised_>=8.f)||extra_>=58.f)){
            locked_=true;raised_=extra_=recentUp_=0;
            return {true,0,1.f};
        }
        return {};
    }
};
}
