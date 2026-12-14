#pragma once
#include "flight_transition_policy.hpp"
#include "travel_pose.hpp"
#include "flight_direction_assets.hpp"
#include "logging.hpp"
#include "lower_body_policy.hpp"
#include "stunt_body.hpp"
#include <RE/Skyrim.h>
#include <atomic>
#include <mutex>
#include <vector>

namespace wingflight {
// The evaluated humanoid pose is the destination. Preserve the previous
// displayed result across interruptions; never touch root motion or wing graphs.
class DirectionalFlightPose {
public:
    void loadAssets(){
        for(bool female:{false,true})loadSet(female);
    }
    void loadSet(bool female){
        const char* sex=female?"female":"male";
        try{
            const auto root=std::filesystem::path("Data/meshes/actors/character");
            const auto& local=female?pose::femaleDefaults:pose::maleDefaults;
            const auto present=[&](std::string_view file){return std::filesystem::is_regular_file(root/file);};
            // Both FAR sets ship identical loops. Follow the same native fallback as the graph.
            const bool useFar=!present(local[1])&&!present(pose::basePoses[1])&&present(pose::resources[1]);
            const auto& loops=useFar?pose::resources:local;
            const auto& directions=pose::directionFiles(female);
            for(unsigned i=useFar?1:0;i<directions.size();++i)if(!present(directions[i]))return;
            auto loaded=pose::DirectionAssets::load("Data",female,useFar);
            const auto optionalPose=[&](std::string_view file,std::optional<pose::DirectionClip>& clip,bool external=false){
                try{if(std::filesystem::is_regular_file(root/file))clip=pose::DirectionClip::read(root/file,loaded.skeleton,external);}
                catch(const std::exception& e){SKSE::log::warn("Flight maneuver pose {} not used: {}",file,e.what());}
            };
            optionalPose(loops[0],loaded.hover,useFar);
            optionalPose(pose::brakeFile(female),loaded.braking);
            optionalPose(loops[2],loaded.sprinting,useFar);
            if(loaded.braking)SKSE::log::info("Brake body clip: {}/Brake.hkx, {} frames, {:.2f} s",sex,loaded.braking->frames,loaded.braking->duration);
            else SKSE::log::info("Brake body clip: {} missing, backward flight placeholder",sex);
            std::lock_guard guard(lock_);
            sets_[female]=std::move(loaded);
            SKSE::log::info("{} flight direction blend: loaded four movement HKX files, forward={}, {} source bones",sex,loops[1],sets_[female]->skeleton.names.size());
        }catch(const std::exception& e){SKSE::log::warn("{} flight direction blend: retaining graph poses ({})",sex,e.what());}
    }
    void prepare(const RE::hkbCharacter* character,float dt,pose::TransitionTiming timing,bool enabled=false,
                 float right=0,float forward=0,bool moving=false,bool fast=false,steering::BodyAction action={},
                 pose::TravelInput input={},float yaw=0,bool female=false,stunt::Pose stuntPose={}){
        std::lock_guard guard(lock_);
        const auto* next=character&&sets_[female]?&*sets_[female]:nullptr;
        const bool switched=assets_!=next;
        assets_=next;
        action_=action;directional_=enabled;
        stuntLayer_=stunt::body::Layer(stuntPose);
        if(!stuntLayer_.weight||character_.load()!=character||switched)stuntTime_=0;
        else if(action.hold<=0&&std::isfinite(dt)&&dt>0)stuntTime_+=std::min(.1f,dt);
        const auto* rig=(enabled||action.active()||stuntLayer_.weight>0)&&assets_&&character&&character->setup?character->setup->animationSkeleton.get():nullptr;
        if(character_.load()!=character||switched){
            character_=character;visible_.clear();handoff_={};
            lastBinding_=0xffff;changed_=false;travel_.reset();
            held_.clear();
        }
        // The pose on screen when an action starts (the sprint pose for the brake).
        if(action.hold<=0)held_.clear();
        else if(held_.empty())held_=visible_;
        if(rig_!=rig||switched){
            travel_.reset();limbs_.clear();stuntJoints_.clear();
            rig_=rig;mapping_.clear();mixed_=false;seen_=invalidFrame;other_=invalidFrame;bankFromHeading_=false;
            hasDirection_=false;reversed_=false;phase_=0;fast_=previousFast_=false;
            if(rig)for(int i=0;i<rig->bones.size();++i){
                const char* name=rig->bones[i].name.c_str();
                const auto& names=assets_->skeleton.names;
                const auto it=name?std::find(names.begin(),names.end(),name):names.end();
                if(it!=names.end()){
                    mapping_.push_back({i,static_cast<unsigned>(it-names.begin())});
                    stuntJoints_.push_back(stunt::body::joint(*it));
                    const auto limb=pose::TravelPose::limb(*it);
                    if(limb!=pose::TravelPose::Limb::none)limbs_.push_back({i,limb});
                }
            }
        }
        if(character&&dt>0&&std::isfinite(dt)){
            delta_=std::min(dt,0.1f);timing_=timing;++frame_;
            moving_=moving;previousFast_=fast_;fast_=fast;
            if(!rig||!enabled||!assets_->hover||fast||action.active())travel_.reset();
            else travel_.update(dt,right,forward,yaw,input);
            if(!moving||fast)hasDirection_=false;
            const float speed=std::hypot(right,forward);
            if(rig&&moving&&!fast&&std::isfinite(speed)&&speed>.075f){
                right/=speed;forward/=speed;
                if(!travel_.active()){
                    if(hasDirection_&&right*lastRight_+forward*lastForward_<0)reversed_=true;
                    pair_=pose::flightDirection(right,forward);
                }
                hasDirection_=true;lastRight_=right;lastForward_=forward;
            }
            if(travel_.active())pair_=travel_.direction();
        }
    }
    bool tracksDirectionalBank()const{return bankFromHeading_.load();}
    void observeMovement(const RE::hkbCharacter* character,bool authored,float phase){
        std::lock_guard guard(lock_);
        if(!rig_||!owns(character))return;
        if(authored){seen_=frame_;if(std::isfinite(phase))sourcePhase_=phase-std::floor(phase);}
        else other_=frame_;
    }
    bool owns(const RE::hkbCharacter* character)const{return character&&character==character_.load();}
    void movementBinding(const RE::hkbCharacter* character,std::uint16_t binding){
        if(!owns(character)||binding==0xffff)return;
        std::lock_guard guard(lock_);
        if(!owns(character))return;
        if(lastBinding_!=0xffff&&lastBinding_!=binding)changed_=true;
        lastBinding_=binding;
    }
    void generate(const RE::hkbCharacter* character,RE::hkbGeneratorOutput& out){
        const auto tracks=out.tracks;
        if(!tracks||tracks->masterHeader.numTracks<=2)return;
        const auto& pose=tracks->trackHeaders[2];
        const int count=pose.numData;
        if(count<=0||count>pose.capacity||pose.onFraction<=0||
            pose.type!=RE::hkbGeneratorOutput::TrackType::kQsTransform||static_cast<unsigned>(pose.flags)!=0||
            pose.elementSizeBytes!=sizeof(RE::hkQsTransform)||pose.dataOffset<=0||
            pose.dataOffset+count*static_cast<int>(sizeof(RE::hkQsTransform))>tracks->masterHeader.numBytes)return;
        auto* target=reinterpret_cast<RE::hkQsTransform*>(reinterpret_cast<std::byte*>(tracks)+pose.dataOffset);
        std::lock_guard guard(lock_);
        if(!owns(character))return;
        if(visible_.size()!=static_cast<unsigned>(count)){
            visible_.assign(target,target+count);
            changed_=false;lastFrame_=frame_;handoff_={};return;
        }
        const bool recentlyAuthored=seen_!=invalidFrame&&frame_-seen_<=1&&
            (other_==invalidFrame||frame_-other_>1);
        bankFromHeading_=directional_&&rig_&&recentlyAuthored;
        // Keep shaping the outgoing movement while the graph still evaluates
        // that clip. Otherwise a short tap can finish as a full forward pose.
        const bool wantsDirection=travel_.active()?(moving_||mixed_):(moving_&&hasDirection_);
        const bool mix=directional_&&recentlyAuthored&&wantsDirection&&!fast_&&!mapping_.empty();
        if(mix!=mixed_){
            const float duration=fast_?timing_.sprintIn:previousFast_?timing_.sprintOut:
                !moving_?timing_.movement:pose::directionSeconds(timing_.movement);
            handoff_.restart(duration);
            if(mix)phase_=sourcePhase_;
        }else if((mix&&reversed_)||(!mix&&changed_))handoff_.restart(pose::directionSeconds(timing_.movement));
        changed_=false;reversed_=false;
        if(mix){
            const auto& a=assets_->clips[static_cast<unsigned>(pair_.first)];
            const auto& b=assets_->clips[static_cast<unsigned>(pair_.second)];
            if(mixed_&&lastFrame_!=frame_){
                phase_+=delta_*std::lerp(1.f/a.duration,1.f/b.duration,pair_.fraction);
                phase_-=std::floor(phase_);
            }
            const float weight=travel_.active()?travel_.weight():1.f;
            for(auto [dst,src]:mapping_){
                if(dst>=count||a.tracks[src]<0||b.tracks[src]<0)continue;
                auto v=pose::mixLocal(a.sample(src,phase_),b.sample(src,phase_),pair_.fraction);
                if(weight<1.f&&assets_->hover->tracks[src]>=0)
                    v=pose::mixLocal(assets_->hover->sample(src,phase_),v,weight);
                target[dst].rotation.vec.quad=_mm_setr_ps(v.rotation.x,v.rotation.y,v.rotation.z,v.rotation.w);
                target[dst].translation.quad=_mm_setr_ps(v.position[0],v.position[1],v.position[2],0);
                target[dst].scale.quad=_mm_setr_ps(v.scale[0],v.scale[1],v.scale[2],0);
            }
            if(travel_.active())applyLimbSwing(target,count);
            if(!mixed_&&logging::detailed())SKSE::log::debug("Continuous flight direction active: {} mapped bones, body travel right={:.3f} forward={:.3f}",mapping_.size(),lastRight_,lastForward_);
        }
        mixed_=mix;
        const float weight=handoff_.advance(lastFrame_==frame_?0.f:delta_);
        lastFrame_=frame_;
        if(weight<1.f)for(int i=0;i<count;++i){
            auto& dst=target[i];const auto& src=visible_[i];
            const auto& a=src.rotation.vec.quad.m128_f32;
            const auto& b=dst.rotation.vec.quad.m128_f32;
            const auto q=legs::blend({a[0],a[1],a[2],a[3]},{b[0],b[1],b[2],b[3]},weight);
            dst.rotation.vec.quad=_mm_setr_ps(q.x,q.y,q.z,q.w);
            const auto interpolate=[weight](__m128 from,__m128 to){return _mm_add_ps(from,_mm_mul_ps(_mm_sub_ps(to,from),_mm_set1_ps(weight)));};
            dst.translation.quad=interpolate(src.translation.quad,dst.translation.quad);
            dst.scale.quad=interpolate(src.scale.quad,dst.scale.quad);
        }
        std::copy_n(target,count,visible_.begin());
        // Layer events after retaining the unmodified locomotion result. An
        // interrupted direction blend must not feed its previous lean back into itself.
        if(action_.active()&&rig_&&assets_){
            const auto& brake=assets_->braking?*assets_->braking:assets_->clips[static_cast<unsigned>(pose::Cardinal::back)];
            for(const auto [dst,src]:mapping_){
                if(dst>=count||brake.tracks[src]<0)continue;
                auto& p=target[dst];
                const auto& q=p.rotation.vec.quad.m128_f32;
                pose::LocalTransform base{{q[0],q[1],q[2],q[3]}};
                for(unsigned j=0;j<3;++j){base.position[j]=p.translation.quad.m128_f32[j];base.scale[j]=p.scale.quad.m128_f32[j];}
                if(action_.hold>0&&held_.size()==static_cast<unsigned>(count)){
                    const auto& h=held_[dst];const auto& r=h.rotation.vec.quad.m128_f32;
                    pose::LocalTransform from{{r[0],r[1],r[2],r[3]}};
                    for(unsigned j=0;j<3;++j){from.position[j]=h.translation.quad.m128_f32[j];from.scale[j]=h.scale.quad.m128_f32[j];}
                    base=pose::mixLocal(base,from,action_.hold);
                }
                const auto hover=action_.hover>0&&assets_->hover&&assets_->hover->tracks[src]>=0?assets_->hover->sample(src,0):base;
                const auto flare=assets_->braking?brake.actionPose(src,action_):brake.sample(src,0);
                const auto shaped=pose::actionTransform(base,hover,flare,action_,assets_->skeleton.names[src]=="NPC COM [COM ]");
                p.rotation.vec.quad=_mm_setr_ps(shaped.rotation.x,shaped.rotation.y,shaped.rotation.z,shaped.rotation.w);
                p.translation.quad=_mm_setr_ps(shaped.position[0],shaped.position[1],shaped.position[2],0);
                p.scale.quad=_mm_setr_ps(shaped.scale[0],shaped.scale[1],shaped.scale[2],0);
            }
        }
        if(stuntLayer_.weight>0&&rig_&&assets_){
            // Releasing movement starts the brake while the trick fades.
            // Keep the last sprint phase during its hold, then blend into
            // the already evaluated brake instead of skipping its first frames.
            const auto& sprint=assets_->sprinting;
            const bool sampled=sprint&&sprint->duration>0;
            const float time=sampled?std::fmod(stuntTime_/sprint->duration,1.f):0.f;
            for(std::size_t k=0;k<mapping_.size();++k){
                const auto [dst,src]=mapping_[k];
                if(dst>=count||assets_->skeleton.names[src]=="NPC Root [Root]")continue;
                const auto joint=stuntJoints_[k];
                auto& bone=target[dst];
                const auto& q=bone.rotation.vec.quad.m128_f32;
                legs::Quaternion from;
                if(sampled&&sprint->tracks[src]>=0){
                    const auto source=sprint->sample(src,time);
                    from=source.rotation;
                    if(assets_->skeleton.names[src]=="NPC COM [COM ]")
                        for(unsigned i=0;i<3;++i)bone.translation.quad.m128_f32[i]=std::lerp(
                            bone.translation.quad.m128_f32[i],source.position[i],stuntLayer_.weight);
                }else{
                    if(joint==stunt::bodykeys::count)continue;
                    const auto& source=held_.size()==visible_.size()?held_[dst]:visible_[dst];
                    const auto& r=source.rotation.vec.quad.m128_f32;
                    from={r[0],r[1],r[2],r[3]};
                }
                const auto rot=stuntLayer_.rotation(joint,{q[0],q[1],q[2],q[3]},from);
                bone.rotation.vec.quad=_mm_setr_ps(rot.x,rot.y,rot.z,rot.w);
            }
        }
    }
private:
    void applyLimbSwing(RE::hkQsTransform* poseData,int count)const{
        // Read only the four parent chains from this evaluated pose. Offsets
        // precede the handoff so a change of state fades the last visible pose.
        const auto& parents=rig_->parentIndices;
        const auto rotation=[&](int i){
            const auto& v=poseData[i].rotation.vec.quad.m128_f32;
            return legs::Quaternion{v[0],v[1],v[2],v[3]};
        };
        for(auto [i,limb]:limbs_){
            if(i>=count||i>=parents.size())continue;
            legs::Quaternion parent;
            int at=parents[i];
            for(int depth=0;at>=0&&at<count&&at<parents.size()&&depth<32;++depth){
                parent=legs::multiply(rotation(at),parent);
                at=parents[at];
            }
            if(at!=-1)continue;
            const auto q=travel_.swing(limb,parent,rotation(i));
            poseData[i].rotation.vec.quad=_mm_setr_ps(q.x,q.y,q.z,q.w);
        }
    }
    pose::TravelPose travel_;
    std::vector<std::pair<int,pose::TravelPose::Limb>> limbs_;
    stunt::body::Layer stuntLayer_;
    float stuntTime_{};
    std::vector<unsigned> stuntJoints_;
    std::atomic<const RE::hkbCharacter*> character_{};
    std::mutex lock_;
    std::vector<RE::hkQsTransform> visible_,held_;
    pose::DirectionHandoff handoff_;
    std::array<std::optional<pose::DirectionAssets>,2> sets_;
    const pose::DirectionAssets* assets_{};
    steering::BodyAction action_{};
    bool directional_{};
    const RE::hkaSkeleton* rig_{};
    std::vector<std::pair<int,unsigned>> mapping_;
    static constexpr std::uint64_t invalidFrame=~std::uint64_t{};
    std::uint64_t seen_{invalidFrame},other_{invalidFrame};
    std::atomic_bool bankFromHeading_{};
    pose::DirectionPair pair_;
    pose::TransitionTiming timing_;
    float delta_{},phase_{},sourcePhase_{},lastRight_{},lastForward_{};
    bool mixed_{},moving_{},fast_{},previousFast_{},hasDirection_{},reversed_{};
    std::uint64_t frame_{},lastFrame_{};
    std::uint16_t lastBinding_{0xffff};
    bool changed_{};
};
}
