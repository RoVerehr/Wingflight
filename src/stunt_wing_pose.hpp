#pragma once
#include <algorithm>
#include <cmath>
#include <iterator>
#include <string_view>
#include "lower_body_policy.hpp"
#include "stunt_pose.hpp"
#include "stunt_wing_keys.hpp"
#include "wing_runtime_policy.hpp"

// WF-081: sample only the local wing joints. Flight and the body own the
// trajectory, bank and pitch, including upside-down and interrupted poses.
namespace wingflight::stunt_wings {
inline constexpr std::size_t jointCount=std::size(keys::names);
inline std::size_t joint(std::string_view name){
    for(std::size_t i=0;i<jointCount;++i)if(name==keys::names[i])return i;
    return jointCount;
}
inline legs::Quaternion unpack(keys::Delta q){
    return {q.x/32767.f,q.y/32767.f,q.z/32767.f,q.w/32767.f};
}
struct Sample {
    const keys::Frame* first{};
    const keys::Frame* second{};
    float fraction{},weight{};

    legs::Quaternion delta(std::size_t bone)const{
        if(!first||bone>=jointCount)return {};
        return legs::blend(unpack(first->joints[bone]),unpack(second->joints[bone]),fraction);
    }
    visual::Sample target(std::size_t bone,const visual::Sample& base)const{
        if(!first||bone>=jointCount)return base;
        const auto& a=first->joints[bone];
        const auto& b=second->joints[bone];
        const auto value=[this](float l,float r){return std::lerp(l,r,fraction)/32767.f;};
        const float length=std::hypot(base.x,base.y,base.z);
        const auto q=legs::multiply(delta(bone),{base.qx,base.qy,base.qz,base.w});
        return {base.x+length*value(a.dx,b.dx),base.y+length*value(a.dy,b.dy),base.z+length*value(a.dz,b.dz),
                q.w,q.x,q.y,q.z,base.scale*(1+value(a.ds,b.ds))};
    }
    // The incoming pose includes braking. Keep one outgoing weight for all
    // channels, including the loop-to-half-roll transition on interruption.
    visual::Sample overlay(std::size_t bone,const visual::Sample& base,const visual::Sample& incoming,
                           float ownership,const Sample& crest)const{
        const float share=weight*ownership;
        if(!(share>0)||!first||bone>=jointCount)return incoming;
        auto out=target(bone,base);
        if(crest.first)out=visual::combine({out,crest.target(bone,base),{},{}},{1-crest.weight,crest.weight,0,0});
        return visual::combine({incoming,out,{},{}},{1-share,share,0,0});
    }
};
template<std::size_t N>
inline Sample bracket(const keys::Frame (&frames)[N],float phase,float weight){
    static_assert(N>1);
    // Each loop key stores its actual flight-path angle. Around the crest
    // and pull-outs the same elapsed time spans different angles.
    const auto next=std::lower_bound(frames+1,frames+N-1,phase,
        [](const keys::Frame& f,float p){return f.phase<p;});
    const auto prev=next-1;
    return {prev,next,(phase-prev->phase)/(next->phase-prev->phase),weight};
}
inline Sample sample(const stunt::Pose& pose){
    if(!(pose.weight>0)||!std::isfinite(pose.weight)||!std::isfinite(pose.phase)||!std::isfinite(pose.direction))return {};
    const auto p=std::clamp(pose.phase,0.f,1.f),w=std::min(pose.weight,1.f);
    switch(pose.clip){
    case stunt::Clip::roll:
        return pose.direction<0?bracket(keys::rollMirrored,p,w):bracket(keys::roll,p,w);
    case stunt::Clip::loop:
        return bracket(keys::loop,p,w);
    case stunt::Clip::halfRoll:
        return pose.direction>0?bracket(keys::halfRollMirrored,p,w):bracket(keys::halfRoll,p,w);
    default:return {};
    }
}
}
