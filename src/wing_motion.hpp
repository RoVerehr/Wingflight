#pragma once
#include <algorithm>
#include <cmath>
#include <deque>
#include <cstdint>
#include "diagnostics.hpp"

namespace wingflight {
struct WingTiming {
    float expandSeconds{0.32f}, upstrokeSeconds{0.40f}, downstrokeSeconds{0.34f};
    float fastUpstrokeSeconds{0.20f}, fastDownstrokeSeconds{0.34f};
    float downstrokeEnd{0.32f}, recoveryRate{0.9f};
    float normalFlapSeconds{1.0f};
    float toFlapSeconds{0.32f}, toGlideSeconds{0.40f};
    float glideEntryPhase{0.233333f};
    // Only shorten the return arc. The power stroke keeps its full weight.
    float movementUpSeconds() const {return .8f*upstrokeSeconds;}
};
struct WingMotionFrame {
    bool flapActive{}, glideActive{};
    float phase{}, duration{3.166667f}, verticalSpeed{};
    float visibleWeight{1},actualRate{1};
    float automaticRecoverySeconds{-1};
    bool highSpeed{};
    float highSpeedFlapHoldSeconds{0.5f};
    // Optional visual-only end of a manual downswing, separate from lift.
    // Zero retains the existing scheduler (NPCs and other callers).
    float manualFinishPhase{};
    float automaticReleaseRate{1};
    bool raisedRest{}; // Ordinary player manual flight, not a hover/ground beat.
};

struct HoverTiming {
    float upstrokeSeconds{0.65f},downstrokeSeconds{0.34f};
    float recoveryRate{0.9f};
    WingTiming apply(WingTiming timing) const {
        timing.upstrokeSeconds=upstrokeSeconds;
        timing.downstrokeSeconds=downstrokeSeconds;
        timing.recoveryRate=recoveryRate;
        return timing;
    }
};

// Visible motion always progresses forward. Wings may park an entirely invisible
// flap sequence at the raised pose before this policy starts a new entry.
class WingMotion {
public:
    enum class Stroke { waiting, opening, down, recovery };
    enum class Credit { visual,manual,automatic };
    struct Charge {bool due{};Credit kind{Credit::visual};float cost{};std::uint64_t token{};bool fromRaisedRest{};};
    void reset() { *this = {}; }
    void setHover(bool enabled) {
        if(enabled==hovering_)return;
        hovering_=enabled;if(enabled&&!hasManual())urgency_=0;
        if(!enabled && !credits_.empty() && credits_.front().kind==Credit::automatic){
            credits_.pop_front();pending_=static_cast<unsigned>(credits_.size());stroke_=Stroke::recovery;
        }
        if(enabled)wantFlap_=true;
    }
    // Keep the displayed beat continuous on touchdown, but retire its lift/cost.
    // Manual strokes remain physical, including ones accepted before touchdown.
    void groundIdle(){
        for(auto& beat:credits_)if(beat.kind==Credit::automatic){beat.kind=Credit::visual;beat.cost=0;beat.paid=true;beat.movement=false;}
        automaticLiftFraction_=0;automaticLiftStartsStroke_=false;
        if(charge_.kind==Credit::automatic)charge_={};
    }
    void setDescentGlide(bool enabled){
        if(enabled==descentGliding_)return;
        descentGliding_=enabled;
        if(!enabled)return;
        // A visible automatic downswing can finish as visual motion during the
        // fade, without further lift. Preserve queued/manual strokes in place.
        const bool finishDown=!credits_.empty()&&stroke_==Stroke::down&&credits_.front().kind!=Credit::manual;
        const bool interrupted=!credits_.empty()&&credits_.front().kind!=Credit::manual;
        std::deque<Beat> retained;
        if(finishDown)retained.push_back({Credit::visual,0,true,credits_.front().token});
        for(auto credit:credits_)if(credit.kind==Credit::manual)retained.push_back(credit);
        credits_=std::move(retained);pending_=static_cast<unsigned>(credits_.size());
        if(interrupted&&!finishDown)stroke_=Stroke::recovery;
        wantFlap_=hasManual();
    }
    void pulse(bool physical=true,bool fastManual=false,float cost=0,bool finishCurrentDownstroke=false) {
        if (!hasRoomForBeat()) return;
        urgency_=seenPulse_?std::clamp((0.85f-sincePulse_)/0.55f,0.0f,1.0f):0;
        fastManual_=fastManual&&physical;
        if((hovering_||fastManual_) && physical)urgency_=1;
        seenPulse_=true;sincePulse_=0;
        // An automatic downswing already in progress finishes without being
        // rewound. Begin the requested fast raising immediately afterwards.
        // During raising, replace the automatic beat in place at the same pose.
        const Beat credit{physical?Credit::manual:Credit::visual,physical?cost:0,!physical,++nextToken_};
        if(!credits_.empty() && credits_.front().kind!=Credit::manual && !finishCurrentDownstroke && !((hovering_||descentGliding_) && physical && stroke_==Stroke::down)){credits_.front()=credit;}
        else {credits_.push_back(credit);++pending_;}
        if (!wantFlap_) { entryTime_=0;if(!descentGliding_||credits_.size()==1){stroke_=Stroke::waiting;lastPhase_=-1;} }
        normalTime_=descentTime_=0;wantFlap_=true;
    }
    // Phase estimates raised height: top=1, bottom=0 over the power downswing.
    // Reuse only its upper 30%; a lower visible wing must finish then raise
    // before the new power stroke. Never seek a visible sequence backwards.
    bool highSpeedEntryPulse(float phase,float visibleWeight,const WingTiming& timing,float cost=0) {
        const bool down=std::isfinite(phase)&&std::isfinite(visibleWeight)&&visibleWeight>=.5f
            &&phase>=0&&phase<timing.downstrokeEnd;
        const bool reuse=down && phase<=timing.downstrokeEnd*.30f;
        if(reuse&&!credits_.empty()&&credits_.front().kind==Credit::manual)return true;
        const bool finish=down&&!reuse;
        if(finish&&credits_.empty()){
            credits_.push_back({Credit::visual,0,true,++nextToken_});pending_=1;
        }
        pulse(true,false,cost,finish);
        return reuse;
    }
    // Only the AWU climbing loop owns these visual credits. Leaving climb
    // during recovery must not buy another downswing or a Space hold.
    void sprintClimb(bool climb,bool styledSprint,float phase,float visible,float downEnd){
        if(climb&&styledSprint){
            if(!pending_){
                pulse(false);
                climbVisual_=true;
                urgency_=0;
            }
            return;
        }
        if(!climbVisual_)return;
        if(!styledSprint||hasManualStroke()||(!credits_.empty()&&credits_.front().kind!=Credit::visual)){
            climbVisual_=false;
            return;
        }
        // Finish the load-bearing part of a visible sweep. Never wait for
        // an invisible stroke or a new pass over the top of the loop.
        if(pending_&&stroke_==Stroke::down&&visible>=.5f&&phase>=.04f&&phase<downEnd)return;
        if(pending_){credits_.pop_front();--pending_;}
        climbVisual_=false;
        stroke_=Stroke::recovery;
        wantFlap_=pending_!=0;
    }
    // The brake animation takes over the sweep. Drop just the unpowered
    // climb token before the hover scheduler asks whether a beat is pending.
    bool beginSprintBrake(){
        if(!climbVisual_)return false;
        climbVisual_=false;
        if(hasManualStroke())return false;
        if(!credits_.empty()&&credits_.front().kind==Credit::visual){
            credits_.pop_front();--pending_;
            stroke_=Stroke::recovery;
        }
        return credits_.empty();
    }
    // Behind the brake pose, take the private clock forward to the top
    // for the first authored push. Never bill a partial climbing stroke.
    void alignBrakeLift(float phase,float seconds){
        if(credits_.empty()||credits_.front().kind!=Credit::automatic||credits_.front().paid||
           !std::isfinite(phase)||phase<0||phase>=1||!(seconds>0))return;
        stroke_=Stroke::opening;
        // A wrap since the last climb sample belongs to the old credit.
        lastPhase_=phase;
        openingSpan_=1-phase;
        credits_.front().raiseLimit=seconds;
    }
    bool wantsFlap() const { return wantFlap_; }
    float rate() const { return rate_; }
    bool hasManualStroke() const { return hasManual()||manualFinish_; }
    // The front is the current stroke. Only one follow-up can wait behind it.
    bool hasRoomForBeat() const { return credits_.size()<2; }
    float flapBlendTarget(bool wantsFlap) const {
        if (restTime_<=0) return wantsFlap?1.f:0.f;
        // Blend toward spread to lower the resting wings. Keep the power clip
        // parked near its raised end so the sway never starts another beat.
        return .76f+.085f*std::cos(restTime_*(6.2831853f/2.4f));
    }
    float groundIdleRateMultiplier(float speedPercent) const { return hasManualStroke()?1.f:speedPercent*.01f; }
    bool visibleProgress() const { return visibleProgress_; }
    bool movementStroke()const{return !credits_.empty()&&credits_.front().movement;}
    float activeDownSeconds()const{return activeDownstrokeSeconds_;}
    // Promote an existing automatic request in place. Never issue a second
    // charge for that stroke, skip ahead in the clip or pre-empt Space.
    void movementPulse(float cost){
        if(!hovering_||descentGliding_||hasManualStroke())return;
        if(credits_.empty())automaticPulse(cost);
        if(credits_.empty()||credits_.front().kind!=Credit::automatic)return;
        credits_.front().movement=true;
    }
    void cancelMovement(){for(auto& beat:credits_)if(beat.movement){beat.movement=false;beat.raiseLimit=0;}}
    float liftFraction() const { return liftFraction_; }
    bool liftStartsStroke() const { return liftStartsStroke_; }
    float automaticLiftFraction() const { return automaticLiftFraction_; }
    bool automaticLiftStartsStroke() const { return automaticLiftStartsStroke_; }
    void automaticPulse(float cost=0,bool manualGroundHover=false,float raiseLimit=0) {
        if(!hovering_||descentGliding_||pending_)return;
        credits_.push_back({Credit::automatic,cost,false,++nextToken_,manualGroundHover && restTime_>0});
        credits_.front().raiseLimit=raiseLimit;
        pending_=1;urgency_=0;
        if(!wantFlap_){entryTime_=0;stroke_=Stroke::waiting;lastPhase_=-1;}
        normalTime_=descentTime_=0;wantFlap_=true;
    }
    float automaticLead(const WingTiming& t,float phase) const {
        if(std::isfinite(phase)&&phase>=0&&phase<t.downstrokeEnd)
            return std::max(0.0f,t.expandSeconds-entryTime_);
        return t.upstrokeSeconds;
    }
    unsigned pending() const { return pending_; }
    float reservedCost(bool manualRequest=false,bool cancelAutomatic=false)const{
        float total=0;
        for(std::size_t i=0;i<credits_.size();++i){const auto& beat=credits_[i];
            if(beat.paid||beat.kind==Credit::visual||(cancelAutomatic&&beat.kind==Credit::automatic))continue;
            if(manualRequest&&i==0&&beat.kind!=Credit::manual
                &&!((hovering_||descentGliding_)&&stroke_==Stroke::down))continue;
            total+=beat.cost;
        }
        return total;
    }
    Charge charge()const{return charge_;}
    void settleCharge(bool paid){
        if(!charge_.due)return;
        for(auto& beat:credits_)if(beat.token==charge_.token){beat.paid=true;
            if(!paid){beat.kind=Credit::visual;beat.cost=0;beat.movement=false;}break;}
        if(!paid){
            visibleProgress_=false;
            if(charge_.kind==Credit::automatic){automaticLiftFraction_=0;automaticLiftStartsStroke_=false;}
            else {liftFraction_=0;liftStartsStroke_=false;}
        }
        charge_={};
    }
    Stroke stroke() const { return stroke_; }
    float upstrokeSeconds(const WingTiming& t) const {
        return t.upstrokeSeconds+(t.fastUpstrokeSeconds-t.upstrokeSeconds)*urgency_;
    }
    float downstrokeSeconds(const WingTiming& t) const {
        return t.downstrokeSeconds+(t.fastDownstrokeSeconds-t.downstrokeSeconds)*urgency_;
    }
    float raiseRatio(const WingTiming& t) const { return upstrokeSeconds(t)/t.upstrokeSeconds; }
    void update(float dt, const WingMotionFrame& frame, bool continuous, const WingTiming& t) {
        visibleProgress_=false;
        liftFraction_=automaticLiftFraction_=0;liftStartsStroke_=automaticLiftStartsStroke_=false;charge_={};
        if (!std::isfinite(dt) || dt<=0) {
            if(!std::isfinite(dt)||dt<0)diagnostic::report("wing-motion.delta-invalid","skip stroke update",this,{},dt);
            return; }
        dt=std::min(dt,0.1f);
        sincePulse_=std::min(sincePulse_+dt,10.0f);
        setHover(continuous);
        if (!frame.raisedRest || pending_) restTime_=0;
        if (!frame.flapActive) {
            manualFinish_=false;
            wasActive_=false; lastPhase_=-1; entryTime_=0;
            if (pending_) { wantFlap_=true; stroke_=Stroke::waiting; rate_=0.01f; }
            return;
        }
        if (!wasActive_) { entryTime_=0; lastPhase_=-1; wasActive_=true; }
        entryTime_+=dt;
        const bool valid=std::isfinite(frame.phase) && frame.phase>=0 && frame.phase<=1;
        if (!valid) {diagnostic::report("wing-motion.phase-invalid","skip active stroke update",this,{},frame.phase);return;}
        const float previousPhase=lastPhase_;
        const bool wrapped=lastPhase_>=0 && frame.phase+0.01f<lastPhase_;
        // Recovery may use a small surplus, but a hidden or stationary clip
        // must neither generate nor spend horizontal impulse.
        visibleProgress_=previousPhase>=0 && (frame.phase>previousPhase||wrapped)
            && std::isfinite(frame.visibleWeight) && frame.visibleWeight>=.5f
            && std::isfinite(frame.actualRate) && frame.actualRate>0;
        lastPhase_=frame.phase;
        const bool finishEnabled=std::isfinite(frame.manualFinishPhase)
            &&frame.manualFinishPhase>t.downstrokeEnd&&frame.manualFinishPhase<1
            &&!frame.highSpeed&&!descentGliding_;
        const bool finishEnded=manualFinish_&&(!finishEnabled||wrapped||frame.phase>=frame.manualFinishPhase);
        if(finishEnded)manualFinish_=false;
        // Blend from the current pose to the raised-wing start pose BEFORE
        // accelerating the downstroke. A held sequence still blends its weight.
        const auto priorStroke=stroke_;
        const bool wasDown=stroke_==Stroke::down;
        if (wasDown && pending_ && !credits_.empty() && credits_.front().kind!=Credit::visual && previousPhase>=0 && previousPhase<t.downstrokeEnd
            && frame.phase>previousPhase && !wrapped && rate_>0.011f && frame.actualRate>0.011f
            && std::isfinite(frame.visibleWeight) && frame.visibleWeight>=0.5f) {
            const float fraction=(std::min(frame.phase,t.downstrokeEnd)-previousPhase)/t.downstrokeEnd;
            if(fraction>0&&!strokeLiftStarted_&&!credits_.front().paid)
                charge_={true,credits_.front().kind,credits_.front().cost,credits_.front().token,credits_.front().fromRaisedRest};
            if(credits_.front().kind==Credit::automatic){automaticLiftFraction_=fraction;automaticLiftStartsStroke_=fraction>0&&!strokeLiftStarted_;}
            else {liftFraction_=fraction;liftStartsStroke_=fraction>0&&!strokeLiftStarted_;}
            if(fraction>0)strokeLiftStarted_=true;
        }
        if (pending_ && (stroke_==Stroke::waiting || stroke_==Stroke::recovery)) {
            // Never rush the remainder of a downswing to get back to the top.
            stroke_=frame.phase<t.downstrokeEnd ? Stroke::down : Stroke::opening;
        }
        if (stroke_==Stroke::opening && wrapped) { stroke_=Stroke::down; }
        if (wasDown && (frame.phase>=t.downstrokeEnd || wrapped)) {
            // Retire the physical credit now. The original clip can still be
            // lowering its outer bones: finish that motion at the final power
            // rate, without extending lift, billing or replaying the stroke.
            if(pending_&&credits_.front().kind==Credit::manual&&finishEnabled&&!wrapped&&frame.phase<frame.manualFinishPhase){
                manualFinish_=true;
                manualFinishRate_=frame.duration*t.downstrokeEnd/activeDownstrokeSeconds_*(1.045f*.65f);
            }
            if (pending_) { --pending_;credits_.pop_front(); }
            if(hovering_ && !pending_)urgency_=0;
            stroke_=Stroke::recovery; normalTime_=0;
            // Multiple presses buy multiple power strokes without ever rewinding.
            if (pending_) { stroke_=Stroke::opening; }
        }
        if (stroke_==Stroke::opening && (priorStroke!=Stroke::opening||finishEnded)) {
            openingSpan_=std::max(0.01f,1.0f-frame.phase);
            // Manual rest has already raised the wings. On touchdown cover only
            // the remaining distance at the normal return speed, without seeking.
            if (!credits_.empty() && credits_.front().fromRaisedRest)
                openingSpan_=std::max(openingSpan_,1.f-t.downstrokeEnd);
        }
        // Latch each power stroke's timing. An extra press during its descent
        // queues the next beat without suddenly speeding up this one.
        if (stroke_==Stroke::down && priorStroke!=Stroke::down) {
            activeDownstrokeSeconds_=downstrokeSeconds(t);
            strokeLiftStarted_=false;
        }
        // Process a loop wrap BEFORE holding at the peak. Otherwise that wrap
        // is forgotten and the following downswing runs at the raising rate.
        // Let the rising blend expose the raised pose before the first
        // visual climb beat. A Space credit always keeps its own timing.
        const bool enteringClimb=climbVisual_&&pending_&&credits_.front().kind==Credit::visual&&
            stroke_==Stroke::down&&frame.visibleWeight<.65f;
        if (pending_ && frame.phase<0.04f && (enteringClimb||entryTime_<t.expandSeconds*raiseRatio(t))) { rate_=0.01f; return; }
        if (pending_) {
            wantFlap_=!descentGliding_||hasManual(); normalTime_=descentTime_=0;
            // Slower as the downstroke progresses: 1.41 -> 0.68 times its
            // average rate, followed by the existing gentle recovery.
            const float resistance=1.045f*(1.35f-0.70f*std::clamp(frame.phase/t.downstrokeEnd,0.0f,1.0f));
            const float previousRate=rate_;
            rate_=stroke_==Stroke::opening ? frame.duration*((hovering_||fastManual_)?openingSpan_:1.0f)/upstrokeSeconds(t)
                : frame.duration*t.downstrokeEnd/activeDownstrokeSeconds_*resistance;
            if(movementStroke() && stroke_==Stroke::opening){
                // Redirect the visible arc without snapping to maximum speed
                // on the input frame. A nearly raised wing has less to travel.
                const float target=frame.duration*(1-t.downstrokeEnd)/t.movementUpSeconds();
                const float eased=target+(std::min(previousRate,target)-target)*std::exp(-18.f*dt);
                rate_=std::max(rate_,eased);
            }
            if(stroke_==Stroke::opening && credits_.front().raiseLimit>0)
                rate_=std::max(rate_,frame.duration*openingSpan_/credits_.front().raiseLimit);
            if(credits_.front().kind==Credit::automatic)rate_*=frame.automaticReleaseRate;
            if(movementStroke()||credits_.front().raiseLimit>0)rate_=std::min(40.f,rate_);
            if (stroke_==Stroke::opening) {
                // Do not carry one frame of fast raising across the loop seam
                // into the start of the deliberately slower power downswing.
                rate_=std::min(rate_,std::max(0.01f,(1.0f-frame.phase)*frame.duration/dt));
            }
        } else {
            normalTime_+=dt;
            descentTime_=frame.verticalSpeed < -0.15f ? descentTime_+dt : 0;
            // Spread the remaining return motion over the forecast altitude
            // wait, reserving a normal raising interval for the next request.
            // Keep the original clip moving forward; never park at a fixed pose
            // or wrap into an unrequested downstroke/sound/lift/payment.
            if(continuous) {
                const float wait=std::isfinite(frame.automaticRecoverySeconds)&&frame.automaticRecoverySeconds>=0
                    ?frame.automaticRecoverySeconds:3.0f;
                const float remaining=std::max(0.0f,1.0f-frame.phase);
                const float target=std::min(t.recoveryRate,frame.duration*remaining/(wait+t.upstrokeSeconds));
                rate_=target+(rate_-target)*std::exp(-10.0f*dt);
                // Feedback/contact changes can shorten the prediction suddenly.
                // Preserve half the remaining span even on a clamped hitch frame.
                rate_=std::min(rate_,0.5f*remaining*frame.duration/dt);
            } else { rate_=t.recoveryRate+(rate_-t.recoveryRate)*std::exp(-18.0f*dt); }
            const float recoveryHold=frame.highSpeed?frame.highSpeedFlapHoldSeconds:t.normalFlapSeconds;
            if (descentGliding_ || (!continuous && normalTime_>=recoveryHold)) { wantFlap_=false; }
            if(descentGliding_)rate_=0; // fade to flutter; never start an unrequested loop
        }
        if(manualFinish_){wantFlap_=true;rate_=manualFinishRate_;}
        else if(frame.raisedRest && !pending_) {
            wantFlap_=true;
            restTime_=std::fmod(restTime_,2.4f)+dt;
            // Run forward from the displayed pose and ease to a stop just
            // before the seam. Never wrap into a new unrequested downswing.
            constexpr float raisedPhase=.97f;
            const float remaining=std::max(0.f,raisedPhase-frame.phase);
            const float raiseRate=frame.duration/t.upstrokeSeconds;
            const float eased=raiseRate+(rate_-raiseRate)*std::exp(-10.f*dt);
            rate_=frame.phase<=.025f?0.f:std::min(eased,frame.duration*remaining*4.f);
        }
    }
private:
    struct Beat {Credit kind;float cost;bool paid;std::uint64_t token;bool fromRaisedRest{},movement{};float raiseLimit{};};
    bool hasManual()const{return std::any_of(credits_.begin(),credits_.end(),[](const auto& beat){return beat.kind==Credit::manual;});}
    Charge charge_;
    std::uint64_t nextToken_{};
    bool visibleProgress_{};
    float liftFraction_{};
    float automaticLiftFraction_{};
    bool liftStartsStroke_{},automaticLiftStartsStroke_{},strokeLiftStarted_{};
    unsigned pending_{};
    std::deque<Beat> credits_;
    bool wantFlap_{}, wasActive_{}, seenPulse_{}, hovering_{},descentGliding_{},fastManual_{};
    Stroke stroke_{Stroke::waiting};
    float lastPhase_{-1}, entryTime_{}, normalTime_{}, descentTime_{}, rate_{0.01f};
    float sincePulse_{10},urgency_{};
    float openingSpan_{1},activeDownstrokeSeconds_{0.34f};
    bool manualFinish_{},climbVisual_{};
    float manualFinishRate_{};
    float restTime_{};
};

inline bool canParkFlap(float graphWeight, float sequenceWeight, bool flapActive, bool glideActive) {
    return flapActive && glideActive && graphWeight==0 && sequenceWeight==0;
}
}
