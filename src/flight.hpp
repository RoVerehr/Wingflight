#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>
#include "auto_hover.hpp"
#include "diagnostics.hpp"
#include "sprint_flight.hpp"
#include "sprint_glide.hpp"
#include "stunt_gestures.hpp"
#include "wing_propulsion.hpp"

namespace wingflight {
struct Vec3 { float x{}, y{}, z{}; };
// Keep the existing hover save value; migrate removed modes on load.
enum class Mode { flap=0, free=2 };
inline Mode savedMode(int value) { return value==1 || value==2 ? Mode::free : Mode::flap; }
// Internal high-speed trajectory correction budget, not a descent setting.
inline constexpr float highSpeedHeightCorrectionSpeed=4.0f;
struct Tuning {
    bool flapOnHighSpeedEntry{true};
    bool allowOverencumberedFlight{false};
    bool endFlightOnGround{false};
    bool groundWingIdle{false};
    float groundHoverHeight{0.7f}; // Havok units above a retained floor.
    float groundBeatDistance{0.7f}; // Havok units to the floor below for normal-speed ground beats.
    float descentSpeed{5.f}; // Havok units/s for controlled wingbeat and Continuous descent.
    float groundWingIdleSpeedPercent{100.f}; // Visual-only ground beats; manual beats keep full speed.
    float speed{7.0f}, acceleration{4.0f}, drag{1.2f};
    float sprintSpeedMultiplier{1.50f};
    float turnResponse{12.0f};
    float lift{6.5f}, maxRise{10.0f}, gravity{6.0f}, glideFall{3.0f};
    float glideDeceleration{10.0f}; // Maximum reduction in falling speed per second.
    float flapCooldown{0.5f};
    float flapCost{10.0f}, sustainCost{0.0f};
    float flapSpeedMultiplier{1.15f}, maxFlapSpeedMultiplier{1.60f};
    float flapSpeedHoldSeconds{1.50f}, flapSpeedFadeSeconds{3.00f};
    float autoFlapImpulse{7.0f},autoFlapCost{5.0f};
    float continuousRiseSpeed{4.0f};
    sprint::Settings sprint; // [SprintFlight]
};
struct Controls {
    float right{}, forward{}, yaw{},pitch{};
    bool jumpPressed{},jumpReleased{},airPress{},glideHeld{};
    bool up{}, down{}, flap{}, takeoff{}, cycle{}, land{}, sprint{};
    stunt::Input stuntInput;
    stunt::Look look;
};
struct JumpPress { bool flap{}, takeoff{}; };
// Record where the PRESS happened. Processing a ground press after the game's
// jump update must not turn that same press into a second, airborne jump.
inline JumpPress classifyJumpPress(bool downEdge, bool alreadyHeld, bool airborneAtPress) {
    const bool fresh = downEdge && !alreadyHeld;
    return {fresh, fresh && airborneAtPress};
}
inline bool requestsTakeoff(const Controls& input, bool airborneNow) {
    return input.takeoff && airborneNow;
}
inline bool flightLoadAllowed(const Tuning& tuning,bool overencumbered) {
    return tuning.allowOverencumberedFlight || !overencumbered;
}
inline bool claimJumpForFlight(bool flying, bool freshPress, bool airborne,
    bool hasWings, bool usableActor, bool hasGraph, bool hasStamina) {
    return flying || (freshPress && airborne && hasWings && usableActor && hasGraph && hasStamina);
}
struct Observation {
    bool eligible{true}, validActor{true}, supported{};
    float stamina{100.0f};
    float height{}; // Havok world units, same units as controller velocity.
    float wingPhase{-1},wingWeight{},downstrokeEnd{0.32f};
    float autoLeadSeconds{0.65f},autoDownstrokeSeconds{0.34f};
    bool wingBusy{};
    float reservedManualStamina{},reservedAutoStamina{};
    float groundDistance{INFINITY}; // Havok units down to the floor; infinity when no hit.
    bool overencumbered{}; // Player's native IsOverEncumbered result.
    bool manualWingStroke{};
    bool wingQueueHasRoom{true};
    bool wingDown{};
    bool wingbeatPropulsion{}; // Opt in only for a supported player wing model.
    Vec3 measuredVelocity{NAN,NAN,NAN}; // Glide entry momentum and threshold for resuming powered flight.
    float sprintFold{1.f}; // Optional cap from the last rendered AWU fold, before shake.
};
struct Outcome { bool flapped{}, landed{}, aborted{}, released{}; float cost{}; bool highSpeedEntryFlap{},automaticFlapped{},movementBeat{}; float raiseLimit{}; };

// Floor distance below the feet from a downward ray of `range` Havok units
// that starts `startAbove` above the feet.
inline float rayFloorDistance(float range, float startAbove, float hitFraction) {
    return std::max(0.f, range*hitFraction-startAbove);
}
inline float fallHeightInGameUnits(float havokHeight, float inverseWorldScale) {
    return havokHeight * inverseWorldScale;
}

inline bool nativeJumpEvent(std::string_view event) {
    return event == "JumpStandingStart" || event == "JumpDirectionalStart"
        || event == "JumpStart" || event == "JumpFall" || event == "JumpFallDirectional"
        || event == "JumpLand" || event == "JumpLandDirectional" || event == "JumpLandFast"
        || event == "JumpLandSoft" || event == "JumpLandFailSafe";
}
inline float approach(float value, float target, float response, float dt) {
    return target + (value - target) * std::exp(-response * dt);
}
inline void stick(float& x, float& y, float deadzone) {
    const auto length = std::hypot(x, y);
    if (!std::isfinite(length) || length <= deadzone) { x = y = 0; return; }
    const auto scale = (std::min(length, 1.0f) - deadzone) / ((1.0f - deadzone) * length);
    x *= scale; y *= scale;
}

// Engine-independent flight policy. No globals, addresses or combat framework.
class Flight {
public:
    bool active() const { return active_; }
    bool flying() const { return active_&&!glideOnly_; }
    bool glideOnly() const { return active_&&glideOnly_; }
    bool highSpeed() const { return highSpeed_; }
    bool sprintGliding() const { return sprintGlide_.active()||stunts_.ownsPath(); }
    const stunt::Controller& stunts() const {return stunts_;}
    void clearGestures(){gestures_.reset();}
    void clearStunt(){stunts_.reset();clearGestures();}
    // Read the live view before applying any handoff yaw. W release wins
    // over a simultaneous tap or pull and stays visible to the sprint brake.
    bool routeStunt(Controls& input,bool allowed,Vec3 actual,float dt,const Tuning& t){
        const bool prior=stunts_.active(),priorPath=stunts_.ownsPath();
        const float cruise=t.speed*t.sprintSpeedMultiplier;
        const bool eligible=allowed&&flying()&&!continuous_&&!input.land;
        const bool forward=eligible&&highSpeed_&&!braking_&&input.sprint&&input.forward>.05f;
        input.stuntInput=gestures_.read(input.look,input.yaw,input.pitch,dt,forward,
            input.up&&!input.down,manualGlide(),prior,stunts_.pulling());
        const bool owned=stunts_.route(input.stuntInput,eligible,forward,
            {actual.x,actual.y,actual.z},input.yaw,cruise,dt);
        if(stunts_.ownsPath()){
            input.right=0;input.forward=1;input.yaw=stunts_.yaw();input.pitch=0;
            input.flap=false;
            if(!priorPath){
                bufferedFlapPress_=entryFlapPending_=false;
                speedBoost_=boostHold_=boostFadeAge_=boostFadeStart_=diveBoost_=0;
                dropTravel();
            }
        }else if(priorPath&&allowed){
            sprintGlide_.coastAfterStunt(std::hypot(actual.x,actual.y,actual.z),cruise,actual.z);
            hoverAnchor_=false;hoverIntegral_=0;
        }
        if(!stunts_.ownsPath()&&forward){
            input.yaw=stunts_.handoffYaw(input.yaw,dt);
            if(!input.down)input.pitch=stunts_.handoffPitch(input.pitch);
        }
        return owned;
    }
    bool manualGlide() const { return sprintGlide_.manual(); }
    bool descendDive() const { return sprintGlide_.descendDive(); }
    bool glideSteering() const { return sprintGliding()||sprintGlide_.returning(); }
    bool automaticDescent() const { return flying()&&!continuous_&&!highSpeed_&&controlledDescent_; }
    bool automaticHover() const { return flying()&&!groundIdle_&&groundIdleGrace_<=0&&!continuous_&&(mode_==Mode::free||normalGroundHover_||controlledDescent_)&&!highSpeed_; }
    bool normalGroundHover() const { return normalGroundHover_; }
    bool manualAirborne() const {
        return flying() && mode_==Mode::flap && !continuous_ && !highSpeed_ && !normalGroundHover_ && !groundIdle_ && groundIdleGrace_<=0;
    }
    float releaseBeatRate() const { return releaseRate_; }
    static float descentReleaseRate(float sink,float gravity) {
        if(sink<=gravity)return 1.f;
        if(sink>=20.f)return 1.4f;
        return 1.f+.4f*(sink-gravity)/(20.f-gravity);
    }
    float descentBeatRate(const Tuning& t,float upSeconds,float downSeconds) const {
        // In wingbeat-driven free flight, vary support instead of stretching
        // the entire wing cycle to a quarter of its ordinary rate.
        if(automaticDescent()&&adaptiveHover_)return 1.f;
        if(!automaticDescent()&&(!normalGroundHover_||!groundDescending_))return 1.f;
        // Keep full wingbeats and steer their speed around the rate whose lift
        // just holds altitude: sinking faster than DescentSpeed beats
        // faster, sinking slower beats slower. Never above normal speed. The
        // same scale drives visible progress, so lift follows the animation.
        // The trim learns what the estimate misses (frame rate, clip timing).
        const float hold=t.gravity*(upSeconds+downSeconds)/t.autoFlapImpulse;
        const float error=descentSink_-std::clamp(t.descentSpeed,.5f,8.f);
        return std::clamp(hold*(1+error/(t.gravity*groundDescentResponse)+descentTrim_),groundDescentMinimumRate,1.f);
    }
    bool groundWingIdle(const Tuning& t) const { return !t.endFlightOnGround&&t.groundWingIdle&&flying()&&!continuous_&&!highSpeed_&&(groundRetained_||groundIdleGrace_>0); }
    bool continuousFlight() const { return flying()&&continuous_; }
    void setContinuousFlight(bool enabled) {
        if(continuous_==enabled)return;
        bufferedFlapPress_=exhaustedGlide_=false;
        sprintGlide_.reset();
        clearStunt();continuous_=enabled;normalGroundHover_=false;hoverAnchor_=false;hoverIntegral_=0;autoHover_.reset();entryFlapPending_=false;
        speedBoost_=boostHold_=boostFadeAge_=boostFadeStart_=0;diveBoost_=0;intent_=posture_=sprint::Posture::level;
        if(enabled){mode_=Mode::free;velocity_.z=0;dropTravel();}
    }
    Mode mode() const { return mode_; }
    Vec3 velocity() const { return {velocity_.x,velocity_.y,velocity_.z+travelZ_}; }
    // Sprint brake, called before tick: the brake owns the velocity along the
    // original travel, dive or climb included. Its vertical part stays apart from
    // the mode's own vertical motion and the hover reference moves with it, so
    // hovering or sinking runs as it does after a level release.
    void brakeTravel(float x,float y,float z){
        if(!flying()||!std::isfinite(x)||!std::isfinite(y)||!std::isfinite(z))return;
        if(!braking_){braking_=true;carriedZ_=velocity_.z+travelZ_;velocity_.z=0;}
        brakeX_=x;brakeY_=y;travelZ_=z;
    }
    // The brake finished or was cancelled. Vertical travel it left eases out at
    // the flight's own acceleration, as the horizontal speed does when steering.
    void releaseTravel(){braking_=false;}
    void brakeHorizontal(Vec3 observed,float speedLimit) {
        const float speed=std::hypot(observed.x,observed.y);
        const float factor=speed>0?std::min(1.f,speedLimit/speed):0.f;
        velocity_.x=observed.x*factor;
        velocity_.y=observed.y*factor;
    }
    // Held glide keeps the engine's movement and gravity. Only arrest descent
    // beyond its gradually tightening fall-speed envelope after native update.
    Vec3 limitGlideVelocity(Vec3 native) const {
        if(glideOnly())native.z=std::max(native.z,-glideFallLimit_);
        return native;
    }
    float speedMultiplier() const { return 1+speedBoost_+diveBoost_; }
    // High-speed path posture, its elevation (degrees, positive up) and the dive speed bonus.
    sprint::Posture sprintPosture() const { return posture_; }
    float sprintElevation() const { return elevation_; }
    float diveBoost() const { return diveBoost_; }
    float horizontalMultiplier(bool sprint, const Tuning& t) const {
        return (sprint?t.sprintSpeedMultiplier:1.0f)*speedMultiplier();
    }
    float hoverTarget() const { return highSpeed_||continuous_?hoverHeight_:autoHover_.base(); }
    float hoverExcursion() const { return highSpeed_||continuous_?0:autoHover_.offset(); }
    float automaticRecoverySeconds(float lead,float downSeconds,const Tuning& t) const {
        return automaticHover()?autoHover_.requestDelay(velocity_.z,t.gravity,lead,downSeconds,t.autoFlapImpulse):-1;
    }
    bool readyToLand() const { return active_ && (glideOnly_ || (leftGround_ && age_ > 0.1f)); }
    bool retainGroundContact(bool supported,const Tuning& t) const { return flying()&&supported&&!t.endFlightOnGround; }
    // Cosmetic gates must retain full-flight poses/audio on a floor without
    // falsifying the supporting surface used by physics, damage or landing.
    bool presentationSupported(bool supported,const Tuning& t) const { return supported&&!retainGroundContact(supported,t); }
    // A real floor absorbs descent; it must not store a dive or an old altitude
    // correction. Keep upward manual lift and horizontal flight movement intact.
    void groundContact(float height,const Tuning& t) {
        if(!flying())return;
        releasePending_=false;releaseSink_=0;releaseRate_=1;
        clearStunt();sprintGlide_.reset();groundDescending_=false;dropTravel();
        groundRetained_=true;groundIdle_=!t.endFlightOnGround&&t.groundWingIdle;
        groundIdleGrace_=groundIdle_?.18f:0;velocity_.z=std::max(0.0f,velocity_.z);
        // Retain the original low-altitude reference and continuous beat
        // scheduling in both K modes. Falling slows beats, never pauses them.
        if(!groundIdle_){
            if(!t.endFlightOnGround&&!continuous_&&!highSpeed_&&velocity_.z<=0&&std::isfinite(height)){
                normalGroundHover_=true;autoHover_.settle(height+t.groundHoverHeight);
            }
            return;
        }
        normalGroundHover_=false;
        hoverAnchor_=false;hoverIntegral_=0;autoHover_.reset();
        if(std::isfinite(height)){hoverHeight_=height;autoHover_.observe(height);}
    }
    void restoreMode(Mode mode) { mode_ = mode; hoverAnchor_=false;bufferedFlapPress_=exhaustedGlide_=false; }
    void reset() { *this = Flight{}; }
    void begin(Vec3 velocity, bool takeoff, const Tuning& t) {
        reset(); active_ = true; velocity_ = velocity;
        if (takeoff) { cooldown_ = t.flapCooldown; } // Lift waits for the visible downstroke.
        velocity_.z = std::clamp(velocity_.z, -t.glideFall, t.maxRise);
    }
    void beginGlide(Vec3 velocity,const Tuning& t){
        reset();active_=glideOnly_=true;velocity_=velocity;
        glideFallLimit_=std::max(t.glideFall,-velocity.z);
    }
    Outcome tick(float dt, Controls input, Observation observed, const Tuning& t) {
        propulsion_.cancelFrame();
        Outcome result;
        if (!active_) { return result; }
        if (!observed.eligible || !observed.validActor || !flightLoadAllowed(t,observed.overencumbered)) {
            reset(); result.aborted = true; return result;
        }
        // Manual exit immediately returns all motion/fall handling to Skyrim.
        // It wins over an impulse/mode switch in the same input batch.
        if (input.land) { reset(); result.released=true; return result; }
        // External glide does not need a takeoff grace period: it starts only
        // in air. Give physical support priority over release/freefall events.
        if(glideOnly_ && observed.supported){reset();result.landed=true;return result;}
        if(glideOnly_ && !input.glideHeld){reset();result.released=true;return result;}
        if (!std::isfinite(dt) || dt <= 0) {
            if(!std::isfinite(dt)||dt<0)diagnostic::report("flight.delta-invalid","skip simulation frame",this,{},dt);
            return result; }
        dt = std::min(dt, 0.1f);  // Never catch up a loading hitch with a large impulse.
        age_ += dt; cooldown_ = std::max(0.0f, cooldown_ - dt);
        groundIdleGrace_=(t.endFlightOnGround||!t.groundWingIdle)?0:std::max(0.f,groundIdleGrace_-dt);
        groundRetained_=retainGroundContact(observed.supported,t);
        if(normalGroundHover_&&(t.endFlightOnGround||t.groundWingIdle||continuous_)){
            normalGroundHover_=false;autoHover_.reset();
        }
        groundIdle_=groundRetained_&&t.groundWingIdle;
        if(groundRetained_)groundContact(observed.height,t);
        if (!observed.supported) { leftGround_ = true; }
        if (!groundRetained_ && observed.supported && age_ > 0.3f && (velocity_.z <= 0 || age_ > 1.0f)) {
            contact_ += dt;
            if (contact_ >= 0.06f && (leftGround_ || age_ > 1.0f)) {
                reset(); result.landed = true; return result;
            }
        } else { contact_ = 0; }
        const auto previousMode=mode_;
        const bool wasFast=highSpeed_;
        const bool wasDescending=controlledDescent_;
        if(observed.supported||continuous_||(braking_&&stunts_.active()))clearStunt();
        highSpeed_=!glideOnly_&&(stunts_.active()||(input.sprint&&std::hypot(input.right,input.forward)>0.05f));
        if(!highSpeed_ || continuous_ || !t.flapOnHighSpeedEntry)entryFlapPending_=false;
        else if(!wasFast)entryFlapPending_=true;
        if(wasFast!=highSpeed_){normalGroundHover_=false;hoverAnchor_=false;hoverIntegral_=0;autoHover_.reset();}
        // Height covered by the brake's vertical travel since the last tick.
        if(carriedZ_!=0){autoHover_.carry(carriedZ_*dt);if(hoverAnchor_)hoverHeight_+=carriedZ_*dt;}
        // Camera pitch steers high-speed flight. Climbing uses continuous large
        // wingbeats, so Space (and the entry beat) cannot add sprint speed there.
        const bool wasGliding=sprintGliding();
        const float cruise=t.speed*t.sprintSpeedMultiplier;
        elevation_=highSpeed_&&!continuous_?sprint::pathElevation(input.right,input.forward,input.pitch):0.f;
        intent_=highSpeed_&&!continuous_?sprint::classify(intent_,elevation_,t.sprint):sprint::Posture::level;
        const auto v=observed.measuredVelocity;
        const bool measured=std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);
        const auto travel=measured?v:velocity_;
        const float airspeed=std::hypot(travel.x,travel.y,travel.z);
        input.flap=sprintGlide_.update(highSpeed_&&!continuous_&&!observed.supported&&!braking_,
            input.flap,input.up,input.jumpReleased,input.down,intent_,dt,airspeed,cruise,velocity_.z);
        // Command the steepest normal dive. The glide integrator turns the
        // actual path into it, leaving the camera and horizontal heading alone.
        if(descendDive())elevation_=-sprint::pitchLimit/sprint::degreesToRadians;
        posture_=sprintGlide_.pose(intent_);
        if(stunts_.ownsPath()){
            input.flap=entryFlapPending_=bufferedFlapPress_=false;
            posture_=sprint::Posture::openGlide;
        }
        if(sprintGlide_.deciding()||descendDive())entryFlapPending_=false;
        if(manualGlide()||(!descendDive()&&intent_==sprint::Posture::climb)){input.flap=false;entryFlapPending_=false;bufferedFlapPress_=false;}
        if(wasGliding&&!sprintGliding()&&highSpeed_){
            // Speed spent pulling up must not come back as powered thrust.
            diveBoost_=0;
            if(sprintGlide_.returning()&&airspeed<=cruise)
                speedBoost_=boostHold_=boostFadeAge_=boostFadeStart_=0;
        }
        if (input.cycle && !glideOnly_&&!continuous_) { mode_ = mode_==Mode::flap ? Mode::free : Mode::flap; }
        input.flap = input.flap && observed.wingQueueHasRoom;
        // A manual beat adds phase-driven lift without changing the main mode.

