#pragma once
#include <iterator>
#include "armed_bank.hpp"
#include "stunt_pose.hpp"
#include "stunt_body_keys.hpp"

namespace wingflight::stunt::body {
using legs::Quaternion;
inline bool valid(const Pose& p) {
    return (p.clip==Clip::roll||p.clip==Clip::loop||p.clip==Clip::halfRoll)
        &&p.weight>0.f&&std::isfinite(p.weight)&&std::isfinite(p.phase)
        &&std::isfinite(p.direction)&&std::isfinite(p.pitch)&&std::isfinite(p.bank)&&std::isfinite(p.yawOffset);
}
inline Quaternion inverse(Quaternion q){return {-q.x,-q.y,-q.z,q.w};}

// During a reversal the actor can still be facing the old direction. A
// fractionally blended turn must not switch sides if the camera passes 180
// degrees by a fraction of a degree. Pick the short arc at handoff and keep
// that branch for the rest of the fade. Only the actual scene pass owns this.
struct Handoff {
    Quaternion previous{};
    Quaternion mix(Quaternion ordinary,Quaternion target,float weight){
        if(weight>=1.f){previous={};return target;}
        if(!(weight>0)){previous={};return ordinary;}
        auto delta=legs::multiply(target,inverse(ordinary));
        if(legs::dot(previous,delta)<0.f)delta={-delta.x,-delta.y,-delta.z,-delta.w};
        previous=delta;
        // A midpoint on the selected arc keeps the two slerps unambiguous.
        if(delta.w>=0.f||delta.w<-.99999f)return legs::blend(ordinary,target,weight);
        const auto half=legs::normalized({delta.x,delta.y,delta.z,delta.w+1.f});
        const auto q=weight<=.5f?legs::blend({},half,2*weight):legs::blend(half,delta,2*weight-1);
        return legs::multiply(q,ordinary);
    }
};

// A roll spins around the current banked flight pose. Keep that bank in
// both endpoints of the fade. Loops and their half-roll exits own the whole
// orientation. All clips supply their own pitch, applied once to the base.
inline Quaternion orient(Quaternion base,Quaternion ordinary,Quaternion parent,const Pose& p,Handoff& handoff,
                         float currentBank=0.f){
    if(!valid(p)){handoff={};return ordinary;}
    auto q=legs::multiply(parent,base);
    const float bank=p.clip==Clip::roll?p.bank+currentBank:p.bank;
    q=legs::bankAroundAxis(q,bank,0,1,0);
    q=legs::bankAroundAxis(q,p.pitch,1,0,0);
    q=legs::bankAroundAxis(q,p.yawOffset,0,0,1);
    return handoff.mix(ordinary,legs::multiply(inverse(parent),q),p.weight);
}

inline Quaternion unpack(bodykeys::Packed q){
    return legs::normalized({q.x/32767.f,q.y/32767.f,q.z/32767.f,q.w/32767.f});
}
inline unsigned joint(std::string_view name){
    for(unsigned i=0;i<bodykeys::count;++i)if(name==bodykeys::bones[i].name)return i;
    return bodykeys::count;
}
struct Sample {
    const bodykeys::Frame *from{}, *to{};
    float fraction{},weight{};
    bool mirrored{};
    Quaternion overlay(unsigned i,Quaternion base)const{
        if(!from||i>=bodykeys::count)return base;
        const auto& bone=bodykeys::bones[i];
        const auto index=mirrored?bone.mirrored:i;
        auto delta=legs::blend(unpack(from->joints[index]),unpack(to->joints[index]),fraction);
        // A reflection in the actor sagittal plane reverses the Y and Z
        // components of the rotation vector, after exchanging left and right.
        if(mirrored){delta.y=-delta.y;delta.z=-delta.z;}
        const auto parent=unpack(bone.parent);
        const auto local=legs::multiply(inverse(parent),legs::multiply(delta,parent));
        return legs::blend(base,legs::multiply(local,base),weight);
    }
};
inline Sample sample(const Pose& p){
    if(!valid(p))return {};
    const auto at=[&](const auto& keys,bool mirrored){
        const float phase=std::clamp(p.phase,0.f,1.f)*65535.f;
        const auto* last=keys+std::size(keys)-1;
        const auto* next=std::lower_bound(keys+1,last,phase,
            [](const bodykeys::Frame& key,float u){return key.phase<u;});
        const auto* prev=next-1;
        return Sample{prev,next,(phase-prev->phase)/(next->phase-prev->phase),std::min(p.weight,1.f),mirrored};
    };
    switch(p.clip){
    case Clip::roll:return at(bodykeys::roll,p.direction<0);
    case Clip::loop:return at(bodykeys::loop,false);
    case Clip::halfRoll:return at(bodykeys::halfRoll,p.direction>0);
    default:return {};
    }
}

// First compose the complete outgoing posture on the sprint clip. Fade
// that result once against the current frame of the incoming action. The
// loop-to-half-roll transition belongs inside the outgoing pose too.
struct Layer {
    Sample motion{},crest{};
    float weight{},crestShare{};
    explicit Layer(Pose p={}){
        if(!valid(p))return;
        weight=std::min(p.weight,1.f);
        p.weight=1.f;
        motion=sample(p);
        crestShare=p.crestWeight();
        if(crestShare>0)crest=sample({Clip::loop,p.crest,1});
    }
    Quaternion rotation(unsigned i,Quaternion incoming,Quaternion sprint)const{
        if(!motion.from)return incoming;
        auto outgoing=motion.overlay(i,sprint);
        if(crest.from)outgoing=legs::blend(outgoing,crest.overlay(i,sprint),crestShare);
        return legs::blend(incoming,outgoing,weight);
    }
};
}
