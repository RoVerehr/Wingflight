#pragma once
#include "wing_motion.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace wingflight {
// Ordinary flight only. The simulation supplies the world-space stick and
// accounts for drag before the visual controller settles the current beat.
// All impulse amounts below are horizontal changes of velocity (m/s).
class WingPropulsion {
public:
    void reset(){*this={};}
    void cancelFrame(){dt_=0;}

    // A key edge or a deliberate turn (including W -> W+D) can redirect
    // the current beat. Keep the last requested world heading, not body yaw.
    bool prepare(float dt,float x,float y,float speed,float drag,float& vx,float& vy){
        if(!std::isfinite(x)||!std::isfinite(y)){reset();x=y=0;}
        dt_=dt;
        const float magnitude=std::hypot(x,y);
        bool kick=false;
        if(magnitude<.04f)command_=false;
        if(magnitude>=.08f && (!command_ || x*headingX_+y*headingY_<.79f*magnitude)){
            command_=true;headingX_=x/magnitude;headingY_=y/magnitude;kick=true;
        }
        const float incoming=std::hypot(vx,vy);
        const float alignment=incoming>.00001f && magnitude>0?
            std::clamp((vx*x+vy*y)/(incoming*magnitude),-1.f,1.f):0.f;
        const float aligned=std::max(0.f,alignment);
        targetX_=speed*x;targetY_=speed*y;targetSpeed_=speed*magnitude;
        reversing_=incoming>.25f*speed && alignment<-.70f;

        float resistance=drag;
        if(magnitude>0){
            // A quick tap from hover should leave impulse for a second correction.
            if(held_==0)fine_=incoming<speed*.25f;
            held_=std::min(.30f,held_+dt);
            const float tracking=incoming<=targetSpeed_+.001f?1.f:targetSpeed_/incoming;
            resistance*=1-.88f*aligned*tracking;
            // Present more area to the airflow when crossing or opposing travel.
            resistance+=(.8f+1.75f*std::max(-alignment,0.f))*drag*(1-aligned);
        }else held_=0;
        // Releasing the stick keeps the ordinary coast, without a brake animation.
        const float decay=std::exp(-resistance*dt);
        vx*=decay;vy*=decay;
        return kick;
    }

    void settle(const WingMotion& motion,bool freeFlight,float speed,float lift,float autoLift,
                float gravity,float& vx,float& vy){
        const float dt=std::exchange(dt_,0.f);
        if(dt<=0)return;
        if(!motion.visibleProgress()||motion.charge().due){clearReserve();return;}
        if(!freeFlight||motion.liftStartsStroke()||motion.automaticLiftStartsStroke())clearReserve();

        const float budget=std::min(1.15f*speed,.85f*autoLift);
        const float manual=std::min(1.15f*speed,.85f*lift);
        const float earned=motion.liftFraction()*manual+motion.automaticLiftFraction()*budget;
        const float dx=targetX_-vx,dy=targetY_-vy;
        const float gap=std::hypot(dx,dy);
        float limit=gap;
        if(fine_&&freeFlight){
            const float ramp=std::clamp((held_-.075f)/.095f,0.f,1.f);
            limit=std::min(gap,dt*budget*(.86f+5.84f*ramp*ramp));
        }
        float impulse=0;
        if(earned>0){
            age_=0;
            if(targetSpeed_>0)impulse=std::min(limit,earned);
            // Only unused impulse can carry into recovery, never across two beats.
            // A longer return must still cover a short tap and a correction.
            if(freeFlight)reserve_=std::min(.40f*budget,reserve_+(earned-impulse));
        }else if(reserve_>0){
            age_+=dt;
            // A hover beat supports the body for approximately impulse / gravity.
            if(age_>std::clamp(1.35f*autoLift/gravity,.6f,1.8f))clearReserve();
            // Keep the slight speed ripple at cruise. Save assistance for starts
            // and turns, and allow drag to slow a fast reversal before pushing.
            if(targetSpeed_>0 && gap>.20f*targetSpeed_){
                impulse=std::min({limit,reserve_,dt*budget*(reversing_?.85f:1.55f)});
                reserve_-=impulse;
            }
        }
        if(impulse>0 && gap>0){
            const float part=impulse/gap;
            vx+=part*dx;vy+=part*dy;
        }
    }
private:
    void clearReserve(){reserve_=age_=0;}
    float dt_{},targetX_{},targetY_{},targetSpeed_{};
    float held_{},reserve_{},age_{};
    float headingX_{},headingY_{};
    bool command_{};
    bool fine_{},reversing_{};
};
}