        if (mode_!=previousMode) {
            exhaustedGlide_=false;
            hoverAnchor_=false;hoverIntegral_=0;if(!normalGroundHover_)autoHover_.reset();
            if(mode_==Mode::free) { speedBoost_=boostHold_=boostFadeAge_=boostFadeStart_=0; }
        }
        if (mode_ == Mode::free) {
            result.cost = t.sustainCost * dt;
            if (observed.stamina < result.cost) {
                if(continuousFlight()){
                    diagnostic::report("continuous.stamina-exhausted","release continuous flight",this,"SustainPerSecond",observed.stamina,result.cost);
                    reset();result.aborted=true;result.cost=0;return result;
                }
                mode_ = Mode::flap; exhaustedGlide_=true; result.cost = 0;
            }
        }
        // Retain the low hover above its floor, but do not carry floor beats
        // into open air when manual flight crosses a ledge.
        if (normalGroundHover_ && mode_==Mode::flap && !observed.supported &&
            observed.groundDistance>std::max(t.groundHoverHeight,t.groundBeatDistance)+groundBeatBand) {
            normalGroundHover_=false;
            autoHover_.reset();
        }
        controlledDescent_=!glideOnly_&&!continuous_&&!highSpeed_&&!normalGroundHover_&&!groundIdle_
            &&mode_==Mode::free && input.down
            &&observed.stamina-result.cost>=t.autoFlapCost;
        if(controlledDescent_!=wasDescending){
            if(controlledDescent_){
                // A tap during the rising half of hover must not turn that
                // oscillation into a permanent climb. Space owns its own apex.
                descentStart_=adaptiveHover_&&!autoHover_.followingClimb()&&!observed.manualWingStroke?
                    autoHover_.base():INFINITY;
                // Feather an automatic stroke already in progress instead of
                // finishing a hover impulse after the player asks to sink.
                if(adaptiveHover_&&observed.wingDown&&!observed.manualWingStroke&&supportBudget_>0&&
                   observed.downstrokeEnd>0&&observed.wingPhase>=0&&observed.wingPhase<observed.downstrokeEnd){
                    // Give up at most the requested change in velocity across
                    // the remaining arc. A slow sink still needs most of its lift.
                    const float left=std::max(.01f,1.f-observed.wingPhase/observed.downstrokeEnd);
                    supportBudget_=std::max(0.f,supportBudget_-t.descentSpeed/left);
                }
            }
            descentSink_=-velocity_.z;descentTrim_=0;
            autoHover_.reset();autoHover_.observe(observed.height);
        }
        // Only the descending-to-hover edge of a player's ordinary free flight.
        if(mode_!=Mode::free||previousMode!=Mode::free||input.down||input.flap||observed.manualWingStroke||observed.supported||
            highSpeed_||wasFast||continuous_||glideOnly_||normalGroundHover_||
            velocity_.z>=0||observed.stamina-result.cost<t.autoFlapCost) {
            releasePending_=false;releaseSink_=0;
        } else {
            if(wasDescending && !controlledDescent_)releasePending_=true;
            if(releasePending_ && (adaptiveHover_ || -velocity_.z>t.gravity)) {
                // Start shedding sink as the wings spread. The faster beat
                // and extra downstroke impulse still require the speed threshold.
                releasePending_=false;
                releaseSink_=-velocity_.z;
                releaseDistance_=std::clamp(releaseSink_/20.f,.001f,1.f); // Havok metres, full distance at 20 m/s.
            }
        }
        releaseRate_=releaseSink_>0 ? descentReleaseRate(-velocity_.z,t.gravity) : 1.f;
        if(releaseRate_>1) {
            releaseDownSeconds_=observed.autoDownstrokeSeconds/releaseRate_;
            releaseRemaining_=observed.downstrokeEnd>0 ?
                std::clamp(1.f-observed.wingPhase/observed.downstrokeEnd,0.f,1.f):0.f;
        }
        // Decay existing speed smoothly; a new accepted sprint beat refreshes
        // the hold and adds one bounded increment to the current bonus.
        float fadeDt=dt;
        if (boostHold_>0) { const float used=std::min(boostHold_,fadeDt);boostHold_-=used;fadeDt-=used; }
        if (speedBoost_>0 && fadeDt>0) {
            boostFadeAge_+=fadeDt;
            const float p=std::clamp(boostFadeAge_/t.flapSpeedFadeSeconds,0.0f,1.0f);
            speedBoost_=boostFadeStart_*(1-p*p*(3-2*p));
        }
        // Wait through a visible small beat. As soon as the player opens
        // the wings or pulls up, stop adding speed even during the blend.
        const float fold=sprintGliding()&&posture_==sprint::Posture::dive?
            std::min(observed.sprintFold,sprint::foldTarget(-elevation_,t.sprint)):0.f;
        const float priorDive=diveBoost_,priorBeat=speedBoost_;
        diveBoost_=sprint::diveBoost(diveBoost_,fold>0,-elevation_,dt,t.sprint);
        // Once native sprint + movement has actually entered high speed, request
        // the SAME beat as Space. Wait out an existing cooldown, cancel on exit,
        // and coalesce a simultaneous manual press into this one accepted beat.
        // Do not award speed or spend the request while the motion queue is full.
        const bool entryRequest=entryFlapPending_ && cooldown_<=0 && observed.wingQueueHasRoom;
        if(entryRequest)entryFlapPending_=false;
        const bool affordable=observed.stamina-result.cost-observed.reservedManualStamina >= t.flapCost;
        if (!affordable || previousMode!=mode_ || wasFast!=highSpeed_ || glideOnly_ || continuous_)
            bufferedFlapPress_=false;
        // One free slot remembers a fresh press through cooldown.
        if (input.flap && affordable && !glideOnly_ && !continuous_) bufferedFlapPress_=true;
        if (((bufferedFlapPress_ && observed.wingQueueHasRoom) || entryRequest) &&
            !glideOnly_ && !continuous_ && cooldown_<=0 && affordable) {
            bufferedFlapPress_=false;
            // Accept the beat now; its actual animation progress supplies lift later.
            cooldown_ = t.flapCooldown; result.flapped = true; // Paid by the visible downstroke.
            result.highSpeedEntryFlap=entryRequest;
            if (highSpeed_) {
                speedBoost_=std::min(speedBoost_+t.flapSpeedMultiplier-1,t.maxFlapSpeedMultiplier-1);
                boostHold_=t.flapSpeedHoldSeconds;boostFadeAge_=0;boostFadeStart_=speedBoost_;
            }
        }
        // Manual takeoff leaves the floor cycle without changing K's mode.
        if(result.flapped){normalGroundHover_=false;exhaustedGlide_=false;}
        float x = input.right, y = input.forward;
        const auto magnitude = std::hypot(x, y);
        if (magnitude > 1) { x /= magnitude; y /= magnitude; }
        const float sine = std::sin(input.yaw), cosine = std::cos(input.yaw);
        const float horizontalScale=horizontalMultiplier(input.sprint,t);
        const float forwardPlanar=y*(highSpeed_&&!sprintGliding()?std::cos(input.pitch):1.0f);
        const float targetX = (x * cosine + forwardPlanar * sine) * t.speed * horizontalScale;
        const float targetY = (forwardPlanar * cosine - x * sine) * t.speed * horizontalScale;
        const float fastVertical=highSpeed_?(-y*std::sin(input.pitch)*t.speed*horizontalScale):0;
        const bool driven=observed.wingbeatPropulsion && flying() && !observed.supported &&
            !highSpeed_ && !braking_ && !continuous_ && !normalGroundHover_ && !groundWingIdle(t);
        if(!driven || previousMode!=mode_)resetPropulsion();
        adaptiveHover_=driven && mode_==Mode::free && automaticHover();
        if(!adaptiveHover_||result.flapped){descentReturnBeats_=0;descentStart_=INFINITY;}
        else if(controlledDescent_)descentReturnBeats_=2;
        bool redirect=false;
        if(stunts_.ownsPath()){
            const auto travelNow=stunts_.advance(input.stuntInput,dt,cruise,t.gravity,cruise*t.sprint.diveSpeedMultiplier);
            velocity_={travelNow.x,travelNow.y,travelNow.z};
            reversing_=false;
        }else if(sprintGliding()){
            reversing_=false;
            if(!wasGliding)velocity_=travel;
            const float before=std::hypot(velocity_.x,velocity_.y,velocity_.z);
            float speed=std::hypot(velocity_.x,velocity_.y);
            const float heading=std::atan2(targetY,targetX);
            const float old=speed>.001f?std::atan2(velocity_.y,velocity_.x):heading;
            const float yaw=std::remainder(heading-old,6.28318530718f)*(1-std::exp(-t.turnResponse*dt));
            const float maxTurn=dt*2.8f*cruise/std::max(cruise,speed);
            const float angle=old+std::clamp(yaw,-maxTurn,maxTurn);
            sprint::Glide::advance(speed,velocity_.z,elevation_*sprint::degreesToRadians,cruise,
                t.gravity,t.glideFall,t.sprint.diveSpeedMultiplier,dt);
            if(!manualGlide())sprint::Glide::adjustSpeed(speed,velocity_.z,before,cruise,fold,
                diveBoost_,priorDive,speedBoost_,speedBoost_-priorBeat,t.sprint,dt);
            velocity_.x=std::cos(angle)*speed;velocity_.y=std::sin(angle)*speed;
        }else if(driven){
            reversing_=false;
            redirect=propulsion_.prepare(dt,x*cosine+y*sine,y*cosine-x*sine,t.speed,t.drag,velocity_.x,velocity_.y);
        }else if (magnitude>0) {
            // Heading responds independently of acceleration. Retain horizontal
            // speed through a turn instead of braking both world axes to zero.
            const float oldSpeed=std::hypot(velocity_.x,velocity_.y);
            const float targetSpeed=std::hypot(targetX,targetY);
            const float heading=std::atan2(targetY,targetX);
            // Near-opposite requests brake through zero rather than inventing
            // a lateral U-turn. Keep this decision until the new velocity is
            // established, or the player changes the requested direction.
            if(reversing_ && (targetSpeed<=0.001f ||
                std::abs(std::remainder(heading-reversalHeading_,6.28318530718f))>0.5235987756f))
                reversing_=false;
            if(!reversing_ && oldSpeed>0.001f && targetSpeed>0.001f &&
                (velocity_.x*targetX+velocity_.y*targetY)/(oldSpeed*targetSpeed)<-0.95f){
                reversing_=true;reversalHeading_=heading;
            }
            if(reversing_){
                velocity_.x=approach(velocity_.x,targetX,t.acceleration,dt);
                velocity_.y=approach(velocity_.y,targetY,t.acceleration,dt);
                if(std::hypot(velocity_.x-targetX,velocity_.y-targetY)<=
                    std::max(0.001f,targetSpeed*0.005f))reversing_=false;
            }else{
            float angle=heading;
            if (oldSpeed>0.001f) {
                const float oldHeading=std::atan2(velocity_.y,velocity_.x);
                const float delta=std::remainder(heading-oldHeading,6.28318530718f);
                angle=oldHeading+delta*(1-std::exp(-t.turnResponse*dt));
            }
            const float speed=approach(oldSpeed,targetSpeed,t.acceleration,dt);
            velocity_.x=std::cos(angle)*speed;velocity_.y=std::sin(angle)*speed;
            }
        } else {
            reversing_=false;
            velocity_.x=approach(velocity_.x,0,t.drag,dt);
            velocity_.y=approach(velocity_.y,0,t.drag,dt);
        }
        if(continuousFlight()&&!highSpeed_) {
            if(!std::isfinite(observed.height)) {
                diagnostic::report("flight.height-nonfinite","abort flight",this,"continuous flight",observed.height);
                reset();result.aborted=true;return result;
            }
            if(!hoverAnchor_){hoverHeight_=observed.height;hoverIntegral_=0;hoverAnchor_=true;}
            const float descent=std::clamp(t.descentSpeed,.5f,8.f);
            const float climb=input.up?t.continuousRiseSpeed:input.down?-descent:0;
            if(input.up||input.down){hoverHeight_=observed.height;hoverIntegral_=0;}
            const float error=hoverHeight_-observed.height;
            hoverIntegral_=std::clamp(hoverIntegral_+6.0f*error*dt,-highSpeedHeightCorrectionSpeed,highSpeedHeightCorrectionSpeed);
            const float target=climb+4.0f*error+hoverIntegral_;
            velocity_.z=approach(velocity_.z,target,t.acceleration,dt);
            velocity_.z=std::clamp(velocity_.z,-descent-highSpeedHeightCorrectionSpeed,t.continuousRiseSpeed+highSpeedHeightCorrectionSpeed);
        } else if(glideOnly_) {
            const float change=t.glideDeceleration*dt;
            glideFallLimit_+=std::clamp(t.glideFall-glideFallLimit_,-change,change);
            velocity_.z=std::max(velocity_.z-t.gravity*dt,-glideFallLimit_);
        } else if (mode_ == Mode::flap && !highSpeed_&&!normalGroundHover_) {
            // Keep the player's configured descent speed without buying automatic lift.
            // Ease back to that speed even when entering manual flight from a fast dive.
            if(observed.stamina-result.cost>=t.autoFlapCost)exhaustedGlide_=false;
            const float sink=exhaustedGlide_?t.glideFall:t.descentSpeed;
            velocity_.z += std::clamp(-sink-velocity_.z, -t.gravity*dt, t.gravity*dt);
        } else if(!highSpeed_) {
            if(!std::isfinite(observed.height)) {
                diagnostic::report("flight.height-nonfinite","abort flight",this,"free flight",observed.height);
                reset();result.aborted=true;return result;
            }
            // Both modes integrate their own momentum using the same gravity.
            // Native gravity is leased off for the owned full-flight controller.
            // Do not feed an engine/external velocity rewrite back into this state.
            autoHover_.observe(observed.height);
            velocity_.z-=t.gravity*dt;
            // Track the current altitude during descent. On release, preserve
            // an ongoing manual climb while scheduling hover at the new height.
            if(controlledDescent_||wasDescending){
                const bool limitRelease=wasDescending&&!controlledDescent_&&std::isfinite(descentStart_);
                autoHover_.descend(limitRelease?std::min(observed.height,descentStart_):observed.height);
                if(!controlledDescent_&&!limitRelease&&velocity_.z>0)autoHover_.manualClimb();
            }
            // Open wings can shed downward speed while returning to the next
            // power stroke. Leave a small sink: only a visible downstroke may
            // reverse the fall. A hidden or unaffordable wing cannot brake.
            if((releaseRate_>1 || (adaptiveHover_&&releaseSink_>0)) && observed.wingWeight>=.5f && observed.wingPhase>=observed.downstrokeEnd &&
                observed.wingPhase<=1 && observed.stamina-result.cost>=t.autoFlapCost) {
                const float distance=std::max(0.f,releaseDistance_+autoHover_.offset());
                const float allowedSink=releaseSink_*std::sqrt(distance/releaseDistance_);
                velocity_.z=std::max(velocity_.z,-std::max(.25f,allowedSink));
            }
            if(result.flapped)autoHover_.manualClimb();
            // The current automatic beat can be redirected immediately. Late
            // in the downstroke there is too little travel left, so request one
            // shorter return as well, only if the direction is still being held.
            const bool canMove=adaptiveHover_ && !wasFast && !result.flapped && !observed.manualWingStroke &&
                magnitude>.04f && releaseRate_<=1;
            if(!canMove)followupBeat_=false;
            if(canMove && (redirect || (followupBeat_&&!observed.wingBusy))){
                followupBeat_=observed.wingBusy && observed.wingDown &&
                    observed.wingPhase>=.50f*observed.downstrokeEnd;
                if(observed.wingBusy || (observed.wingQueueHasRoom &&
                   observed.stamina-result.cost-observed.reservedAutoStamina>=t.autoFlapCost))
                    result.movementBeat=true;
            }
            if(!groundIdle_&&groundIdleGrace_<=0&&!observed.wingBusy&&!result.flapped
                &&autoHover_.due(velocity_.z,t.gravity,observed.autoLeadSeconds,
                    observed.autoDownstrokeSeconds,t.autoFlapImpulse)) {
                if(observed.stamina-result.cost-observed.reservedAutoStamina>=t.autoFlapCost) {
                    result.automaticFlapped=true; // Reserve now; pay only on visible downstroke progress.
                    if(adaptiveHover_ && !controlledDescent_ && releaseRate_<=1 && observed.autoLeadSeconds>0){
                        // The altitude controller may see an overdue hover on
                        // release. Keep a return arc instead of snapping up.
                        const float minimum=descentReturnBeats_?.8f*observed.autoLeadSeconds:.16f;
                        result.raiseLimit=std::max(minimum,autoHover_.safeRaise(velocity_.z,t.gravity,
                            observed.autoLeadSeconds,observed.autoDownstrokeSeconds,t.autoFlapImpulse)-dt);
                    }
                } else {
                    mode_=Mode::flap;exhaustedGlide_=true;normalGroundHover_=false;controlledDescent_=false;autoHover_.reset();
                    velocity_.z=std::max(velocity_.z,-t.glideFall);
                }
            }
        } else {
            if (!std::isfinite(observed.height)) {
                diagnostic::report("flight.height-nonfinite","abort flight",this,"high speed",observed.height);
                reset();result.aborted=true;return result; }
            if (!hoverAnchor_ || sprintGliding()) {
                hoverHeight_=observed.height;hoverIntegral_=0;hoverAnchor_=!sprintGliding();
            }
            if(!stunts_.ownsPath()&&sprintGlide_.returning()){
                // Follow the exit arc directly. Feeding its first displacement
                // to the altitude servo would amplify the incoming dive speed.
                velocity_.z=sprintGlide_.resume(fastVertical,dt);
                hoverHeight_=observed.height;hoverIntegral_=0;
            }else if(!sprintGliding()){
                const float climb=braking_?0.f:fastVertical; // A held reversal climbs or dives after the brake.
                // Track the commanded path after the glide handoff.
                hoverHeight_+=climb*dt;
                // Do not accumulate an unreachable descent while skimming a retained floor.
                if(groundRetained_&&hoverHeight_<observed.height){
                    hoverHeight_=observed.height;
                    hoverIntegral_=std::max(0.f,hoverIntegral_);
                }
                const float error=hoverHeight_-observed.height;
                // Actual-height feedback compensates gravity applied between our
                // velocity writes. Clamp integral/velocity; never teleport/no-clip.
                hoverIntegral_=std::clamp(hoverIntegral_+6.0f*error*dt,-highSpeedHeightCorrectionSpeed,highSpeedHeightCorrectionSpeed);
                const float limit=t.speed*horizontalScale+highSpeedHeightCorrectionSpeed;
                velocity_.z=std::clamp(climb+4.0f*error+hoverIntegral_,-limit,limit);
            }
        }
        if(groundRetained_)velocity_.z=std::max(0.0f,velocity_.z);
        // Near the floor below, keep the normal cadence and aim at that floor,
        // so a slope or new floor never inherits an old altitude. Farther away
        // slow down; the band between keeps one beat's apex from flickering.
        if(!normalGroundHover_)groundDescending_=false;
        else if(std::isfinite(observed.groundDistance)&&std::isfinite(observed.height)){
            const float distance=std::max(0.f,observed.groundDistance);
            if(distance<=t.groundBeatDistance)groundDescending_=false;
            else if(distance>t.groundBeatDistance+groundBeatBand)groundDescending_=true;
            if(!groundDescending_)autoHover_.settle(observed.height-distance+t.groundHoverHeight);
        } else if(!observed.supported&&velocity_.z<0)groundDescending_=true;
        // Average out the per-beat swing; start from the real speed on entry.
        if(!groundDescending_&&!automaticDescent()){descentSink_=-velocity_.z;descentTrim_=0;}
        else {
            descentSink_+=(-velocity_.z-descentSink_)*std::min(1.f,dt/groundSinkSmoothing);
            // Learn only near the target, not while the fall is still building.
            const float error=descentSink_-std::clamp(t.descentSpeed,.5f,8.f);
            if(std::abs(error)<1)descentTrim_=std::clamp(descentTrim_+error*dt/(t.gravity*groundDescentTrimSeconds),-.5f,.5f);
        }
        if(braking_){velocity_.x=brakeX_;velocity_.y=brakeY_;}
        else if(travelZ_!=0){
            travelZ_=highSpeed_?0.f:approach(travelZ_,0,t.acceleration,dt);
            if(std::abs(travelZ_)<.02f)travelZ_=0;
        }
        carriedZ_=travelZ_;
        if(stunts_.rolling())stunts_.followRoll(dt,{velocity_.x,velocity_.y,velocity_.z},input.yaw,cruise);
        return result;
    }
    void resetPropulsion(){
        propulsion_.reset();followupBeat_=adaptiveHover_=false;supportBudget_=-1;descentReturnBeats_=0;descentStart_=INFINITY;
    }
    bool movementEnabled()const{return adaptiveHover_;}
    float descentSpread(const WingMotion& motion,const Tuning& t)const{
        if(!adaptiveHover_||!controlledDescent_||motion.hasManualStroke())return 0;
        // A lighter support stroke stays closer to the extended, flexing
        // glide pose. Leave the bulk of the power stroke visible even at zero lift.
        const float load=supportBudget_<0?1.f:std::clamp(supportBudget_/t.autoFlapImpulse,0.f,1.f);
        return std::lerp(.44f,.23f,load);
    }
    void applyAutomaticWingLift(const WingMotion& motion,const WingTiming& timing,const Tuning& t){
        const bool start=motion.automaticLiftStartsStroke();
        if(start){
            if(!controlledDescent_&&descentReturnBeats_)--descentReturnBeats_;
            supportBudget_=-1;
            if(adaptiveHover_){
                const float down=motion.activeDownSeconds();
                if(!controlledDescent_){
                    // A Space climb must finish reaching its own apex. A
                    // movement stroke on the way up can still thrust sideways.
                    if(autoHover_.followingClimb() && velocity_.z>0){
                        supportBudget_=0;
                    }else{
                        // When the release brake already pays for arresting
                        // the fall, do not buy that same lift again for hover.
                        const float vz=releaseRate_>1?0.f:velocity_.z;
                        supportBudget_=autoHover_.supportImpulse(vz,t.gravity,down,
                            motion.movementStroke()?timing.movementUpSeconds():timing.upstrokeSeconds,
                            timing.downstrokeSeconds,t.autoFlapImpulse);
                    }
                }else{
                    // Target the mean sink over one cycle. The lift delivered
                    // by this power stroke acts for the interval remaining
                    // after its centroid, about 44% into the downstroke.
                    const float up=motion.movementStroke()?timing.movementUpSeconds():timing.upstrokeSeconds;
                    const float period=down+up;
                    const float error=.5f*t.gravity*period-t.descentSpeed-velocity_.z;
                    supportBudget_=std::clamp(error*period/std::max(.01f,period-.44f*down),0.f,t.autoFlapImpulse);
                }
            }
        }
        applyWingLift(motion.automaticLiftFraction(),start,t,true,adaptiveHover_?supportBudget_:-1.f);
    }
    void applyWingPropulsion(const WingMotion& motion,const Tuning& t){
        propulsion_.settle(motion,mode_==Mode::free,t.speed,t.lift,t.autoFlapImpulse,t.gravity,velocity_.x,velocity_.y);
    }
    // Called once per rendered downstroke sample, after the animation policy.
    // No timer fallback: an absent/held/hidden clip cannot produce phantom lift.
    void applyWingLift(float fraction, bool firstSample, const Tuning& t,bool automatic=false,float support=-1.f) {
        if(automatic&&!t.endFlightOnGround&&t.groundWingIdle&&(groundRetained_||groundIdleGrace_>0))return;
        if (!active_ || glideOnly_ || highSpeed_ || continuous_ || !std::isfinite(fraction) || fraction<=0) { return; }
        if(!automatic)normalGroundHover_=false;
        if(mode_==Mode::free||(automatic&&(normalGroundHover_||controlledDescent_))){
            if(firstSample){
                if(automatic){
                    if(support!=0 || !autoHover_.followingClimb() || velocity_.z<=0)autoHover_.automaticDownstroke();
                }
                else {autoHover_.manualClimb();velocity_.z=std::max(0.0f,velocity_.z);}
            }
            fraction=std::min(fraction,1.f);
            const float automaticBudget=support>=0?std::min(support,t.autoFlapImpulse):t.autoFlapImpulse;
            float lift=(automatic?automaticBudget:t.lift)*fraction;
            if(automatic && releaseRate_>1 && velocity_.z<0) {
                // A paid downswing can spend extra impulse only on existing downward
                // momentum. The regular beat still supplies the return to hover.
                const float sink=-velocity_.z;
                const float distance=std::max(.12f,releaseDistance_+autoHover_.offset());
                const float deceleration=sink*sink/(2.f*distance);
                const float remaining=std::clamp(releaseRemaining_+fraction,fraction,1.f);
                const float budget=std::max((t.gravity+deceleration)*releaseDownSeconds_,
                    sink/remaining+t.gravity*releaseDownSeconds_);
                const float extra=std::max(0.f,budget-automaticBudget)*fraction;
                lift+=std::min(sink,extra);
            }
            // Cap only the newly added lift. An inherited faster upward velocity
            // must not be abruptly cut to MaxRise. Only a manual stroke keeps
            // the existing fall-arrest behavior; automatic beats add lift gradually.
            // Near a retained floor, automatic beats coast up to the low hover
            // reference instead of spending their whole airborne budget.
            float ceiling=t.maxRise;
            if(automatic&&!t.endFlightOnGround&&!t.groundWingIdle&&autoHover_.grounded())
                ceiling=std::min(ceiling,autoHover_.riseCeiling(t.gravity));
            velocity_.z+=std::min(lift,std::max(0.0f,ceiling-velocity_.z));return;
        }
        if(automatic)return;
        if (firstSample) { velocity_.z=std::max(0.0f,velocity_.z); }
        velocity_.z=std::min(velocity_.z+t.lift*std::min(fraction,1.0f),t.maxRise);
    }
    // A resolved ceiling contact must not leave stored upward momentum.
    void ceilingContact() {
        if(!active_)return;
        // The next sprint step starts from the measured height, including after a pitch reversal.
        stunts_.obstruct();
        if(highSpeed_){hoverAnchor_=false;hoverIntegral_=0;sprintGlide_.ceilingContact();}
        velocity_.z=std::min(velocity_.z,0.f);
        travelZ_=std::min(travelZ_,0.f);
    }
    // Resume at the skill's actual destination; never pull toward the old
    // hover anchor or inherit the native dash's large temporary velocity.
    bool resumeAfterNativeTravel(float height) {
        if(!active_||!std::isfinite(height))return false;
        clearStunt();sprintGlide_.reset();resetPropulsion();velocity_={};dropTravel();reversing_=false;hoverAnchor_=false;hoverIntegral_=0;contact_=0;
        releasePending_=false;releaseSink_=0;releaseRate_=1;
        normalGroundHover_=false;autoHover_.reset();autoHover_.observe(height);
        entryFlapPending_=bufferedFlapPress_=false;return true;
    }
    void rejectAutomaticStroke(const Tuning& t){
        if(!automaticHover())return;
        releasePending_=false;releaseSink_=0;releaseRate_=1;
        resetPropulsion();mode_=Mode::flap;exhaustedGlide_=true;bufferedFlapPress_=false;normalGroundHover_=false;autoHover_.reset();controlledDescent_=false;velocity_.z=std::max(velocity_.z,-t.glideFall);
    }
private:
    void dropTravel(){braking_=false;travelZ_=carriedZ_=0;}
    bool active_{}, leftGround_{},glideOnly_{},highSpeed_{},continuous_{},groundRetained_{},groundIdle_{};
    bool normalGroundHover_{},groundDescending_{};
    static constexpr float groundBeatBand=.25f; // Havok units above GroundBeatDistance.
    // Sink-speed feedback: seconds of smoothing, seconds to close the error,
    // seconds for the trim to absorb a steady error, and the slowest beat
    // while still falling slower than the target.
    static constexpr float groundSinkSmoothing=.8f,groundDescentResponse=1.5f,groundDescentTrimSeconds=3.f,groundDescentMinimumRate=.25f;
    float descentSink_{},descentTrim_{};
    bool releasePending_{};
    float releaseRate_{1},releaseDistance_{},releaseSink_{},releaseDownSeconds_{},releaseRemaining_{};
    bool entryFlapPending_{};
    bool bufferedFlapPress_{};
    bool exhaustedGlide_{};
    bool controlledDescent_{};
    bool reversing_{};
    float reversalHeading_{};
    Mode mode_{Mode::flap};
    WingPropulsion propulsion_;
    bool followupBeat_{},adaptiveHover_{};
    float supportBudget_{-1};
    unsigned descentReturnBeats_{};
    float descentStart_{INFINITY};
    Vec3 velocity_{};
    // Sprint brake: its horizontal velocity, its vertical travel on top of
    // velocity_.z, and the vertical travel commanded for the last step.
    bool braking_{};
    float brakeX_{},brakeY_{},travelZ_{},carriedZ_{};
    float glideFallLimit_{};
    float cooldown_{}, age_{}, contact_{},groundIdleGrace_{};
    float speedBoost_{},boostHold_{},boostFadeAge_{},boostFadeStart_{};
    sprint::Glide sprintGlide_;
    stunt::Controller stunts_;
    stunt::Gestures gestures_;
    float diveBoost_{},elevation_{};
    sprint::Posture intent_{sprint::Posture::level},posture_{sprint::Posture::level};
    bool hoverAnchor_{};
    float hoverHeight_{},hoverIntegral_{};
    AutoHover autoHover_;
};
}
