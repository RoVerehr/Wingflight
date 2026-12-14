#pragma once
#include <algorithm>
#include <cmath>
#include "sprint_flight.hpp"

namespace wingflight::sprint {
// One inertial path, selected by the angle or by holding Jump. A change of
// wing position never discards the velocity that was earned in the dive.
class Glide {
public:
    static constexpr float holdSeconds=.20f;
    bool active()const{return manual_||automatic_;}
    bool manual()const{return manual_&&!descend_;}
    bool descendDive()const{return descend_;}
    bool deciding()const{return tracking_;}
    bool returning()const{return returnTime_>0;}
    void reset(){*this={};}
    void ceilingContact(){returnTime_=0;}
    void coastAfterStunt(float speed,float cruise,float vz){
        automatic_=speed>cruise;
        returnTime_=automatic_||manual_?0.f:returnDuration;
        returnZ_=vz;
    }
    bool update(bool eligible,bool press,bool held,bool released,bool descend,Posture intent,
                float dt,float speed,float cruise,float vz){
        if(!eligible){reset();return press;}
        const bool wasActive=active();
        // Descend takes priority without dropping a held Jump or changing
        // the camera's posture history. Releasing it restores both immediately.
        descend_=descend;
        const bool climbing=!descend_&&intent==Posture::climb;
        bool tap=false;
        if(!held){
            // Both edges can arrive in one game update.
            tap=!manual_&&!climbing&&(press || (tracking_&&released&&tapAllowed_));
            manual_=tracking_=false;
        }else if(press&&!manual_){
            tracking_=true;heldTime_=0;tapAllowed_=!climbing;
        }else if(tracking_){
            heldTime_+=dt;
            if(heldTime_+1.e-6f>=holdSeconds){tracking_=false;manual_=true;}
        }
        // Keep tracking the automatic path under the manual override. Letting
        // go while pointed down folds the wings without restarting the dive.
        if(descend_||intent==Posture::dive)automatic_=true;
        else if(speed<=cruise)automatic_=false;
        if(active())returnTime_=0;
        else if(wasActive){returnTime_=returnDuration;returnZ_=vz;}
        return tap;
    }
    Posture pose(Posture intent)const{
        if(descend_)return Posture::dive;
        if(manual_||(automatic_&&intent!=Posture::dive))return Posture::openGlide;
        return intent;
    }
    // Release resumes powered flight from the current path, not the altitude
    // from before the glide. Collisions and sprint exit cancel the handoff.
    float resume(float commanded,float dt){
        if(returnTime_<=0)return commanded;
        returnTime_=std::max(0.f,returnTime_-dt);
        return std::lerp(commanded,returnZ_,smooth(returnTime_/returnDuration));
    }
    // Steer the flight path without adding thrust. Only gravity can build
    // airspeed. Lift rotates the current velocity and drag removes energy.
    static void advance(float& planar,float& vz,float pitch,float cruise,float gravity,
                        float fallSpeed,float diveMultiplier,float dt){
        const float terminal=cruise*diveMultiplier;
        const int steps=std::max(1,static_cast<int>(std::ceil(dt*120.f)));
        const float h=dt/steps;
        for(int i=0;i<steps;++i){
            vz-=gravity*h;
            const float speed=std::hypot(planar,vz);
            const float ratio=speed/cruise;
            const float path=std::atan2(vz,planar);
            // A slow wing loses the authority to hold its nose up. It can
            // still pitch down and gain speed before the next pull.
            const float support=smooth((ratio-.52f)/.55f);
            const float target=pitch>0 ? pitch*support : pitch;
            // Gravity also bends the path down. At cruise the wing can
            // correct more of that drift than it can near a stall.
            const float response=std::clamp(gravity/fallSpeed*(1+3*ratio*ratio),2.f,12.f);
            const float arc=std::min(4.5f,2.65f*ratio)*h;
            const float turn=std::clamp((target-path)*(1-std::exp(-response*h)),-arc,arc);
            // At terminal speed a vertical dive balances gravity. Pulling
            // through a large angle or holding up in a stall bleeds speed.
            const float fraction=std::min(1.f,speed/terminal);
            const float drag=(.65f+.35f*fraction*fraction)/(diveMultiplier*diveMultiplier)
                +.85f*std::max(0.f,pitch)*(1-support);
            const float next=speed/(1+gravity*speed*h*drag/(cruise*cruise)+.018f*std::abs(turn));
            planar=std::max(0.f,std::cos(path+turn)*next);
            vz=std::sin(path+turn)*next;
        }
    }
    // Add only the folded dive assistance and the newly accepted share of a
    // short tap. Never accelerate back to a speed target while coasting.
    static void adjustSpeed(float& planar,float& vz,float before,float cruise,
                            float fold,float bonus,float oldBonus,float beat,float beatGain,
                            const Settings& s,float dt){
        const float speed=std::hypot(planar,vz);
        if(speed<.0001f)return;
        float next=speed;
        if(fold>0 && bonus>0 && vz<0){
            const float slope=-vz/speed;
            const float gain=cruise*s.diveAcceleration*dt*slope*std::min(1.f,fold/.8f);
            const float cap=cruise*(1+bonus+beat-beatGain);
            next+=std::clamp(cap-speed,0.f,gain);
        }else if(oldBonus>bonus){
            // After opening, let drag or the configured fade bleed the
            // surplus, whichever is faster. A climb can consume it sooner.
            next=std::min(next,std::max(cruise,before-cruise*(oldBonus-bonus)));
        }
        const float scale=(next+cruise*beatGain)/speed;
        planar*=scale;vz*=scale;
    }
private:
    static float smooth(float x){x=std::clamp(x,0.f,1.f);return x*x*(3-2*x);}
    static constexpr float returnDuration=.32f;
    float heldTime_{},returnTime_{},returnZ_{};
    bool tracking_{},manual_{},automatic_{},tapAllowed_{},descend_{};
};
}
