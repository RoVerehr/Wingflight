#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "wing_blend.hpp"

// Sprint (high-speed) flight split by flight-path angle (WF-066):
//   climb  steeper than ClimbAngle up: continuous large wingbeats; Space acceleration is unavailable
//   level  from DiveAngle down to ClimbAngle up: small wingbeats
//   dive   steeper than DiveAngle down: the glide pose; the wings fold with the AWU
//          fold clip and speed builds as the dive steepens, so a shallow dive is
//          an ordinary open glide
//   openGlide  Jump held, or carrying surplus airspeed out of a dive
namespace wingflight::sprint {
// [SprintFlight]. Angles are degrees of the flight path from horizontal.
struct Settings {
    float climbAngle{20};
    float diveAngle{10};           // Degrees below horizontal where the glide and dive start.
    float fullFoldAngle{70};      // Full fold and the highest dive speed.
    float maxFoldPercent{90};     // AWU fold clip progress reached at fullFoldAngle.
    float diveSpeedMultiplier{2}; // Sprint speed multiplier at fullFoldAngle.
    float diveAcceleration{0.9f}; // Multiplier gained per second diving straight down; times sin(angle).
    float diveSpeedFadeSeconds{3};
    float diveShakePercent{3};    // Small fold flutter while diving.
    float glideFlutterPercent{30}; // Share of the spread loop's flutter (motion and sound) kept in the sprint glide.
};
enum class Posture : std::uint8_t { level, climb, dive, openGlide };

inline constexpr float degreesToRadians=0.01745329252f;
inline constexpr float pitchLimit=1.50f;
inline constexpr float maxFoldAngle=85.94f; // Largest reachable setting in hundredths of a degree.
static_assert(maxFoldAngle*degreesToRadians<=pitchLimit&&(maxFoldAngle+.01f)*degreesToRadians>pitchLimit);
inline bool foldAnglesOrdered(const Settings& s){return s.fullFoldAngle+1e-5f>=s.diveAngle+1.f;}
// A posture is kept until the angle falls this far back past its threshold.
inline constexpr float postureHysteresis=2.f;
inline constexpr float diveShakeHertz=3.f;
// Longest wait for the current small wingbeat to finish before a glide starts
// (one AWU fast beat is about 0.83 s at the default sprint playback rate).
inline constexpr float glideEntryWaitSeconds=1.0f;
// Both large strokes and spread wings ease toward the same small-beat
// pose. Its playback starts at ~65% weight, about 0.29 s into this blend.
// A quick camera sweep through level can thus cross without a stray flap.
inline constexpr float levelResponse=.78f;
inline constexpr float climbResponse=.48f;

// Elevation of Flight's commanded high-speed path, degrees, positive up:
// horizontal = hypot(right, forward*cos(pitch)), vertical = -forward*sin(pitch).
inline float pathElevation(float right,float forward,float pitch){
    const float horizontal=std::hypot(right,forward*std::cos(pitch)),vertical=-forward*std::sin(pitch);
    if(!std::isfinite(horizontal)||!std::isfinite(vertical)||horizontal+std::abs(vertical)<1e-4f)return 0;
    return std::atan2(vertical,horizontal)/degreesToRadians;
}
inline Posture classify(Posture previous,float elevation,const Settings& s){
    const float climb=s.climbAngle-(previous==Posture::climb?postureHysteresis:0.f);
    const float dive=s.diveAngle-(previous==Posture::dive?postureHysteresis:0.f);
    if(elevation>climb)return Posture::climb;
    if(-elevation>dive)return Posture::dive;
    return Posture::level;
}
// Extra speed multiplier, gravity-like: it builds at DiveAcceleration x sin(angle)
// per second (steeper dives accelerate harder, as gravity along the path does)
// up to a limit that also rises with sin(angle), the full DiveSpeedMultiplier at
// FullFoldAngle. It fades over DiveSpeedFadeSeconds once the dive is shallower.
inline float diveBoost(float boost,bool diving,float downDegrees,float dt,const Settings& s){
    const float extra=std::max(0.f,s.diveSpeedMultiplier-1);
    const float full=std::sin(std::clamp(s.fullFoldAngle,1.f,89.f)*degreesToRadians);
    const float cap=diving?extra*std::clamp(std::sin(std::clamp(downDegrees,0.f,90.f)*degreesToRadians)/full,0.f,1.f):0.f;
    if(!std::isfinite(boost)||!std::isfinite(dt)||dt<=0)return std::isfinite(boost)?boost:0.f;
    const float slope=std::sin(std::clamp(downDegrees,0.f,90.f)*degreesToRadians);
    if(boost<cap)return std::min(cap,boost+std::max(0.f,s.diveAcceleration)*slope*dt);
    return std::max(cap,boost-std::max(extra,.25f)/std::max(.1f,s.diveSpeedFadeSeconds)*dt);
}
// AWU fold clip progress for a dive angle: 0 at DiveAngle, MaxFoldPercent at FullFoldAngle.
inline float foldTarget(float downDegrees,const Settings& s){
    const float span=std::max(1.f,s.fullFoldAngle-s.diveAngle);
    const float p=std::clamp((downDegrees-s.diveAngle)/span,0.f,1.f);
    return std::clamp(s.maxFoldPercent,0.f,100.f)/100*p*p*(3-2*p);
}
// The fast clip passed `mark` between two frames (wrapping at 1).
inline bool crossed(float last,float now,float mark){
    if(!std::isfinite(last)||!std::isfinite(now)||last<0)return false;
    return now>=last?last<mark&&mark<=now:(last<mark||mark<=now);
}

struct WingFrame {
    Posture posture{Posture::level};
    float climb{};   // Smoothed climb-loop share (removes the high-speed power counter-pitch).
    float glide{};   // Smoothed glide share in place of the small wingbeat.
    float fold{};    // AWU fold clip progress, including the dive shake.
    bool gliding{};  // The glide pose is the target.
};
// Glide/fold/climb blends for the visible wings.
// Level flight keeps the small wingbeat. Entering a dive from it, the current
// beat finishes first: the glide starts where the fast clip passes its entry
// phase (the pose it was entered from), so the glide picks up from a matching
// pose. The hidden fast clip parks at that same phase and resumes from it.
class Rhythm {
public:
    void reset(){*this=Rhythm{};}
    // Last displayed fold, excluding the small cosmetic dive shake.
    float foldProgress()const{return fold_.value();}
    float powerResponse(float configured,bool toPower,bool climbing)const{
        if(toPower)return climbing?std::max(climbResponse,configured):configured;
        return climb_.value()>.001f?std::max(levelResponse,configured):configured;
    }
    // elevation: path degrees, positive up.
    WingFrame update(const Settings& s,float dt,bool sprinting,Posture posture,float elevation,
        float fastPhase,float fastEntry,float fastWeight=1.f,float fastRate=1.f,bool descendDive=false){
        if(!std::isfinite(dt)||dt<0)dt=0;
        dt=std::min(dt,0.1f);
        if(!sprinting){
            active_=gliding_=waiting_=false;posture_=Posture::level;lastPhase_=-1;
            return settle(dt,0,0,0,0,Posture::level);
        }
        time_+=dt;
        // Explicit wing commands blend from the visible pose immediately.
        // Only a camera-led dive waits for the small beat to complete.
        if(posture==Posture::openGlide||(descendDive&&posture==Posture::dive)){gliding_=true;waiting_=false;}
        else if(posture!=Posture::dive){gliding_=waiting_=false;}
        else if(!gliding_){
            // A camera sweep from climb passes through level even while
            // the fast clip is still parked under the large beat. Only
            // finish a small stroke that actually reached playback.
            const bool playing=fastWeight>=.65f&&fastRate>.011f&&climb_.value()<.10f;
            if(!playing)waiting_=false;
            else if(!waiting_&&active_&&posture_==Posture::level){waiting_=true;wait_=0;}
            if(!waiting_)gliding_=true;
            else{
                wait_+=dt;
                if(crossed(lastPhase_,fastPhase,fastEntry)||wait_>=glideEntryWaitSeconds){gliding_=true;waiting_=false;}
            }
        }
        active_=true;posture_=posture;
        lastPhase_=std::isfinite(fastPhase)?fastPhase:-1;
        const float fold=gliding_&&posture==Posture::dive?foldTarget(-elevation,s):0.f;
        auto frame=settle(dt,gliding_?1.f:0.f,fold,posture==Posture::climb?1.f:0.f,
            std::clamp(s.diveShakePercent,0.f,100.f)/100,posture);
        frame.gliding=gliding_;
        return frame;
    }
private:
    static WingBlend zero(){WingBlend b;b.reset(0);return b;}
    WingFrame settle(float dt,float glide,float fold,float climb,float shakeAmount,Posture posture){
        WingFrame f;f.posture=posture;
        f.glide=glide_.update(dt,glide,glide>glide_.value()?.45f:levelResponse);
        f.climb=climb_.update(dt,climb,.5f);
        const float folded=fold_.update(dt,fold,.35f);
        // The dive shake only starts once the wings are visibly folding.
        const float shakeIn=std::clamp((folded-.2f)/.2f,0.f,1.f);
        const float shake=shakeIn*shakeAmount*.5f*(1-std::cos(6.2831853f*diveShakeHertz*time_));
        f.fold=std::max(0.f,folded-shake);
        return f;
    }
    Posture posture_{Posture::level};
    bool active_{},gliding_{},waiting_{};
    float wait_{},lastPhase_{-1},time_{};
    WingBlend glide_=zero(),fold_=zero(),climb_=zero();
};
}
