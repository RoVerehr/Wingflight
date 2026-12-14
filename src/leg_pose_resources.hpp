#pragma once
#include "leg_pose_animation.hpp"
#include "flight_pose_policy.hpp"
#include "vampire_resource.hpp"

namespace wingflight::legs {
inline std::vector<std::uint8_t> readPoseFile(const std::filesystem::path& path){
    std::ifstream file(path,std::ios::binary|std::ios::ate);
    if(!file)throw std::runtime_error("cannot open file");
    const auto size=file.tellg();
    if(size<=0||size>8*1024*1024)throw std::runtime_error("invalid file size");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    file.seekg(0);
    if(!file.read(reinterpret_cast<char*>(bytes.data()),size))throw std::runtime_error("short read");
    return bytes;
}

// Resolve each slot independently. A file can be playable by Havok even if the
// reference-pose reader cannot sample its compression or find all eight bones.
template<class Report>
bool loadLegReferences(const std::filesystem::path& data,std::array<LegPoseAnimation,3>& poses,bool female,Report report){
    const auto character=data/"meshes/actors/character";
    vampire::Skeleton rig;
    const auto resolveRig=[&](std::string_view name)->const vampire::Skeleton& {
        vampire::Packfile::require(name=="NPC Root [Root]","unknown humanoid binding skeleton");
        if(rig.names.empty()){
            const std::string asset="meshes/actors/character/character assets/skeleton.hkx";
            auto bytes=std::filesystem::is_regular_file(data/asset)?readPoseFile(data/asset):
                vampire::originalAssets(data/"Skyrim - Animations.bsa",{asset}).front();
            rig=vampire::Skeleton::readNamed(bytes,name);
        }
        return rig;
    };
    std::array<std::string_view,3> paths{};
    for(unsigned mode=0;mode<poses.size();++mode){
        const auto legacy=female?pose::defaults[mode]:std::string_view{};
        const auto sexDefault=female?pose::femaleDefaults[mode]:pose::maleDefaults[mode];
        for(auto path:{legacy,sexDefault,pose::basePoses[mode],pose::resources[mode]}){
            try{
                if(path.empty()||!std::filesystem::is_regular_file(character/path))continue;
                poses[mode]=LegPoseAnimation::read(readPoseFile(character/path),resolveRig);
                paths[mode]=path;break;
            }catch(const std::exception& e){report(mode,path,e.what());}
        }
    }
    if(std::all_of(paths.begin(),paths.end(),[](auto path){return path.empty();}))return false;
    for(unsigned mode=0;mode<poses.size();++mode){
        if(paths[mode].empty()){
            const unsigned other=!paths[1].empty()?1:!paths[0].empty()?0:2;
            poses[mode]=poses[other];report(mode,paths[other],nullptr);
        }else report(mode,paths[mode],nullptr);
    }
    return true;
}
}
