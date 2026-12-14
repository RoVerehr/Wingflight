#pragma once
#include <cmath>
#include <string_view>
#include "sprint_wing_keys.hpp"
#include "wing_runtime_policy.hpp"

// Sprint wing poses (WF-066): the exported Blender differences on top of the
// model's own clips, and the dive fold that follows the AWU fold clip.
namespace wingflight::sprint {
inline const sprint_keys::LoopTrack* smallFlapTrack(std::string_view bone){
    for(const auto& t:sprint_keys::smallFlap)if(bone==t.bone)return &t;
    return nullptr;
}
inline const sprint_keys::PoseTrack* glideTrack(std::string_view bone){
    for(const auto& t:sprint_keys::glide)if(bone==t.bone)return &t;
    return nullptr;
}
// Exported delta at a fast-clip phase: slerp between the neighbouring keys, wrapping.
inline legs::Quaternion smallFlapDelta(const sprint_keys::LoopTrack& track,float phase){
    const auto& at=sprint_keys::smallFlapPhases;const std::size_t n=at.size();
    if(n==0||!std::isfinite(phase))return {};
    phase-=std::floor(phase);
    std::size_t next=0;while(next<n&&at[next]<=phase)++next;
    const std::size_t prev=(next+n-1)%n;next%=n;
    float span=at[next]-at[prev],into=phase-at[prev];
    if(span<=0)span+=1;
    if(into<0)into+=1;
    return legs::blend(track.keys[prev],track.keys[next],span>0?into/span:0.f);
}
inline visual::Sample withDelta(visual::Sample pose,legs::Quaternion delta,float weight){
    if(!(weight>0))return pose;
    const auto q=legs::multiply(legs::blend({},delta,std::min(weight,1.f)),{pose.qx,pose.qy,pose.qz,pose.w});
    pose.w=q.w;pose.qx=q.x;pose.qy=q.y;pose.qz=q.z;
    return pose;
}
// Dive fold: blend straight from the glide to the AWU fold clip, which the wings reach at
// foldJoin. Both ends keep the wing root clear of the shoulders, so the blend does too.
// The clip is read ahead of the fold, so the wings narrow early in the dive.
inline constexpr float foldJoin=.8f;
inline float foldClipProgress(float fold){return std::clamp(std::max(fold,(fold+foldJoin)/2),0.f,1.f);}
inline visual::Sample foldedPose(const visual::Sample& glide,const visual::Sample& clip,float fold){
    const float share=std::clamp(fold/foldJoin,0.f,1.f);
    return share>0?visual::combine({glide,clip,{},{}},{1-share,share,0,0}):glide;
}
}
