#pragma once
#include <algorithm>
#include <cmath>
#include <string_view>
#include "brake_wing_keys.hpp"
#include "wing_maneuvers.hpp"

// Sprint brake from the Blender work file in "Wingflight - Brake Animation" (WF-066), exported to
// brake_wing_keys.hpp. After a sprint key release (or a reversal) the wings play
// the file's brake beat and settle beat into the hover loop, and the speed follows
// the beats:
//   - each beat is a fixed impulse (BrakeImpulse, SettleImpulse), spent frame by
//     frame in proportion to the tip travel squared, as the Blender panel computes;
//     between beats the speed holds;
//   - the brake beat repeats while the speed left is more than the settle impulse;
//     the repeated upstroke heads back to the brake beat's raised pose;
//   - a beat that starts already stopped (or drifting back) pushes nothing;
//   - the settle impulse is applied in full: what it overshoots carries the body
//     backward, easing to rest over ReboundSeconds.
// The speed is the speed along the flight path, so a dive or a climb stops with the
// same beats as level flight. The body keeps the sprint pose at the release and swings
// into the lean back with the brake beat, playing the body clip once from there;
// bodyDelay moves both later than the work file has them.
namespace wingflight::brake {
struct Settings { float brakeImpulse{7}, settleImpulse{6}, reboundSeconds{.8f}, bodyDelay{.12f}; };
// Allow the release pose to reach the authored preparation before the
// first push. The generated first key can be just 5 frames from release.
inline constexpr float entrySeconds=std::min(brake_keys::brakeStart,std::max(.18f,brake_keys::blendInSeconds));
inline constexpr float handoffSeconds=.15f;  // wing pose fade into the hover loop at the join
inline constexpr float bodyHandoffSeconds=.5f;  // body fade from the hover reference pose to the live flight pose
inline constexpr float cancelSeconds=.18f;   // wing fade when the player steers away
inline constexpr float bodyCancelSeconds=.3f;
inline constexpr float sprintPitchShare=.05f;  // the sprint's path pitch stays until this much of the lean back, then eases out by itself
inline constexpr float stoppedSpeed=.05f;
inline constexpr float clipRestartSeconds=.25f;  // a repeated brake beat plays the body clip again
// The body clip (Brake.hkx) starts when the lean back does: the last frame before bodyRise leaves 0.
inline constexpr float clipStart=[]{
    std::size_t i=0;
    while(i+1<brake_keys::bodyRise.size()&&brake_keys::bodyRise[i+1]<=0)++i;
    return static_cast<float>(i)/brake_keys::fps;
}();
// Latest the body may start: the lean back is full before a repeated beat and before the return to hover.
inline constexpr float maxBodyDelay=std::max(0.f,std::min({.3f,brake_keys::settleStart-brake_keys::bodyFull,brake_keys::body[1].seconds-brake_keys::bodyFull}));

// Cumulative impulse share of a beat at time t. table[k] is frame (start - 1 + k).
template<std::size_t N> float share(const std::array<float,N>& table,float start,float t){
    const float x=(t-start)*brake_keys::fps+1;
    if(!(x>0))return 0;
    if(x>=static_cast<float>(N-1))return 1;
    const auto i=static_cast<std::size_t>(x);
    return std::lerp(table[i],table[i+1],x-static_cast<float>(i));
}
// Share of the brake body pose at time t. It stays in the sprint pose, then swings back
// with the push of the brake beat; after that, smoothstep between the exported keys.
inline float bodyShare(float t){
    const auto& k=brake_keys::body;
    if(t<brake_keys::bodyFull){
        const auto& rise=brake_keys::bodyRise;  // one key per frame, from the release
        const float x=std::max(0.f,t)*brake_keys::fps;
        const auto i=std::min(static_cast<std::size_t>(x),rise.size()-2);
        return std::lerp(rise[i],rise[i+1],std::min(1.f,x-static_cast<float>(i)));
    }
    if(t<=k.front().seconds)return k.front().brake;
    for(std::size_t i=1;i<k.size();++i)if(t<k[i].seconds){
        const float span=k[i].seconds-k[i-1].seconds;
        return std::lerp(k[i-1].brake,k[i].brake,steering::smooth(span>0?(t-k[i-1].seconds)/span:1.f));
    }
    return k.back().brake;
}
// Hover clip phase t seconds after the join, using the game's hover timing.
inline float hoverPhase(float sinceJoin,float down,float up,float downEnd){
    if(!(down>0&&up>0&&downEnd>0&&downEnd<1))return brake_keys::joinPhase;
    const float p=brake_keys::joinPhase;
    float c=p<downEnd?p/downEnd*down:down+(p-downEnd)/(1-downEnd)*up;
    c=std::fmod(c+std::max(0.f,sinceJoin),down+up);
    return c<down?c/down*downEnd:downEnd+(c-down)/up*(1-downEnd);
}
// Body-relative planar vector to world axes (right: x, forward: y); undoes steering::bodyInput.
inline steering::Planar toWorld(steering::Planar v,float heading){
    const float s=std::sin(heading),c=std::cos(heading);
    return {v.right*c+v.forward*s,v.forward*c-v.right*s};
}
inline legs::Quaternion conjugate(legs::Quaternion q){return {-q.x,-q.y,-q.z,q.w};}
inline const brake_keys::Track* wingTrack(std::string_view bone){
    for(const auto& t:brake_keys::wing)if(bone==t.bone)return &t;
    return nullptr;
}
inline legs::Quaternion keyAt(const brake_keys::Track& t,float seconds){
    const float x=std::clamp(seconds*brake_keys::fps,0.f,static_cast<float>(brake_keys::frames-1));
    const auto i=std::min(static_cast<std::size_t>(x),brake_keys::frames-2);
    return legs::blend(t.keys[i],t.keys[i+1],x-static_cast<float>(i));
}
// The bone's delta at time t. A repeated brake upstroke (retarget > 0) is turned
// toward the brake beat's raised pose instead of the settle beat's.
inline legs::Quaternion wingDelta(const brake_keys::Track& t,float seconds,float retarget){
    auto q=keyAt(t,seconds);
    if(retarget>0){
        const auto toBrakeTop=legs::multiply(keyAt(t,brake_keys::brakeStart),conjugate(keyAt(t,brake_keys::settleStart)));
        q=legs::multiply(legs::blend({},toBrakeTop,retarget),q);
    }
    return q;
}

struct Frame {
    bool owns{};          // the brake sets the velocity along the original travel this frame
    float speed{};        // signed speed along the original travel, m/s (negative: backward)
    float dirX{},dirY{},dirZ{};  // world unit direction of the original travel
    float time{-1};       // seconds on the exported timeline; < 0 shows no brake wings
    float weight{};       // wing pose share
    float retarget{};
    float powerPhase{-1}; // hover clip render phase while the brake runs; -1 none
    float basePhase{-1};  // hover clip phase the wing deltas are applied on
    float powerOffset{};  // render offset after the brake, caught up gradually
    steering::BodyAction body;
    bool sound{};         // a beat reached its sound mark
    bool showing()const{return time>=0&&weight>0;}
    bool ownsBody()const{return body.active();}
};

class Controller {
public:
    bool running()const{return running_;}
    // A stunt owns the heading but the pilot is still flying forward.
    // Preserve this edge for a W release during an inverted manoeuvre.
    void stuntForward(){*this={};hadCommand_=true;wasOpposed_=true;}
    // input: body-relative intent and travel (steering::bodyInput); vx, vy: observed world
    // horizontal velocity, m/s. hover*: the game's hover wingbeat timing for the handoff.
    // vz: observed vertical velocity; intentUp: vertical part of a sprint command that
    // follows the camera (input.intent then holds the horizontal part). heading: the actor
    // yaw input was made with; the body may turn while the brake runs.
    Frame update(float triggerPercent,const Settings& s,float bodyLean,steering::Input input,bool wasSprinting,
                 float vx,float vy,float sprintSpeed,float dt,float hoverDown,float hoverUp,float downEnd,float livePowerPhase,
                 float vz=0,float intentUp=0,float heading=0){
        Frame f;
        if(!std::isfinite(dt)||dt<0)dt=0;
        dt=std::min(dt,.1f);
        const float up=sprintSpeed>0?vz/sprintSpeed:0.f;
        const float planarCommand=std::hypot(input.intent.right,input.intent.forward);
        const float planarTravel=std::hypot(input.travel.right,input.travel.forward);
        const float command=std::hypot(planarCommand,intentUp);
        const float travel=std::hypot(planarTravel,up);
        const float dot=input.intent.right*input.travel.right+input.intent.forward*input.travel.forward+intentUp*up;
        const bool moving=command>.1f;
        const bool opposed=moving&&travel>.0001f&&dot<-.45f*command*travel;
        const bool request=(hadCommand_&&!moving)||(hadCommand_&&opposed&&!wasOpposed_);
        hadCommand_=moving;wasOpposed_=opposed;
        const float speed=std::hypot(std::hypot(vx,vy),vz);
        const auto intent=toWorld(input.intent,heading);
        const auto letGo=[&]{running_=false;fade_=bodyFade_=1;startRejoin(livePowerPhase);};
        // Set to zero during a brake: no beat could take the speed away any more.
        if(running_&&!(s.brakeImpulse>0))letGo();
        if(running_&&moving){
            // Steering anywhere but against the original travel lets go; a held
            // reversal finishes the brake before accelerating the other way. Out of a
            // dive, the reversal may be level (back) or along the camera (sprint back).
            const float planarDot=intent.right*travelDirection_.right+intent.forward*travelDirection_.forward;
            const float pathDot=planarDot*pathLevel_+intentUp*dirZ_;
            if(planarDot>=-.45f*planarCommand&&pathDot>=-.45f*command)letGo();
        }
        if(!running_&&wasSprinting&&request&&travel>.0001f&&speed>.15f&&sprintSpeed>0&&
           speed/sprintSpeed>=triggerPercent*.01f&&s.brakeImpulse>0){
            entryPhase_=std::isfinite(livePowerPhase)&&livePowerPhase>=0&&livePowerPhase<1?livePowerPhase:brake_keys::joinPhase;
            running_=true;fade_=bodyFade_=0;time_=0;speed_=speed;dirX_=vx/speed;dirY_=vy/speed;dirZ_=vz/speed;
            pathLevel_=std::hypot(dirX_,dirY_);
            // Straight down there is no horizontal travel left to read the direction from.
            travelDirection_=planarTravel>.02f?toWorld({input.travel.right/planarTravel,input.travel.forward/planarTravel},heading):held_;
            repeat_=repeated_=false;beatMoving_=true;back_=0;reboundStart_=-1;rejoin_=false;
        }
        if(planarCommand>.01f)held_={intent.right/planarCommand,intent.forward/planarCommand};
        if(running_)return run(s,bodyLean,dt,hoverDown,hoverUp,downEnd,livePowerPhase);
        if(rejoin_){
            // After the brake the hover clip's render phase catches up with its own clock.
            const float advance=phaseDelta(livePowerPhase,lastLive_);lastLive_=livePowerPhase;
            offset_-=std::copysign(std::min(std::abs(offset_),.30f*advance),offset_);
            if(std::abs(offset_)<.0001f){offset_=0;rejoin_=false;}
            f.powerOffset=offset_;
        }
        if(fade_>0){
            // Cancelled: the flight takes the speed back; the pose fades where it is.
            fade_=std::max(0.f,fade_-dt/cancelSeconds);time_+=dt;
            f.time=time_;f.weight=last_.weight*steering::smooth(fade_);f.retarget=last_.retarget;f.basePhase=last_.basePhase;
        }
        if(bodyFade_>0){
            bodyFade_=std::max(0.f,bodyFade_-dt/bodyCancelSeconds);
            const float share=steering::smooth(bodyFade_);
            last_.body.clip+=dt;last_.body.clipFrom+=dt;
            f.body=last_.body;f.body.sprintPitch=false;
            f.body.brake*=share;f.body.hover*=share;f.body.hold*=share;
        }
        return f;
    }
private:
    Frame run(const Settings& s,float bodyLean,float dt,float down,float up,float downEnd,float live){
        using namespace brake_keys;
        Frame f;
        const float before=time_;
        time_+=dt;
        const float brakeImpulse=std::max(0.f,s.brakeImpulse),settleImpulse=std::max(0.f,s.settleImpulse);
        // After the last beat that pushes, a backward drift eases to rest.
        auto restAfter=[&](float end){
            if(speed_>=0&&speed_<stoppedSpeed)speed_=0;
            back_=std::min(0.f,speed_);reboundStart_=end;
        };
        // Brake beat (and its repeats).
        auto brakeBeat=[&](float a,float b){
            if(a<brakeStart&&b>=brakeStart)beatMoving_=speed_>stoppedSpeed;
            if(beatMoving_)speed_-=brakeImpulse*(share(brakeShare,brakeStart,b)-share(brakeShare,brakeStart,a));
            if(a<brakeSound&&b>=brakeSound&&beatMoving_)f.sound=true;
            if(a<brakeEnd&&b>=brakeEnd){
                // A beat below stoppedSpeed cannot consume any more velocity.
                repeat_=speed_>std::max(stoppedSpeed,settleImpulse);
                if(!repeat_&&speed_<=stoppedSpeed)restAfter(brakeEnd);  // the settle beat will not push
            }
        };
        brakeBeat(before,std::min(time_,settleStart));
        if(repeat_&&time_>=settleStart){
            time_=brakeStart+(time_-settleStart);
            repeat_=false;repeated_=true;
            brakeBeat(brakeStart-1e-6f,time_);
        }else if(!repeat_){
            if(before<settleStart&&time_>=settleStart)beatMoving_=speed_>stoppedSpeed;
            if(beatMoving_)speed_-=settleImpulse*(share(settleShare,settleStart,time_)-share(settleShare,settleStart,before));
            if(before<settleSound&&time_>=settleSound&&beatMoving_)f.sound=true;
            if(before<settleEnd&&time_>=settleEnd&&beatMoving_)restAfter(settleEnd);
            if(reboundStart_>=0&&time_>reboundStart_&&back_<0){
                const float t=(time_-reboundStart_)/std::max(.01f,s.reboundSeconds);
                speed_=t<1?back_*(1-steering::smooth(t)):0.f;
            }
        }
        const float t=time_;
        f.owns=true;f.speed=speed_;f.dirX=dirX_;f.dirY=dirY_;f.dirZ=dirZ_;f.time=t;
        f.retarget=repeat_&&t>brakeEnd?steering::smooth((t-brakeEnd)/(settleStart-brakeEnd)):0.f;
        const float out=t>join?1-steering::smooth((t-join)/handoffSeconds):1.f;
        const float bodyOut=t>join?1-steering::smooth((t-join)/bodyHandoffSeconds):1.f;
        f.weight=steering::smooth(t/entrySeconds)*out;
        // Keep the outgoing power pose under the blend. The incoming deltas
        // always use the authored reference, even while the live clock moves.
        f.powerPhase=t<entrySeconds?entryPhase_:hoverPhase(t-join,down,up,downEnd);
        f.basePhase=t>join?f.powerPhase:joinPhase;
        // Repeated beats rewind the wing timeline; the body keeps holding the brake pose.
        const float delay=std::isfinite(s.bodyDelay)?std::clamp(s.bodyDelay,0.f,maxBodyDelay):0.f;
        const float full=bodyFull+delay,bodyTime=repeated_?std::max(t,full):t;
        // The game's own graph stands the body up at the release. Until the lean back is
        // full, blend from the sprint pose that was showing; after it, toward hover.
        const bool rising=bodyTime<full;
        f.body.hold=rising?1.f:0.f;
        f.body.brake=bodyShare(rising?bodyTime-delay:bodyTime)*bodyOut;
        f.body.hover=rising?0.f:bodyOut;
        f.body.lean=bodyLean;
        f.body.sprintPitch=rising&&f.body.brake<sprintPitchShare;
        const float start=clipStart+delay,restart=std::max(brakeStart,start);
        f.body.clip=f.body.clipFrom=std::max(0.f,t-start);
        if(repeated_&&t<restart+clipRestartSeconds){
            // The wing timeline went back from the settle beat to the brake beat; the
            // body's earlier play runs on underneath while the new push takes over.
            f.body.clipFrom=std::max(0.f,t-start+settleStart-brakeStart);
            f.body.clipMix=steering::smooth((t-restart)/clipRestartSeconds);
        }
        const bool reboundDone=back_>=0||t>=reboundStart_+std::max(.01f,s.reboundSeconds);
        if(t>=join+std::max(handoffSeconds,bodyHandoffSeconds)&&reboundDone){
            running_=false;
            last_=f;startRejoin(live);
            f.powerPhase=-1;f.powerOffset=offset_;  // this frame already renders through the offset
            return f;
        }
        last_=f;
        return f;
    }
    void startRejoin(float live){
        rejoin_=last_.powerPhase>=0;lastLive_=live;
        offset_=rejoin_?std::remainder(last_.powerPhase-live,1.f):0.f;
    }
    static float phaseDelta(float now,float before){
        float d=now-before;
        if(d<-.5f)d+=1;
        return d>=0&&d<.5f?d:0;
    }
    steering::Planar travelDirection_{},held_{0,1};  // world axes
    Frame last_{};
    float entryPhase_{},time_{},speed_{},dirX_{},dirY_{},dirZ_{},pathLevel_{1},back_{},reboundStart_{-1},fade_{},bodyFade_{},offset_{},lastLive_{};
    bool running_{},repeat_{},repeated_{},beatMoving_{},rejoin_{},hadCommand_{},wasOpposed_{};
};
}
