#pragma once
#include "wing_steering.hpp"
#include "armed_bank.hpp"
#include <cstdint>

namespace wingflight::steering {
inline float smooth(float t){
    t=std::clamp(t,0.f,1.f);return t*t*(3-2*t);
}
struct BodyAction {
    float hover{},brake{},lean{},rebound{};
    float hold{};        // share of the pose shown when the action began
    bool sprintPitch{};  // keep the sprint's path pitch and armed lean
    // Seconds into the brake clip, which plays once and holds its last frame. clipFrom is
    // the play before a repeated brake beat restarted it; clipMix goes from that to clip.
    float clip{},clipFrom{},clipMix{1};
    bool active()const{return hover>0||brake>0||rebound>0||hold>0;}
};
struct BrakeFrame {
    float progress{},strength{},weight{},speedLimit{-1},load{};
};
inline constexpr float brakePushStart=.20f,brakePushEnd=.74f,brakeHoldEnd=.86f;
inline constexpr float brakeRaiseSeconds=.12f;
inline float brakeLowPhase(float downEnd){return std::lerp(downEnd,1.f,.10f);}
inline float brakePushProgress(float progress){
    if(progress>=brakePushEnd)return 1.f;
    return smooth((progress-brakePushStart)/(brakePushEnd-brakePushStart));
}

// Model-space tip relative to its own shoulder, after the visual overlays.
struct BrakeTip {
    float forward{},height{},spread{},progress{-1},strokeWork{};
    std::uintptr_t model{};
    float weight{};
};
class BrakeSound {
public:
    bool update(bool start,bool braking,const BrakeTip& tip){
        pending_=braking&&(pending_||start);
        if(!pending_||tip.progress<brakePushStart)return false;
        if(tip.progress>=brakePushEnd){pending_=false;return false;}
        if(tip.weight<=.5f)return false;
        pending_=false;
        return true;
    }
private:
    bool pending_{};
};
inline float brakeWork(const BrakeTip& a,const BrakeTip& b){
    return std::max(0.f,a.height-b.height)+.3f*std::max(0.f,b.forward-a.forward);
}
// Measure the projected path length on the bound clip, including its configured
// amplitude and stroke plane. This converts visible tip travel to a speed budget.
template<class TipAt> float brakeTravel(TipAt tipAt){
    auto before=tipAt(brakePushStart);
    float total=0;
    for(int i=1;i<=16;++i){
        auto now=tipAt(std::lerp(brakePushStart,brakePushEnd,i/16.f));
        total+=brakeWork(before,now);
        before=now;
    }
    return total;
}
class BrakeMotion {
public:
    bool startsCounterstroke() const {return strokeStart_;}
    BrakeFrame update(const Settings& cfg,Input input,bool wasSprinting,float speed,float sprintSpeed,
                      float downstrokeSeconds,float dt,BrakeTip tip={}){
        strokeStart_=false;
        const float command=std::hypot(input.intent.right,input.intent.forward);
        const float travel=std::hypot(input.travel.right,input.travel.forward);
        const float dot=input.intent.right*input.travel.right+input.intent.forward*input.travel.forward;
        const bool moving=command>.1f;
        const bool opposed=moving&&travel>.0001f&&dot<-.45f*command*travel;
        const bool request=(hadCommand_&&!moving)||(hadCommand_&&opposed&&!wasOpposed_);
        hadCommand_=moving;
        wasOpposed_=opposed;
        if(!(dt>0&&std::isfinite(dt)&&std::isfinite(speed)&&sprintSpeed>0&&cfg.brakeSeconds>0&&
             downstrokeSeconds>0&&std::isfinite(downstrokeSeconds))){
            *this={};
            return {};
        }
        if(duration_>0&&moving){
            // Use the original travel direction after reaching zero: a held
            // reversal must finish its brake before accelerating the other way.
            const float originalDot=input.intent.right*direction_.right+input.intent.forward*direction_.forward;
            if(originalDot>=-.45f*command){
                cancelled_=last_;
                cancelled_.speedLimit=-1;cancelled_.load=0;
                fade_=1;
                duration_=0;
            }
        }
        const float ratio=speed/sprintSpeed;
        if(duration_<=0&&wasSprinting&&request&&travel>.0001f&&speed>.15f&&ratio>=cfg.brakeSpeed*.01f){
            direction_={input.travel.right/travel,input.travel.forward/travel};
            const float timeScale=cfg.brakeSeconds/.8f;
            pushSeconds_=downstrokeSeconds;
            holdSeconds_=std::clamp(.12f+.20f*ratio,.15f,.35f)*timeScale;
            settleSeconds_=.35f*timeScale;
            duration_=brakeRaiseSeconds+pushSeconds_+holdSeconds_+settleSeconds_;
            initialSpeed_=limit_=speed;
            spent_=0;previousTip_={};
            strength_=std::min(ratio,1.f);
            age_=0;
            fade_=0;
        }
        if(duration_>0){
            const float before=age_;
            age_=std::min(duration_,age_+dt);
            strokeStart_=before<brakeRaiseSeconds&&age_>=brakeRaiseSeconds;
            const auto frame=applyBrake(speed,before,tip);
            last_=frame;
            if(age_>=duration_)duration_=0;
            return frame;
        }
        if(fade_>0){
            fade_=std::max(0.f,fade_-dt/.18f);
            auto frame=cancelled_;
            frame.weight*=smooth(fade_);
            return frame;
        }
        return {};
    }
private:
    BrakeFrame applyBrake(float observed,float before,BrakeTip tip){
        const float pushEnd=brakeRaiseSeconds+pushSeconds_,holdEnd=pushEnd+holdSeconds_;
        const float dt=age_-before;
        const float previous=limit_;
        float speed=std::min(observed,previous);
        // Exact quadratic drag for a constant opening during this step. It is
        // already acting at release and remains continuous across stroke entry.
        const float exposed=std::clamp(tip.spread,0.f,1.f);
        const float aeroTime=std::max(0.f,std::min(age_,pushEnd)-std::min(before,pushEnd));
        speed/=1+.10f*exposed*speed*aeroTime;

        if(tip.model&&tip.model==previousTip_.model&&tip.progress>previousTip_.progress&&tip.strokeWork>.001f){
            // The tips can turn down just before the nominal stroke marker.
            // Count that movement, but not the preceding change of clip.
            const float from=std::max(.70f*brakePushStart,previousTip_.progress);
            const float to=std::min(brakePushEnd,tip.progress);
            if(to>from){
                const float work=brakeWork(previousTip_,tip)*(to-from)/(tip.progress-previousTip_.progress)/tip.strokeWork;
                const float fraction=std::min(1.f,work/std::max(.001f,1-spent_));
                speed-=std::max(0.f,speed-initialSpeed_*.10f)*fraction;
                spent_=std::min(1.f,spent_+work);
            }
        }
        previousTip_=tip;
        const float holdTime=std::max(0.f,std::min(age_,holdEnd)-std::max(before,pushEnd));
        speed*=std::exp(-4.6f*holdTime/holdSeconds_);
        if(age_+1e-6f>=holdEnd)speed=0;
        limit_=speed;
        const float load=dt>0?std::clamp((previous-speed)*pushSeconds_/(dt*initialSpeed_*1.25f),0.f,1.f):0.f;
        float progress;
        if(age_<brakeRaiseSeconds)progress=brakePushStart*age_/brakeRaiseSeconds;
        else if(age_<pushEnd)progress=std::lerp(brakePushStart,brakePushEnd,(age_-brakeRaiseSeconds)/pushSeconds_);
        else if(age_+1e-6f<holdEnd)progress=std::lerp(brakePushEnd,brakeHoldEnd,(age_-pushEnd)/holdSeconds_);
        else progress=std::lerp(brakeHoldEnd,1.f,std::clamp((age_-holdEnd)/settleSeconds_,0.f,1.f));
        return {progress,strength_,1,speed,load};
    }
    Planar direction_{};
    BrakeFrame last_{},cancelled_{};
    BrakeTip previousTip_{};
    float limit_{},spent_{};
    float duration_{},pushSeconds_{},holdSeconds_{},settleSeconds_{},age_{},initialSpeed_{},strength_{},fade_{};
    bool hadCommand_{},wasOpposed_{},strokeStart_{};
};

struct ManeuverPose {
    float side{},twist{},kick{},lead{},flare{},raise{},brakeSweep{},brakePitch{};
    float brakeProgress{-1},brakeStrength{};
    float brakePhase{},brakeStroke{},brakeGain{};
    float brakeHeldPhase{},recoveryAnchor{},recoveryCorrection{},powerPhaseOverride{-1},powerPhaseOffset{};
    BodyAction body;
    bool movement{};
    float insideWeight(int wing)const{return std::max(0.f,wing*side);}
    float outsideWeight(int wing)const{return std::max(0.f,-wing*side);}
    float samplePhase(int wing,float phase,bool power=false)const{
        if(power&&powerPhaseOverride>=0)return powerPhaseOverride;
        const float shifted=phase+(power?powerPhaseOffset:0)+outsideWeight(wing)*lead;
        return shifted-std::floor(shifted);
    }
    float amplitude(int wing,float base)const{return 1-wing*base+outsideWeight(wing)*kick;}
    float twistDegrees(int wing)const{return wing*twist*(insideWeight(wing)-outsideWeight(wing))*(1-brakeStroke);}
};
inline legs::Quaternion twistJoint(legs::Quaternion q,const ManeuverPose& p,int side,const std::array<float,3>& span){
    if(std::abs(p.twistDegrees(side))>.001f){
        // Local multiplication follows the animated forearm-to-wrist axis.
        q=legs::multiply(q,legs::bankAroundAxis({},p.twistDegrees(side),span[0],span[1],span[2]));
    }
    return q;
}
class Maneuvers {
public:
    void reset(){*this={};}
    // Flight and the live preview use the authored brake controller. Only the
    // historical offline comparison uses the counterstroke overload below.
    ManeuverPose updateFlight(const Settings& cfg,Input input,float turn,float dt,
                             float powerPhase,float fastPhase,float power,float fast,float downEnd,bool movement=false,
                             float descentSpread=0){
        auto result=updateImpl(cfg,input,turn,nullptr,dt,powerPhase,fastPhase,power,fast,downEnd,movement);
        // Render a fraction of the existing moving spread clip. Never seek or
        // slow the power clock, which also drives impulse, billing and sound.
        if(dt>0&&std::isfinite(dt)){
            const float target=std::isfinite(descentSpread)?std::clamp(descentSpread,0.f,.44f):0.f;
            const float seconds=target>descentSpread_?.14f:.10f;
            descentSpread_+=(target-descentSpread_)*-std::expm1(-std::min(dt,.1f)/seconds);
            if(descentSpread_<.0001f)descentSpread_=0;
        }
        result.flare=descentSpread_;
        return result;
    }
    ManeuverPose update(const Settings& cfg,Input input,float turn,BrakeFrame brake,float dt,
                       float powerPhase,float fastPhase,float power,float fast,float downEnd){
        return updateImpl(cfg,input,turn,&brake,dt,powerPhase,fastPhase,power,fast,downEnd,false);
    }
private:
    ManeuverPose updateImpl(const Settings& cfg,Input input,float turn,const BrakeFrame* legacy,float dt,
                        float powerPhase,float fastPhase,float power,float fast,float downEnd,bool movement){
        if(!(dt>0&&std::isfinite(dt)))return pose_;
        pose_.movement=movement;
        dt=std::min(dt,.1f);
        const bool quick=fast>power;
        const float phase=quick?fastPhase:powerPhase;
        const bool visible=std::max(power,fast)>.05f;
        const float advance=visible&&wasVisible_&&quick==wasQuick_?phaseDelta(phase,lastPhase_):0.f;
        if(wasVisible_&&!visible)kickAge_=1;
        lastPhase_=phase;wasVisible_=visible;wasQuick_=quick;
        const float down=phase<downEnd?std::sin(3.14159265f*phase/std::max(.01f,downEnd)):0;
        const float lateral=std::clamp(input.intent.right+turn,-1.f,1.f);
        const int direction=lateral>.12f?1:lateral<-.12f?-1:0;
        if(direction!=0&&direction!=lastSide_){kickAge_=0;lastSide_=direction;}
        if(std::abs(lateral)<.06f)lastSide_=0;
        kickAge_=std::min(1.f,kickAge_+advance);
        const float sideResponse=movement?std::min(.105f,cfg.response):cfg.response;
        pose_.side+=(lateral-pose_.side)*-std::expm1(-2.302585f*dt/sideResponse);
        // During a reversal, do not assign the new push to the previous outer wing.
        const float kick=pose_.side*lateral>0?cfg.sideKick*.01f*(1-smooth(kickAge_))*std::abs(lateral)*
            std::clamp(std::max(power,fast),0.f,1.f):0.f;
        pose_.kick=kick;
        pose_.twist=cfg.wingTwist*(.45f+.55f*down)*(1+2.5f*kick);
        pose_.lead=cfg.outerLead*.01f;
        pose_.body={};
        if(!legacy)return pose_;
        const auto& brake=*legacy;
        const float t=brake.progress,w=brake.weight;
        pose_.brakeProgress=w>0?t:-1.f;
        pose_.brakeStrength=brake.strength;
        const float push=brakePushProgress(t);
        const float recovery=smooth((t-brakeHoldEnd)/(1-brakeHoldEnd));
        const bool lifting=w>0&&t>=brakeHoldEnd;
        // Play the articulated power stroke. Rotate its plane at the shoulder
        // instead of trimming away the low part to keep the tips forward.
        pose_.brakeHeldPhase=brakeLowPhase(downEnd);
        // Both AWU clips finish lowering after the lift/sound downstroke
        // boundary. Join their raising portion, not the last bit of lowering.
        pose_.recoveryAnchor=lifting?std::min(.92f,std::lerp(downEnd,1.f,.19f)):0;
        const float hold=std::clamp((t-brakePushEnd)/(brakeHoldEnd-brakePushEnd),0.f,1.f);
        // Carry the last part into the hold. The wrist and fingers can settle
        // under load from their own authored tracks instead of freezing together.
        const float settle=hold*(1+hold*(1-hold));
        const float stroke=std::clamp((t-brakePushStart)/(brakePushEnd-brakePushStart),0.f,1.f);
        const float strokePhase=std::lerp(.23f*downEnd,.82f*downEnd,stroke*(1.30f-.30f*stroke));
        pose_.brakePhase=lifting?std::lerp(pose_.recoveryAnchor,.95f,recovery):
            std::lerp(strokePhase,pose_.brakeHeldPhase,settle);
        pose_.brakeStroke=w*smooth(t/brakePushStart)*(1-smooth((recovery-.65f)/.35f));
        pose_.brakeGain=1+cfg.brakeGain*.01f*brake.strength;
        pose_.brakeSweep=std::min(30.f,cfg.backwardSweep)*
            std::lerp(.8f,1.f,brake.strength)*push*(1-recovery);
        pose_.brakePitch=std::lerp(36.f,50.f,brake.strength)*pose_.brakeStroke*(1-recovery);
        pose_.recoveryCorrection=lifting?1-smooth(recovery):0;
        pose_.powerPhaseOverride=lifting?pose_.brakePhase:-1.f;
        // The render phase catches up without snapping or rewinding the clock
        // observed by paid wingbeats and audio. Stop steering hidden samples.
        if(lifting){
            powerPhaseOffset_=std::remainder(pose_.brakePhase-powerPhase,1.f);
            powerRejoinAge_=0;
        }else if(power<=.01f){
            powerPhaseOffset_=0;
            powerRejoinAge_=-1;
        }else if(powerRejoinAge_>=0){
            const float livePhaseAdvance=phaseDelta(powerPhase,lastPowerPhase_);
            powerRejoinAge_+=dt;
            if(powerRejoinAge_<.12f){
                // Finish the slow visual lift before matching normal playback
                // speed. Use an absolute phase until both are moving together.
                powerPhaseOffset_=std::remainder(powerPhaseOffset_-livePhaseAdvance*(1-smooth(powerRejoinAge_/.12f)),1.f);
                const float visualPhase=powerPhase+powerPhaseOffset_;
                pose_.powerPhaseOverride=visualPhase-std::floor(visualPhase);
            }else{
                const float catchUp=.30f*smooth((powerRejoinAge_-.12f)/.16f)*livePhaseAdvance;
                powerPhaseOffset_-=std::copysign(std::min(std::abs(powerPhaseOffset_),catchUp),powerPhaseOffset_);
                if(std::abs(powerPhaseOffset_)<.0001f){powerPhaseOffset_=0;powerRejoinAge_=-1;}
            }
        }
        lastPowerPhase_=powerPhase;
        pose_.powerPhaseOffset=powerPhaseOffset_;
        const float catchAir=w*smooth(t/.13f)*(1-smooth((t-.14f)/.16f));
        pose_.flare=catchAir;
        // Brace the low stroke slightly outward so the wing silhouette
        // stays clear of the legs when seen from the player's rear camera.
        pose_.raise=3*catchAir*brake.strength+18.f*push*pose_.brakeStroke*(1-recovery);
        if(w>0){
            pose_.body.hover=w*smooth(t/.45f)*(1-smooth((recovery-.78f)/.22f));
        }
        // The load comes from this step's actual horizontal speed loss. Keep
        // spring velocity on release/cancellation, rather than playing a rebound cue.
        const float target=w*brake.strength*brake.load;
        const float rebound=std::clamp(cfg.brakeRebound*.01f,0.f,1.f);
        const float damping=1.f/(1.f+9.f*rebound);
        const int steps=std::max(1,static_cast<int>(std::ceil(dt*180.f)));
        const float h=dt/steps,omega=14.f;
        for(int i=0;i<steps;++i){
            const float resistance=lean_<0?std::max(.55f,damping):damping;
            leanRate_+=(omega*omega*(target-lean_)-2*resistance*omega*leanRate_)*h;
            lean_+=leanRate_*h;
        }
        if(target==0&&std::abs(lean_)<.0005f&&std::abs(leanRate_)<.01f){lean_=leanRate_=0;}
        pose_.body.brake=std::clamp(lean_,0.f,1.f);
        pose_.body.lean=cfg.brakeLean;
        pose_.body.rebound=std::max(0.f,-lean_)*cfg.brakeLean;
        return pose_;
    }
private:
    static float phaseDelta(float now,float before){
        float delta=now-before;
        if(delta<-.5f)delta+=1;
        return delta>=0&&delta<.5f?delta:0;
    }
    ManeuverPose pose_{};
    float descentSpread_{};
    float lean_{},leanRate_{};
    float lastPhase_{},lastPowerPhase_{},powerPhaseOffset_{},powerRejoinAge_{-1},kickAge_{1};
    int lastSide_{};
    bool wasVisible_{},wasQuick_{};
};
inline float actionSweep(float base,const ManeuverPose& action){
    return std::lerp(base,action.brakeSweep,action.brakeStroke);
}
}

