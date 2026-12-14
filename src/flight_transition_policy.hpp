#pragma once
#include <algorithm>
#include <string_view>
namespace wingflight::pose {
struct TransitionTiming { float movement{0.75f},sprintIn{0.75f},sprintOut{0.75f}; };
// Starting or redirecting player movement should lead the character's travel;
// retain the longer configured blend when easing back into a hover.
inline float directionSeconds(float movement){return movement*0.5f;}

// Progress from the last displayed sample toward a moving destination. A new
// binding resets elapsed time, never the displayed pose.
class DirectionHandoff {
public:
    void restart(float seconds) { duration_=std::max(0.f,seconds); elapsed_=0; }
    float advance(float dt) {
        if(elapsed_>=duration_)return 1;
        const auto ease=[](float x){return x*x*(3.f-2.f*x);};
        const float previous=ease(elapsed_/duration_);
        elapsed_=std::min(elapsed_+std::max(dt,0.f),duration_);
        if(elapsed_>=duration_||previous>=1.f)return 1;
        return std::clamp((ease(elapsed_/duration_)-previous)/(1.f-previous),0.f,1.f);
    }
private:
    float duration_{},elapsed_{};
};
inline bool sprintReturn(std::string_view effect,std::string_view from,std::string_view to){
    return effect=="SprintSyncBlendTransition"&&from=="SprintBFR"&&to=="Default_Locomotion_MSG";
}
// A stop can remove the sprint branch before an extended sprint-out completes.
// Finish within the graph's own exit time before its movement-to-idle blend.
inline float sprintStopSeconds(float seconds,float nativeSeconds,bool moving){
    return !moving&&nativeSeconds>0?std::min(seconds,nativeSeconds):seconds;
}
// Names audited against mt_behavior. Restrict sprint changes to the ordinary
// unarmed locomotion pair, not sneak rolls, attacks or perspective transitions.
inline float transitionSeconds(std::string_view effect,std::string_view from,std::string_view to,const TransitionTiming& timing){
    if(effect=="moveStartTransition"||effect=="moveStopTransition")return timing.movement;
    if(effect=="SprintSyncBlendTransition"){
        if(to=="SprintBFR"&&from=="Default_Locomotion_MSG")return timing.sprintIn;
        if(sprintReturn(effect,from,to))return timing.sprintOut;
    }
    return 0;
}
}
