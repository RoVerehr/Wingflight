#pragma once
#include <algorithm>
#include <cmath>

namespace wingflight::steering {
struct Settings {
    float forwardSweep{9},backwardSweep{22},sideHeight{8},sideAmplitude{20};
    float cruiseSide{20},brakeSpread{55},tipDrag{8},tipLag{.10f},response{.42f};
    float wingTwist{12},sideKick{40},outerLead{5};
    float brakeSpeed{70},brakeLean{20},brakeSeconds{.8f},brakeRebound{30},brakeGain{30};
    // Sprint brake from the Blender work file (WF-066): impulse per beat, m/s, and the
    // time to come to rest after the last beat overshoots. brakeSpread, brakeSeconds,
    // brakeRebound and brakeGain only drive the earlier single counterstroke, which the game no longer uses.
    float brakeImpulse{7},settleImpulse{6},brakeReboundSeconds{.8f};
    float brakeBodyDelay{.12f};  // the body's lean back and clip start this long after the work file's timing
};
struct Planar {float right{},forward{};};
struct Input {Planar intent,travel;};
inline Input bodyInput(float right,float forward,float cameraYaw,float actorYaw,float x,float y,float speed){
    if(!std::isfinite(x)||!std::isfinite(y)||!std::isfinite(right)||!std::isfinite(forward)||
        !std::isfinite(cameraYaw)||!std::isfinite(actorYaw)||!std::isfinite(speed)||speed<=0)return {};
    const float magnitude=std::max(1.f,std::hypot(right,forward));
    const float s=std::sin(cameraYaw-actorYaw),c=std::cos(cameraYaw-actorYaw);
    const float sa=std::sin(actorYaw),ca=std::cos(actorYaw);
    return {{(right*c+forward*s)/magnitude,(forward*c-right*s)/magnitude},
        {(x*ca-y*sa)/speed,(x*sa+y*ca)/speed}};
}
struct Pose {float sweep{},roll{},amplitude{},spread{},tipSweep{},tipRoll{};};
class Motion {
public:
    const Pose& pose() const {return pose_;}
    void update(const Settings& cfg,Input in,float dt,float power,float phase,float downEnd,bool sprintBrake,bool movement=false){
        if(!std::isfinite(dt)||dt<=0)return;
        const auto unit=[](float x){return std::clamp(x,-1.f,1.f);};
        const float push=unit(in.intent.forward-in.travel.forward),side=unit(in.intent.right-in.travel.right);
        const float speed=std::hypot(in.travel.right,in.travel.forward);
        const float brake=sprintBrake&&speed>.001f?std::clamp(speed-(in.intent.forward*in.travel.forward+
            in.intent.right*in.travel.right)/speed,0.f,1.f):0.f;
        const float travel=unit(in.travel.forward);
        const float steady=cfg.cruiseSide*.01f;
        const float lateral=unit(side+steady*unit(in.travel.right));
        // Braking forward flight opens and cups the wings before velocity reverses.
        const float heading=unit(.75f*in.intent.forward+.25f*travel);
        const float brakingForward=brake*std::max(0.f,travel);
        const float sweep=(heading<0?-heading*cfg.backwardSweep:-heading*cfg.forwardSweep);
        // Briefly aim the stroke plane into the requested thrust. Use the
        // actor-relative intent so a camera turn cannot swap the pushing wing.
        const float aim=movement?unit(in.intent.forward):0.f;
        const float pushSweep=aim>0?-aim*std::min(7.f,cfg.forwardSweep*.7f)
            :-aim*std::min(9.f,cfg.backwardSweep*.4f);
        const float pushSide=movement?unit(in.intent.right):0.f;
        const float targetSweep=sweep+(cfg.backwardSweep-sweep)*brakingForward+pushSweep;
        // React on this stroke, but make most of the adjustment during recovery.
        const float down=phase<downEnd?std::clamp(power,0.f,1.f):0.f;
        const float responseTime=movement?std::min(.16f,cfg.response):cfg.response;
        const float response=-std::expm1(-2.302585f*dt*(movement?1.f:1.f-.4f*down)/responseTime);
        const auto follow=[response](float& value,float target){value+=(target-value)*response;};
        follow(pose_.sweep,targetSweep);
        follow(pose_.roll,lateral*cfg.sideHeight*.5f+pushSide*std::min(3.5f,cfg.sideHeight*.4f));
        follow(pose_.amplitude,lateral*cfg.sideAmplitude*.005f+pushSide*std::min(.055f,cfg.sideAmplitude*.0025f));
        follow(pose_.spread,brake*cfg.brakeSpread*.01f);
        const float lag=-std::expm1(-2.302585f*dt/cfg.tipLag);
        pose_.tipSweep+=(-push*cfg.tipDrag-pose_.tipSweep)*lag;
        // The outer wing briefly resists a change in lateral inclination.
        delayedSide_+=(lateral-delayedSide_)*lag;
        follow(pose_.tipRoll,(delayedSide_-lateral)*cfg.tipDrag);
    }
private:
    Pose pose_{};
    float delayedSide_{};
};
}
