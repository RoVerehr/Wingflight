#pragma once
#include "flight_direction.hpp"
#include "leg_pose_resources.hpp"
#include "wing_maneuvers.hpp"
#include <optional>

namespace wingflight::pose {
inline constexpr std::array<std::string_view,4> femaleDirections{
    femaleDefaults[1],
    "animations/openanimationreplacer/wingflight flight poses/female - right flight/forwardflight.hkx",
    "animations/openanimationreplacer/wingflight flight poses/female - back flight/forwardflight.hkx",
    "animations/openanimationreplacer/wingflight flight poses/female - left flight/forwardflight.hkx"
};
inline constexpr std::array<std::string_view,4> maleDirections{
    maleDefaults[1],
    "animations/openanimationreplacer/wingflight flight poses/male - right flight/forwardflight.hkx",
    "animations/openanimationreplacer/wingflight flight poses/male - back flight/forwardflight.hkx",
    "animations/openanimationreplacer/wingflight flight poses/male - left flight/forwardflight.hkx"
};
inline constexpr const auto& directionFiles(bool female){return female?femaleDirections:maleDirections;}
inline constexpr std::string_view brakeFile(bool female){
    return female?"animations/openanimationreplacer/wingflight flight poses/female/brake.hkx"
                 :"animations/openanimationreplacer/wingflight flight poses/male/brake.hkx";
}
inline bool directionFile(std::string_view path,bool female){
    for(auto file:directionFiles(female))
        if(path==file||(path.size()>file.size()&&path.ends_with(file)&&path[path.size()-file.size()-1]=='/'))return true;
    return false;
}
struct LocalTransform {
    legs::Quaternion rotation;
    vampire::XYZ position{},scale{1,1,1};
};
inline LocalTransform mixLocal(const LocalTransform& a,const LocalTransform& b,float w){
    LocalTransform result;
    result.rotation=legs::blend(a.rotation,b.rotation,w);
    for(unsigned i=0;i<3;++i){
        result.position[i]=std::lerp(a.position[i],b.position[i],w);
        result.scale[i]=std::lerp(a.scale[i],b.scale[i],w);
    }
    return result;
}
// base may already hold the pose the action started from (BodyAction::hold).
inline LocalTransform actionTransform(LocalTransform base,LocalTransform hover,LocalTransform brake,
                                      const steering::BodyAction& action,bool com){
    if(action.hover>0)base=mixLocal(base,hover,action.hover);
    if(action.brake>0){
        if(com)brake.rotation=legs::towardForwardPitch(brake.rotation,-action.lean,1);
        base=mixLocal(base,brake,action.brake);
    }
    if(com&&action.rebound>0)base.rotation=legs::bankAroundAxis(base.rotation,-action.rebound,1,0,0);
    return base;
}
struct DirectionClip {
    std::vector<LocalTransform> keys;
    std::vector<int> tracks;
    unsigned frames{},stride{};
    float duration{};
    static DirectionClip read(const std::filesystem::path& path,const vampire::Skeleton& skeleton,bool extended=false){
        const auto data=legs::readPoseFile(path);
        const vampire::Packfile file(data);
        const auto binding=file.object("hkaAnimationBinding");
        vampire::Packfile::require(file.optionalText(binding+0x10)=="NPC Root [Root]","unexpected body binding");
        // FAR uses an identity binding with named tracks for an extended rig.
        // Map those by name so a vanilla skeleton only samples bones it owns.
        vampire::Skeleton layout;
        if(extended&&file.array(binding+0x20,2,1024).empty()){
            const auto object=file.object("hkaSplineCompressedAnimation");
            const auto count=file.u(object+0x18);
            if(count && file.array(object+0x28,24,1024).size()/24==count){
                const auto names=file.ptr(object+0x28);
                for(unsigned i=0;i<count;++i)layout.names.push_back(file.optionalText(names+24*i));
            }
        }
        const bool named=!layout.names.empty();
        const auto animation=vampire::Animation::read(data,named?layout:skeleton,true);
        DirectionClip clip;
        clip.duration=animation.duration;clip.frames=animation.frames;clip.stride=static_cast<unsigned>(animation.rotations.size());
        clip.tracks.assign(skeleton.names.size(),-1);
        clip.keys.reserve(clip.frames*clip.stride);
        for(unsigned t=0;t<clip.stride;++t){
            auto bone=static_cast<unsigned>(animation.boneIndices[t]);
            if(named){
                const auto& name=layout.names[bone];
                if(name.empty())continue;
                const auto it=std::find(skeleton.names.begin(),skeleton.names.end(),name);
                if(it==skeleton.names.end())continue;
                bone=static_cast<unsigned>(it-skeleton.names.begin());
            }
            auto& slot=clip.tracks.at(bone);
            vampire::Packfile::require(slot<0,"duplicate direction bone");slot=static_cast<int>(t);
        }
        if(named)for(auto name:{"NPC COM [COM ]","NPC Pelvis [Pelv]","NPC Spine [Spn0]"}){
            const auto it=std::find(skeleton.names.begin(),skeleton.names.end(),name);
            vampire::Packfile::require(it!=skeleton.names.end()&&clip.tracks[it-skeleton.names.begin()]>=0,"missing body track");
        }
        for(unsigned f=0;f<clip.frames;++f)for(unsigned t=0;t<clip.stride;++t){
            const float time=static_cast<float>(f);
            clip.keys.push_back({animation.rotations[t].at(time),animation.translations[t].at(time),animation.scales[t].at(time)});
        }
        return clip;
    }
    LocalTransform sample(unsigned bone,float phase)const{
        const float f=std::clamp(phase,0.f,1.f)*(frames-1);
        const unsigned a=static_cast<unsigned>(f),b=std::min(a+1,frames-1);
        const unsigned t=static_cast<unsigned>(tracks[bone]);
        return mixLocal(keys[a*stride+t],keys[b*stride+t],f-a);
    }
    // Plays once: past the end it holds the last frame.
    LocalTransform at(unsigned bone,float seconds)const{return sample(bone,duration>0?seconds/duration:0.f);}
    LocalTransform actionPose(unsigned bone,const steering::BodyAction& action)const{
        const auto now=at(bone,action.clip);
        return action.clipMix<1?mixLocal(at(bone,action.clipFrom),now,action.clipMix):now;
    }
};
struct DirectionAssets {
    vampire::Skeleton skeleton;
    std::array<DirectionClip,4> clips;
    std::optional<DirectionClip> hover,braking,sprinting;
    static DirectionAssets load(const std::filesystem::path& data,bool female,bool useFar=false){
        const auto root=data/"meshes/actors/character";
        const std::string rig="meshes/actors/character/character assets/skeleton.hkx";
        const auto bytes=std::filesystem::is_regular_file(data/rig)?legs::readPoseFile(data/rig):
            vampire::originalAssets(data/"Skyrim - Animations.bsa",{rig}).front();
        DirectionAssets assets;
        assets.skeleton=vampire::Skeleton::readNamed(bytes,"NPC Root [Root]");
        for(unsigned i=0;i<4;++i){
            const bool external=useFar && i==0;
            assets.clips[i]=DirectionClip::read(root/(external?resources[1]:directionFiles(female)[i]),assets.skeleton,external);
        }
        return assets;
    }
};
}

