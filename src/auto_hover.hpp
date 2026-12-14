#pragma once
#include <algorithm>
#include <cmath>
#include "diagnostics.hpp"

namespace wingflight {
// An altitude reference schedules real wingbeats; it never prescribes a bob
// curve, sets position, brakes the apex, or cancels downward momentum.
class AutoHover {
public:
    void reset(){*this={};}
    void observe(float height){
        if(!known_){base_=height;known_=true;}
        height_=height;
        if(followManual_)base_=std::max(base_,height);
    }
    void manualClimb(){followManual_=true;ground_=false;}
    void automaticDownstroke(){followManual_=false;}
    void descend(float height){base_=height;followManual_=false;}
    // The whole hover moves with a sprint brake's vertical travel. A climb that
    // a ceiling stopped must not leave the reference above it.
    void carry(float rise){
        if(!known_||!std::isfinite(rise))return;
        base_+=rise;
        if(rise>0)base_=std::min(base_,height_+rise+1.5f);
    }
    // A retained floor sets a low reference. Its automatic beats only reach
    // that height: the floor has absorbed the fall an airborne beat cancels.
    void settle(float base){base_=base;known_=true;followManual_=false;ground_=true;}
    bool grounded() const{return ground_;}
    float riseCeiling(float gravity) const{
        return std::sqrt(2.0f*std::max(0.0f,gravity)*std::max(0.0f,base_-height_));
    }
    // Estimate the impulse needed to reach the hover reference at the next
    // low point. Lift is front-loaded: the centroid of our variable-rate
    // downstroke is about 44% of the way through it. Never pull down or add
    // the full hover impulse just because a movement beat was requested.
    float supportImpulse(float vz,float gravity,float down,float up,float regularDown,float maximum)const{
        if(!known_||ground_)return maximum;
        const float horizon=down+up+.44f*regularDown;
        const float remaining=horizon-.44f*down;
        const float drop=.5f*gravity*horizon*horizon-vz*horizon;
        return std::clamp((drop-offset())/std::max(.01f,remaining),0.f,maximum);
    }
    // A level movement beat leaves less upward momentum. Do not spend a
    // whole slow recovery if the next normal beat would arrive below target.
    float safeRaise(float velocity,float gravity,float lead,float down,float impulse)const{
        if(!known_||ground_||!due(velocity,gravity,lead,down,impulse))return lead;
        float low=0,high=lead;
        for(int i=0;i<10;++i){
            const float middle=.5f*(low+high);
            if(due(velocity,gravity,middle,down,impulse))high=middle;else low=middle;
        }
        return low;
    }
    bool followingClimb()const{return followManual_;}
    float base() const{return base_;}
    float offset() const{return height_-base_;}
    // Forecast the SAME altitude request rule without changing the reference or
    // physical velocity. Only the recovery animation uses this time estimate.
    float requestDelay(float velocity,float gravity,float lead,float downSeconds,float impulse) const {
        if(!known_||!std::isfinite(height_)||!std::isfinite(base_)||!std::isfinite(velocity)
            ||!std::isfinite(gravity)||gravity<=0||!std::isfinite(lead)||lead<0
            ||!std::isfinite(downSeconds)||downSeconds<=0||!std::isfinite(impulse)||impulse<=0){
            if(known_)diagnostic::report("hover.prediction-input-invalid","retain unknown recovery estimate",this,
                !std::isfinite(height_)?"height":!std::isfinite(base_)?"reference height":!std::isfinite(velocity)?"velocity":
                !std::isfinite(gravity)||gravity<=0?"gravity":!std::isfinite(lead)||lead<0?"raising lead":
                !std::isfinite(downSeconds)||downSeconds<=0?"downstroke seconds":"impulse");return -1;}
        if(due(velocity,gravity,lead,downSeconds,impulse))return 0;
        auto futureDue=[&](float seconds){
            AutoHover future=*this;
            future.height_=height_+velocity*seconds-0.5f*gravity*seconds*seconds;
            return future.due(velocity-gravity*seconds,gravity,lead,downSeconds,impulse);
        };
        // Beyond the descending reference crossing the request is certainly due.
        float low=0,high=2.0f*std::max(0.0f,velocity/gravity)
            +std::sqrt(2.0f*std::max(0.0f,offset())/gravity)+lead+downSeconds+1;
        if(!std::isfinite(high)||!futureDue(high)){
            diagnostic::report("hover.prediction-bound-invalid","retain unknown recovery estimate",this,{},high);return -1;}
        for(int i=0;i<20;++i){const float middle=(low+high)*0.5f;
            if(futureDue(middle))high=middle;else low=middle;}
        return high;
    }
    bool due(float velocity,float gravity,float lead,float downSeconds,float impulse) const {
        if(!known_||!std::isfinite(velocity)||!std::isfinite(gravity)||gravity<=0
            ||!std::isfinite(lead)||lead<0||!std::isfinite(downSeconds)||downSeconds<=0
            ||!std::isfinite(impulse)||impulse<=0){
            if(known_)diagnostic::report("hover.request-input-invalid","do not request automatic beat",this,
                !std::isfinite(velocity)?"velocity":!std::isfinite(gravity)||gravity<=0?"gravity":
                !std::isfinite(lead)||lead<0?"raising lead":!std::isfinite(downSeconds)||downSeconds<=0?"downstroke seconds":"impulse");return false;}
        // Include the natural fall during raising and the time needed for the
        // downstroke to absorb that fall. This avoids waiting until too low.
        const float downVelocity=velocity-gravity*lead;
        if(downVelocity>=0)return false;
        float bottom=height_+velocity*lead-0.5f*gravity*lead*lead;
        const float braking=impulse/downSeconds-gravity;
        const float seconds=braking>0?std::min(-downVelocity/braking,downSeconds):downSeconds;
        bottom+=downVelocity*seconds+0.5f*braking*seconds*seconds;
        return bottom<=base_;
    }
private:
    bool known_{},followManual_{},ground_{};
    float base_{},height_{};
};
}
