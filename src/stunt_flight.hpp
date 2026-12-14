#pragma once
#include <algorithm>
#include <cmath>
#include "stunt_pose.hpp"

// Inertial sprint manoeuvres. Input is routed before the reversal brake.
// No movement of the camera, controller position, or native sprint flag.
namespace wingflight::stunt {
inline constexpr float pi=3.141592654f,tau=2*pi,degree=pi/180.f;
struct Input {
    bool held{};
    float side{},pull{};
    float yawRate{}; // filtered camera degrees per second, signed
};
struct Travel {float x{},y{},z{};};
enum class Result { none, roll, loop, reversed, stalled, released, blocked };
inline float smooth(float x) {
    x=std::clamp(x,0.f,1.f);
    return x*x*(3-2*x);
}
class Controller {
    enum class State { idle, roll, pull, righting, coast };
    State state_{};
    Result result_{};
    Pose pose_{};
    float age_{},phase_{},heading_{},angle_{},speed_{},strength_{},blocked_{};
    float pitchTime_{},exitPitch_{},initialWeight_{},startPitch_{};
    bool reverseExit_{};
    float exitHeading_{},yawShare_{};
    bool exitPending_{};
    float fade_{},fadeWeight_{};
    static constexpr float foldIn=.17f;
    // WF-080 exported body and wings over 1.06 to 3.08 s. Keep a single
    // advancing clock, even if the view stops or turns back mid-roll.
    static constexpr float rollSeconds=2.02f;
    float rollRate_{};
    static float targetRate(float along){
        constexpr float gentle=22.f,fast=80.f; // degrees per second
        const float drive=smooth((along-gentle)/(fast-gentle));
        return std::lerp(1.f/rollSeconds,1.12f,drive);
    }
    static float rollAngle(float u) {
        // Integral of the same velocity envelope as the art: accelerate as
        // the inner wing closes, then oppose the turn before full extension.
        auto integral=[](float t,float a,float b) {
            float x=std::clamp((t-a)/(b-a),0.f,1.f);
            return (b-a)*x*x*x*x*(2.5f-3*x+x*x)+std::max(0.f,t-b);
        };
        float t=1.06f+rollSeconds*u;
        return (integral(t,1.19f,1.91f)-integral(t,2.16f,2.89f))/.975f;
    }
    void coast(Result result) {
        state_=State::coast; result_=result;age_=0;
        initialWeight_=pose_.weight;
        angle_=std::remainder(angle_,tau);
        startPitch_=angle_;
    }
    void right(float dir) {
        // Change the reference heading and bank by pi together. The body
        // stays inverted in world space. Heading is undefined at vertical.
        heading_=std::remainder(heading_+pi,tau);
        angle_=pi-angle_;
        pose_={Clip::halfRoll,0,1,angle_/degree,-dir*180,dir,0,pose_.phase};
        state_=State::righting; age_=phase_=0;
    }
public:
    void reset(){*this={};}
    bool active()const{return state_!=State::idle;}
    bool rolling()const{return state_==State::roll;}
    bool ownsPath()const{return active()&&!rolling();}
    bool brakeTurn()const{return fade_>0&&reverseExit_;}
    // Never turn a fresh reversal back toward the old view by timeout.
    // Wait until the camera actually comes around before returning yaw.
    float handoffYaw(float view,float dt){
        if(!reverseExit_)return view;
        const float gap=std::remainder(view-exitHeading_,tau);
        if(std::abs(gap)<80*degree||yawShare_>0)yawShare_+=dt/.43f;
        if(yawShare_>=1.f){reverseExit_=false;return view;}
        return exitHeading_+smooth(yawShare_)*gap;
    }
    float handoffPitch(float view)const{
        return std::lerp(view,exitPitch_,smooth(pitchTime_/.95f));
    }
    // A roll is a pose over the existing flight solution. Banking does
    // not replace glide dynamics, dive bonuses, yaw or altitude control.
    void followRoll(float dt,Travel v,float yaw,float cruise){
        if(!rolling())return;
        const float plane=std::hypot(v.x,v.y);
        const float travel=plane>.01f?std::atan2(v.x,v.y):yaw;
        const float trust=smooth(plane/std::max(.1f,.22f*cruise));
        heading_=yaw+trust*std::remainder(travel-yaw,tau);
        phase_=std::min(1.f,phase_+dt*rollRate_);
        pose_.phase=phase_;
        pose_.bank=pose_.direction*360*std::clamp(rollAngle(phase_),0.f,1.f);
        pose_.pitch=std::atan2(v.z,plane)/degree;
        pose_.weight=smooth(phase_/.165f)*smooth((1-phase_)/.165f);
        if(phase_>=1){pose_.bank=0;result_=Result::roll;exitPending_=true;}
    }
    bool pulling()const{return state_==State::pull;}
    Result result()const{return result_;}
    float yaw()const{return heading_;}
    Pose pose(float actorYaw)const{
        Pose p=pose_;
        if(active()||fade_>0)p.yawOffset=std::remainder(actorYaw-heading_,tau)/degree;
        return p;
    }
    // A tap commits the roll direction. Subsequent view motion controls its
    // tempo. A pull tracks Jump, and a movement release always wins.
    bool route(Input input,bool eligible,bool sprinting,Travel measured,float fallbackYaw,float cruise,float dt){
        if(!eligible||!std::isfinite(dt)||!std::isfinite(fallbackYaw)||!std::isfinite(cruise)||cruise<=0){
            reset();return false;
        }
        pitchTime_=std::max(0.f,pitchTime_-std::clamp(dt,0.f,.1f));
        if(exitPending_){
            if(ownsPath()){
                pitchTime_=1.08f;exitPitch_=std::clamp(-angle_,-1.50f,1.50f);
                reverseExit_=result_==Result::reversed;
                exitHeading_=heading_;yawShare_=0;
            }
            state_=State::idle;pose_={};exitPending_=false;
        }
        if(!sprinting&&!active()&&fade_<=0){reverseExit_=false;pitchTime_=0;}
        bool side=std::abs(input.side)>.48f;
        const bool fresh=input.held&&(side||input.pull>.42f);
        if(active()&&!sprinting){
            if(pulling()&&std::cos(angle_)<0)right(-1);
            reverseExit_=state_==State::righting||result_==Result::reversed;
            exitHeading_=heading_;yawShare_=pitchTime_=0;
            state_=State::idle;result_=Result::released;
            fade_=.32f;fadeWeight_=pose_.weight;
        }
        if(fade_>0){
            fade_=std::max(0.f,fade_-dt);
            pose_.weight=fadeWeight_*smooth(fade_/.32f);
            if(fade_<=0){pose_={};reverseExit_=false;}
            return false;
        }
        if(rolling()){
            // Build angular momentum promptly and bleed it off more slowly.
            const float target=targetRate(input.yawRate*pose_.direction);
            const float response=target>rollRate_?.080f:.165f;
            rollRate_=std::lerp(rollRate_,target,1.f-std::exp(-std::max(0.f,dt)/response));
            return true;
        }
        if(active()){
            // A collision must not leave a hidden bank of entry energy. Do not
            // treat zero horizontal travel at the top of a climb as a hit.
            const float actual=std::hypot(measured.x,measured.y,measured.z);
            blocked_=actual<.18f*speed_&&speed_>cruise*.42f ? blocked_+dt : 0;
            if(blocked_>.16f){obstruct();return false;}
            return true;
        }
        if(!sprinting||!fresh)return false;
        const float plane=std::hypot(measured.x,measured.y);
        float speed=std::hypot(plane,measured.z);
        if(!std::isfinite(speed)||speed<.38f*cruise)return false;
        speed_=speed;angle_=std::atan2(measured.z,plane);
        heading_=plane>.08f*cruise?std::atan2(measured.x,measured.y):fallbackYaw;
        result_=Result::none;age_=phase_=blocked_=0;
        if(!side){reverseExit_=false;pitchTime_=0;}
        strength_=0;
        const float dir=input.side<0?-1.f:1.f;
        if(side)rollRate_=targetRate(input.yawRate*dir);
        state_=side?State::roll:State::pull;
        pose_={side?Clip::roll:Clip::loop,0,0,angle_/degree,0,side?dir:0};
        return true;
    }
    void obstruct(){
        if(active()){reset();result_=Result::blocked;}
    }
    Travel advance(Input input,float dt,float cruise,float gravity,float cap) {
        // Move in a fixed vertical plane. Only gravity changes potential into
        // kinetic energy. Lift changes direction without a speed bonus.
        if(!ownsPath()||!(dt>0)||!std::isfinite(dt))return {};
        dt=std::min(.1f,dt);
        const int pieces=std::max(1,static_cast<int>(std::ceil(dt*180.f)));
        const float h=dt/pieces;
        for(int i=0;i<pieces;++i){
            age_+=h;
            switch(state_){
            case State::pull:{
                const float pull=input.held?std::clamp(input.pull,0.f,1.f):0.f;
                strength_+=(pull-strength_)*(1-std::exp(-11*h));
                const float ratio=speed_/cruise;
                const bool chooseSide=input.held&&std::abs(input.side)>.48f;
                const bool released=pull<.23f;
                // Once the actual horizontal velocity has reversed, never
                // rewind through the vertical. Rebase the frame instead.
                const bool inverted=std::cos(angle_)<0;
                const bool stalled=(ratio<.69f&&angle_>0&&angle_<pi)||age_>7.2f;
                if(inverted&&(released||chooseSide||stalled)){
                    right(chooseSide&&input.side>0?1.f:-1.f);break;
                }
                if(released||stalled){
                    coast(stalled?Result::stalled:Result::released);break;
                }
                float lift=smooth((ratio-.5f)/.46f);
                float traction=std::clamp(gravity*2.12f/cruise+.44f,1.14f,2.2f);
                float turn=traction*strength_*lift*std::clamp(std::sqrt(ratio),.8f,1.31f);
                float curvature=turn-gravity*std::cos(angle_)/std::max(.1f,speed_);
                if(angle_>pi&&ratio<.82f)curvature=std::max(curvature,1.14f);
                angle_+=std::clamp(curvature,-2.3f,2.8f)*h;
                pose_.phase=std::clamp(angle_/tau,0.f,1.f);
                pose_.weight=smooth(age_/foldIn);
                if(angle_>=tau){angle_=0;coast(Result::loop);}
                break;
            }
            case State::righting:{
                phase_=std::min(1.f,age_/.96f);
                pose_.phase=phase_;
                pose_.bank=-pose_.direction*180.f*(1-smooth((phase_-.06f)/.78f));
                angle_-=gravity*std::cos(angle_)/std::max(.1f,speed_)*h*(1-smooth((phase_-.33f)/.4f));
                angle_+=std::clamp(-angle_*4.f,-1.8f,1.8f)*smooth((phase_-.46f)/.42f)*h;
                if(phase_>=1)coast(Result::reversed);
                break;
            }
            case State::coast:{
                const bool lost=result_==Result::stalled;
                const bool early=result_==Result::released;
                // A stalled wing first loses lift and dips. Time to rebuild
                // speed depends on the starting angle; no altitude rewind.
                const float span=lost?1.26f:early?.36f+std::abs(startPitch_)*.44f:.29f;
                float u=std::min(1.f,age_/span);
                float droop=lost?-.73f:early?-.20f:0.f;
                angle_=std::lerp(startPitch_,droop,smooth(u*1.32f))*(1-.68f*smooth((u-.76f)/.24f));
                const float enter=lost?std::max(initialWeight_,smooth(u/.20f)):initialWeight_;
                pose_.weight=enter*(1-smooth((u-.18f)/.82f));
                if(u>=1)exitPending_=true;
                break;
            }
            case State::roll:case State::idle:break;
            }
            speed_=std::clamp(speed_-(gravity*std::sin(angle_)+.016f*speed_)*h,.025f,std::max(cap,speed_));
            pose_.pitch=angle_/degree;
        }
        const float horizontal=std::cos(angle_)*speed_;
        return {horizontal*std::sin(heading_),horizontal*std::cos(heading_),speed_*std::sin(angle_)};
    }
};
}
