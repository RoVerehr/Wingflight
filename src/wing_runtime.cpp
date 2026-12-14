#include "wing_models.hpp"
#include "callback_slot.hpp"
#include "wing_appearance.hpp"
#include "wing_runtime.hpp"
#include "logging.hpp"
#include "wing_runtime_policy.hpp"
#include "wing_airflow.hpp"
#include "armed_bank.hpp"
#include "wings.hpp"
#include "runtime_support.hpp"
#include "diagnostics.hpp"
#include "jump_wing_preview.hpp"
#include "sprint_wing_pose.hpp"
#include "stunt_wing_pose.hpp"
#include "brake_flight.hpp"
#include <RE/H/hkbContext.h>
#include <RE/H/hkbBehaviorGraphData.h>
#include <RE/N/NiKeyBasedInterpolator.h>
#include <SKSE/SKSE.h>
#include <atomic>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace wingflight {
namespace {
using visual::Sample;
struct Track {
    RE::NiPointer<RE::NiAVObject> node;
    std::array<RE::NiPointer<RE::NiInterpolator>,3> samplers;
    legs::Quaternion flutterCenter;
    std::array<legs::Quaternion,2> strokeCenters{};
    int steeringSide{}; // -1 left, +1 right on the wing model.
    airflow::Joint flexJoint{};
    bool forearm{};
    std::array<float,3> span{};
    std::array<bool,2> steerAmplitude{};
    Sample reference;
    RE::NiTransform before,output;
    bool wrote{};
    // Sprint (WF-066): exported Blender deltas and the private AWU fold sampler.
    const sprint_keys::LoopTrack* smallFlap{};
    const brake_keys::Track* brake{};
    const sprint_keys::PoseTrack* glide{};
    std::size_t stuntJoint{stunt_wings::jointCount};
    Sample stuntBase{};
    RE::NiPointer<RE::NiInterpolator> foldSampler;
    Sample foldStart;
};
struct State {
    const void* owner{};
    std::mutex mutex;
    RE::NiPointer<RE::NiAVObject> root;
    RE::NiPointer<RE::NiControllerManager> manager;
    RE::NiPointer<RE::NiMultiTargetTransformController> controller;
    RE::BSTSmartPointer<RE::BSAnimationGraphManager> graph;
    std::vector<const RE::hkbCharacter*> characters;
    std::vector<Track> tracks;
    steering::Motion steering;
    airflow::Motion airflowMotion;
    steering::ManeuverPose action;
    // Resolve once. Pose the shoulder before the wrist so its parent basis is current.
    std::array<int,6> steeringJoints{-1,-1,-1,-1,-1,-1};
    std::array<visual::Clock,3> clocks;
    std::array<float,3> begin{},originalRates{};
    WaveWeights desired{},displayed{};
    WaveWeights previewSeed{};
    bool previewing{},previewHandoff{};
    float previewFlutter{1},previewFlutterSeed{1};
    std::array<float,3> displayedPhase{},displayedRate{};
    float delta{},fastEntry{},pitch{},amplitude{1},unobserved{};
    std::uint64_t requested{},applied{};
    bool releasing{},cancelled{};
    float releaseSeconds{},releaseWeight{};
    unsigned samples{},audioSamples{};
    float sprintOwn{},sprintFold{},sprintFlutter{1},foldBegin{},foldDuration{};
    float brakeTime{-1},brakeWeight{},brakeRetarget{},brakeBase{-1};
    stunt_wings::Sample stuntPose,stuntCrest;
};
std::mutex registryMutex;
std::unordered_map<RE::NiMultiTargetTransformController*,std::shared_ptr<State>> controllers;
std::unordered_map<const RE::hkbCharacter*,std::weak_ptr<State>> characters;
std::atomic_bool hooksReady{};

Sample readTransform(const RE::NiTransform& t){
    legs::Matrix matrix;for(int r=0;r<3;++r)for(int c=0;c<3;++c)matrix[r][c]=t.rotate.entry[r][c];
    const auto q=legs::quaternion(matrix);return {t.translate.x,t.translate.y,t.translate.z,q.w,q.x,q.y,q.z,t.scale};
}
void writeTransform(RE::NiTransform& t,const Sample& s){
    const auto m=legs::matrix({s.qx,s.qy,s.qz,s.w});
    for(int r=0;r<3;++r)for(int c=0;c<3;++c)t.rotate.entry[r][c]=m[r][c];
    t.translate={s.x,s.y,s.z};t.scale=s.scale;
}
bool inside(RE::NiAVObject* node,RE::NiAVObject* root){
    for(unsigned depth=0;node&&depth<64;++depth,node=node->parent)if(node==root)return true;
    return false;
}
RE::NiControllerManager* managerOf(RE::NiAVObject* root,unsigned depth=0){
    if(!root||depth>32)return nullptr;
    if(auto manager=root->GetController<RE::NiControllerManager>())return manager;
    if(auto node=root->AsNode())for(auto& child:node->children)if(auto m=managerOf(child.get(),depth+1))return m;
    return nullptr;
}
bool centerOf(RE::NiInterpolator* interp,legs::Quaternion& center){
    auto key=static_cast<RE::NiKeyBasedInterpolator*>(interp);
    // The actual virtual order is type at3B and content at3C, as in the existing
    // sampler audit; ignore the swapped comments in this dependency snapshot.
    if(key->GetKeyContent(1)!=RE::NiAnimationKey::KeyContent::kRot)return false;
    const auto type=key->GetKeyType(1);const auto count=key->GetKeyCount(1);const auto stride=key->GetKeyStride(1);
    if((type!=RE::NiAnimationKey::KeyType::kLink&&type!=RE::NiAnimationKey::KeyType::kBez)
        ||count<2||count>4096||stride<20||stride>128){
        // Zero/one key is an ordinary static bone, not an animation error.
        if(count>=2)diagnostic::report("flutter.key-layout","use start-pose center",interp,
            fmt::format("type={} count={} stride={} expectedCount=2..4096 expectedStride=20..128",static_cast<unsigned>(type),count,stride));return false;}
    const auto bytes=static_cast<const std::byte*>(key->GetKeyArray(1));if(!bytes){
        diagnostic::report("flutter.key-array-missing","use start-pose center",interp);return false;}
    std::vector<legs::Quaternion> keys;keys.reserve(count);
    for(unsigned i=0;i<count;++i){RE::NiQuaternion q{};std::memcpy(&q,bytes+i*stride+4,sizeof(q));
        const legs::Quaternion value{q.x,q.y,q.z,q.w};if(!flutter::valid(value)){
            diagnostic::report("flutter.key-rotation-invalid","use start-pose center",interp,{},i,count);return false;}keys.push_back(value);}
    center=flutter::center(keys);return true;
}
void unregisterState(const std::shared_ptr<State>& s){
    std::lock_guard guard(registryMutex);
    if(auto it=controllers.find(s->controller.get());it!=controllers.end()&&it->second==s)controllers.erase(it);
    for(auto c:s->characters){auto it=characters.find(c);if(it!=characters.end()&&it->second.lock()==s)characters.erase(it);}
}
// Build an up-to-date parent basis from local rotations. The old pivots used
// previous world matrices; this avoids a frame of axis lag after body turning.
RE::NiMatrix3 parentRotation(RE::NiAVObject* node,RE::NiAVObject* root){
    std::array<RE::NiAVObject*,64> chain{};unsigned count=0;
    for(auto p=node->parent;p&&p!=root&&count<chain.size();p=p->parent)chain[count++]=p;
    auto out=root->world.rotate;
    while(count)out=out*chain[--count]->local.rotate;
    return out;
}
void angleOverlay(State& s){
    const float total=std::clamp(s.pitch,0.0f,90.0f)*0.01745329252f*s.displayed.flap*(1-s.action.brakeStroke);
    if(total==0)return;
    const auto lateral=s.root->world.rotate*RE::NiPoint3(1,0,0);
    for(const auto name:{"NPC LUpArm1","NPC LUpArm2","NPC RUpArm1","NPC RUpArm2"}){
        auto found=std::find_if(s.tracks.begin(),s.tracks.end(),[&](const Track& t){return t.node->name==name;});
        if(found==s.tracks.end())continue;auto node=found->node.get();
        auto axis=parentRotation(node,s.root.get()).Transpose()*lateral;
        const float len=std::sqrt(axis.x*axis.x+axis.y*axis.y+axis.z*axis.z);if(!std::isfinite(len)||len<0.5f){
            diagnostic::report("wing-pitch.axis-invalid","skip bone angle overlay",node,name,len,0.5);continue;}
        axis=axis*(1/len);const float a=total*(std::string_view(name).ends_with("1")?0.25f:0.75f);
        auto value=readTransform(node->local);const auto q=legs::multiply({axis.x*std::sin(a/2),axis.y*std::sin(a/2),axis.z*std::sin(a/2),std::cos(a/2)},
            {value.qx,value.qy,value.qz,value.w});value.w=q.w;value.qx=q.x;value.qy=q.y;value.qz=q.z;
        writeTransform(node->local,value);found->output=node->local;
    }
}
void directionOverlay(State& s,float ownership){
    const auto& pose=s.steering.pose();
    for(unsigned i=0;i<s.steeringJoints.size();++i){
        const int index=s.steeringJoints[i];
        if(index<0)continue;
        auto& track=s.tracks[index];
        const unsigned joint=i%3;
        const float part=joint==0?.4f:.6f;
        const float sweep=track.steeringSide*ownership*(joint==2?pose.tipSweep*(1-s.action.brakeStroke):
            part*steering::actionSweep(pose.sweep,s.action));
        const float ordinaryRoll=(joint==2?pose.tipRoll:part*pose.roll)*(1-s.action.brakeStroke);
        const float roll=ownership*(ordinaryRoll-(joint==2?0:part*track.steeringSide*s.action.raise));
        const float pitch=joint==0?ownership*s.action.brakePitch:0.f;
        if(std::abs(sweep)+std::abs(roll)+std::abs(pitch)<.001f)continue;
        auto* node=track.node.get();
        const auto basis=parentRotation(node,s.root.get()).Transpose()*s.root->world.rotate;
        const auto vertical=basis*RE::NiPoint3(0,0,1),forward=basis*RE::NiPoint3(0,1,0);
        auto v=readTransform(node->local);
        auto rotation=legs::bankAroundAxis({v.qx,v.qy,v.qz,v.w},sweep,vertical.x,vertical.y,vertical.z);
        rotation=legs::bankAroundAxis(rotation,roll,forward.x,forward.y,forward.z);
        if(pitch!=0){
            const auto lateral=basis*RE::NiPoint3(1,0,0);
            rotation=legs::bankAroundAxis(rotation,pitch,lateral.x,lateral.y,lateral.z);
        }
        v.w=rotation.w;v.qx=rotation.x;v.qy=rotation.y;v.qz=rotation.z;
        writeTransform(node->local,v);track.output=node->local;
    }
}
// Resolve the actual wrist path from this pass's local poses. Previous world
// matrices include the body's movement, banking and an extra frame of delay.
RE::NiPoint3 rootPosition(RE::NiAVObject* node,RE::NiAVObject* root){
    auto p=node->local.translate;
    unsigned depth=0;
    for(auto parent=node->parent;parent&&parent!=root&&depth<64;parent=parent->parent,++depth)
        p=parent->local*p;
    return p;
}
airflow::Wrist wristDirection(State& s,int index){
    const auto point=[&](int joint){
        return rootPosition(s.tracks[s.steeringJoints[joint]].node.get(),s.root.get());
    };
    const auto span=point(index+2)-point(index);
    const float length=span.Length();
    if(!(length>.01f)||!std::isfinite(length))return {};
    return {span.y/length,span.z/length};
}
void airflowOverlay(State& s,float owned){
    auto& air=s.airflowMotion;
    if(!air.enabled()||s.releasing||s.previewing||s.previewHandoff)return;
    const auto axes=airflow::plane(s.sprintOwn);
    if(air.pending())air.observe(axes,wristDirection(s,0),wristDirection(s,3));
    const float gain=owned*airflow::exposure(s.sprintOwn*s.sprintFold,s.brakeWeight,s.stuntPose.weight);
    if(!(gain>.0001f))return;
    for(auto& t:s.tracks){
        if(t.flexJoint==airflow::Joint::none)continue;
        const float degrees=air.degrees(t.steeringSide,t.flexJoint)*gain;
        if(std::abs(degrees)<.0001f)continue;
        const auto axis=parentRotation(t.node.get(),s.root.get()).Transpose()*
            (s.root->world.rotate*RE::NiPoint3(0,axes.forwardY,axes.forwardZ));
        auto v=readTransform(t.node->local);
        const auto q=legs::bankAroundAxis({v.qx,v.qy,v.qz,v.w},degrees,axis.x,axis.y,axis.z);
        v.w=q.w;v.qx=q.x;v.qy=q.y;v.qz=q.z;
        writeTransform(t.node->local,v);t.output=t.node->local;
    }
}
Sample trackSample(State& s,Track& track,unsigned clip,float phase){
    Sample value{};
    const float time=s.begin[clip]+phase*s.clocks[clip].duration;
    auto& output=*reinterpret_cast<RE::NiQuatTransform*>(&value);
    if(track.samplers[clip]->Update1(time,track.node.get(),output))return visual::validSample(value,track.reference,track.node.get());
    diagnostic::report("sample.update-failed","use reference pose",track.samplers[clip].get(),track.node->name.c_str(),time);
    return track.reference;
}
// The stunt keys already include the staggered shoulder, wrist and finger
// motion. The fold also slides the collars and shrinks the elbow, relative
// to this model's own unsteered spread.
void stuntOverlay(State& s,float owned){
    const auto& pose=s.stuntPose;
    if(!(pose.weight*owned>0))return;
    for(auto& t:s.tracks){
        if(t.stuntJoint==stunt_wings::jointCount)continue;
        const auto v=pose.overlay(t.stuntJoint,t.stuntBase,readTransform(t.node->local),owned,s.stuntCrest);
        writeTransform(t.node->local,v);t.output=t.node->local;
    }
}
// Sprint brake from the Blender work file: the exported delta on this wing's own hover
// clip pose at the handoff phase, over the ordinary flight and steering overlays.
void brakeOverlay(State& s,float owned){
    const float w=s.brakeWeight*owned;
    if(!(w>0)||s.brakeTime<0)return;
    for(auto& t:s.tracks){
        if(!t.brake)continue;
        const auto base=trackSample(s,t,0,s.brakeBase>=0?s.brakeBase:brake_keys::joinPhase);
        const auto target=legs::multiply(brake::wingDelta(*t.brake,s.brakeTime,s.brakeRetarget),{base.qx,base.qy,base.qz,base.w});
        auto v=readTransform(t.node->local);
        const auto q=legs::blend({v.qx,v.qy,v.qz,v.w},target,w);
        v.w=q.w;v.qx=q.x;v.qy=q.y;v.qz=q.z;
        writeTransform(t.node->local,v);t.output=t.node->local;
    }
}
Sample foldSample(State& s,Track& track,float progress){
    Sample value{};
    const float time=s.foldBegin+std::clamp(progress,0.f,1.f)*s.foldDuration;
    auto& output=*reinterpret_cast<RE::NiQuatTransform*>(&value);
    if(track.foldSampler->Update1(time,track.node.get(),output))return visual::validSample(value,track.foldStart,track.node.get());
    diagnostic::report("sample.fold-update-failed","use fold start pose",track.foldSampler.get(),track.node->name.c_str(),time);
    return track.foldStart;
}
// Bind the sprint poses by bone name. A model without the fold clip keeps the
// open glide in dives; nothing here can reject the ordinary wing binding.
void bindSprintPoses(State& s,RE::NiControllerManager* manager,const WingProfile& profile){
    for(auto& t:s.tracks){
        const std::string_view name=t.node->name.c_str()?t.node->name.c_str():"";
        t.smallFlap=sprint::smallFlapTrack(name);t.glide=sprint::glideTrack(name);t.brake=brake::wingTrack(name);
        if(s.steeringJoints[0]>=0&&s.steeringJoints[3]>=0){
            t.stuntJoint=stunt_wings::joint(name);
            if(t.stuntJoint!=stunt_wings::jointCount)t.stuntBase=trackSample(s,t,2,stunt_wings::keys::basePhase);
        }
    }
    if(profile.foldSequence.empty())return;
    auto fold=manager->GetSequenceByName(profile.foldSequence);
    if(!fold){SKSE::log::info("Sprint dive fold unavailable: adapter={} sequence='{}' not in the model; dives keep the open glide",profile.id,profile.foldSequence);return;}
    const float duration=fold->endKeyTime-fold->beginKeyTime;
    if(fold->arraySize<1||fold->arraySize>128||!fold->idTagArray.data()||!fold->interpArray.data()||!std::isfinite(duration)||duration<=0||duration>30){
        diagnostic::report("binding.fold-layout-invalid","dives keep the open glide",s.root.get(),
            fmt::format("adapter={} sequence={} begin={} end={}",profile.id,profile.foldSequence,fold->beginKeyTime,fold->endKeyTime),fold->arraySize,128);return;}
    const auto table=REL::Relocation<std::uintptr_t>(RE::VTABLE_NiTransformInterpolator[0]).address();
    unsigned bound=0;
    for(auto& t:s.tracks){
        for(unsigned j=0;j<fold->arraySize;++j){
            if(fold->idTagArray[j].avObjectName!=t.node->name)continue;
            auto interp=fold->interpArray[j].interpolator.get();
            if(!interp||*reinterpret_cast<std::uintptr_t*>(interp)!=table)break;
            RE::NiPointer<RE::NiObject> copy;interp->CreateDeepCopy(copy);
            auto privateInterp=copy?static_cast<RE::NiInterpolator*>(copy.get()):nullptr;
            if(!privateInterp||privateInterp==interp||*reinterpret_cast<std::uintptr_t*>(privateInterp)!=table)break;
            t.foldSampler=RE::NiPointer<RE::NiInterpolator>(privateInterp);
            Sample start{};auto& output=*reinterpret_cast<RE::NiQuatTransform*>(&start);
            t.foldStart=privateInterp->Update1(fold->beginKeyTime,t.node.get(),output)?visual::validSample(start,t.reference,t.node.get()):t.reference;
            ++bound;break;
        }
    }
    s.foldBegin=fold->beginKeyTime;s.foldDuration=duration;
    SKSE::log::debug("Sprint wing poses bound: adapter={} foldSequence='{}' foldTracks={}/{} duration={:.3f}",profile.id,profile.foldSequence,bound,s.tracks.size(),duration);
}
struct ControllerUpdate {
    // Verified1.6.1170 D98C60 consumes RDX->time, NOT XMM1 float.
    static void thunk(RE::NiMultiTargetTransformController* self,RE::NiUpdateData* data){
        WingAppearancePass appearance(netimmerse_cast<RE::NiAVObject*>(self->target),data);
        original(self,data);
        std::shared_ptr<State> s;{
            std::lock_guard guard(registryMutex);auto it=controllers.find(self);if(it==controllers.end())return;s=it->second;
        }
        bool done=false;{
            std::lock_guard lock(s->mutex);if(s->cancelled||!data)return;
            s->unobserved=0;
            if(s->releasing){
                if(s->requested!=s->applied){s->releaseSeconds+=s->delta;s->applied=s->requested;}
                const float f=std::clamp(s->releaseSeconds/0.20f,0.0f,1.0f);
                const float remaining=1-f*f*(3-2*f);s->displayed=s->desired;
                s->displayed.flap*=remaining;s->displayed.fast*=remaining;s->displayed.spread*=remaining;
                s->displayed.original=1-s->displayed.flap-s->displayed.fast-s->displayed.spread;
                done=f>=1;
            }else if(s->requested!=s->applied){
                for(auto& c:s->clocks)c.advance(s->delta);
                s->displayed=s->desired;s->applied=s->requested;
                for(unsigned i=0;i<3;++i){s->displayedPhase[i]=s->clocks[i].phase;s->displayedRate[i]=s->clocks[i].rate;}
            }
            if(!done&&s->displayed.original<0.999999f){
                // Only the rendered mix changes. Playback queries, sound markers
                // and paid wingbeats continue to observe the original weights.
                const auto& steering=s->steering.pose();
                const float flare=std::lerp(steering.spread,1.f,s->action.flare);
                const std::array<float,4> nativeWeights{s->displayed.original,s->displayed.flap,s->displayed.fast,s->displayed.spread};
                const std::array<float,4> wingWeights{s->displayed.original,s->displayed.flap*(1-flare),
                    s->displayed.fast*(1-flare),s->displayed.spread+flare*(s->displayed.flap+s->displayed.fast)};
                for(auto& t:s->tracks){
                    const auto& weights=t.steeringSide?wingWeights:nativeWeights;
                    // Selective native updates can skip a channel. Never blend
                    // entry/exit against our own previous output in that case.
                    if(t.wrote&&t.node->local==t.output)t.node->local=t.before;
                    t.before=t.node->local;const auto base=readTransform(t.before);
                    std::array<Sample,4> poses{base,t.reference,t.reference,t.reference};
                    const auto sampleAt=[&](unsigned i,float phase){return trackSample(*s,t,i,phase);};
                    std::array<float,3> phases{};
                    for(unsigned i=0;i<3;++i){
                        if(weights[i+1]==0)continue;
                        // The power clip's render phase (brake handoff and rejoin) applies to every
                        // wing bone, the hub included, so the wing stays one piece.
                        phases[i]=i==0||(t.steeringSide&&i<2)?s->action.samplePhase(t.steeringSide,s->clocks[i].phase,i==0):s->clocks[i].phase;
                        poses[i+1]=sampleAt(i,phases[i]);
                    }
                    // The sprint glide keeps only part of the spread loop's flutter.
                    const float sprintOwn=s->sprintOwn;
                    const float flutterAmount=previewFlutterAmplitude(s->previewing||s->previewHandoff,s->previewFlutter,s->amplitude)
                        *(1-sprintOwn*(1-s->sprintFlutter));
                    const auto q=flutter::scale(t.flutterCenter,{poses[3].qx,poses[3].qy,poses[3].qz,poses[3].w},flutterAmount);
                    poses[3].w=q.w;poses[3].qx=q.x;poses[3].qy=q.y;poses[3].qz=q.z;
                    if(sprintOwn>0){
                        // Small wingbeat (Blender idea 2) on the fast clip; sprint glide
                        // (idea 3) on the spread clip, then the dive fold by angle.
                        if(t.smallFlap&&weights[2]>0)poses[2]=sprint::withDelta(poses[2],sprint::smallFlapDelta(*t.smallFlap,phases[1]),sprintOwn);
                        if(weights[3]>0){
                            if(t.glide)poses[3]=sprint::withDelta(poses[3],t.glide->delta,sprintOwn);
                            const float fold=s->sprintFold*sprintOwn;
                            if(t.foldSampler&&fold>0)poses[3]=sprint::foldedPose(poses[3],foldSample(*s,t,sprint::foldClipProgress(fold)),fold);
                        }
                    }
                    const float gain=s->action.amplitude(t.steeringSide,steering.amplitude);
                    if(t.steeringSide&&std::abs(gain-1)>.0001f){
                        for(unsigned i=0;i<2;++i)if(t.steerAmplitude[i]&&weights[i+1]>0)
                            poses[i+1]=visual::strokeAmplitude(poses[i+1],t.strokeCenters[i],gain);
                    }
                    auto result=visual::combine(poses,weights);
                    if(t.forearm){
                        const legs::Quaternion baseRot{result.qx,result.qy,result.qz,result.w};
                        const auto shaped=steering::twistJoint(baseRot,s->action,t.steeringSide,t.span);
                        const auto rot=legs::blend(baseRot,shaped,1-s->displayed.original);
                        result.w=rot.w;result.qx=rot.x;result.qy=rot.y;result.qz=rot.z;
                    }
                    writeTransform(t.node->local,result);
                    t.output=t.node->local;t.wrote=true;
                }
                angleOverlay(*s);
                directionOverlay(*s,1.f-s->displayed.original);
                airflowOverlay(*s,1.f-s->displayed.original);
                brakeOverlay(*s,1.f-s->displayed.original);
                // W release: let the brake start underneath the interrupted
                // stunt. Otherwise its 0.18 s rotation blend finishes while
                // the folded pivots and scale are still fading over 0.32 s.
                stuntOverlay(*s,1.f-s->displayed.original);
                if(logging::detailed()&&s->samples++<4)SKSE::log::debug("Runtime wing pose applied: tracks={} phase={:.4f} weights={:.3f}/{:.3f}/{:.3f} spreadPhase={:.4f} spreadRate={:.3f} spreadAmplitude={:.3f} jumpPreview={} (original assets unchanged)",
                    s->tracks.size(),s->clocks[0].phase,s->displayed.flap,s->displayed.fast,s->displayed.spread,s->clocks[2].phase,s->clocks[2].rate,previewFlutterAmplitude(s->previewing||s->previewHandoff,s->previewFlutter,s->amplitude),s->previewing);
            }else{
                for(auto& t:s->tracks){if(t.wrote&&t.node->local==t.output)t.node->local=t.before;t.wrote=false;}
            }
        }
        if(done)unregisterState(s);
    }
    static inline REL::Relocation<decltype(thunk)> original;
};
struct EventKey {float time;std::uint32_t pad;std::int32_t event;std::uint32_t pad2;void* payload;};
static_assert(sizeof(EventKey)==0x18);
static_assert(offsetof(RE::hkbNode,userData)==0x30);
struct GeneratorUpdate {
    static void thunk(void* generator,const RE::hkbContext& context,float delta){
        std::shared_ptr<State> s;{
            std::lock_guard guard(registryMutex);auto it=characters.find(context.character);
            if(it!=characters.end())s=it->second.lock();
        }
        bool owned=false;if(s){std::lock_guard lock(s->mutex);owned=!s->cancelled&&!s->previewing&&(s->displayed.original<0.999999f||s->desired.original<0.999999f);}
        if(!owned||!context.behavior||!context.behavior->data||!context.behavior->data->stringData){
            if(owned)diagnostic::report("wing-audio.behavior-data-missing","use native generator update",generator);
            original(generator,context,delta);return;}
        if(!runtimeReadable(generator,0x70)){
            diagnostic::report("wing-audio.generator-unreadable","use native generator update",generator,{},0x70);
            original(generator,context,delta);return;}
        auto raw=static_cast<std::byte*>(generator);
        // Art generators carry their sequence in the public hkbNode userData.
        // Native Update does not access that field. Validate its typed ABI and
        // actual sequence ownership rather than demanding a nonexistent load.
        auto sequence=reinterpret_cast<RE::NiControllerSequence*>(static_cast<RE::hkbNode*>(generator)->userData);
        if(!runtimeReadable(sequence,sizeof(RE::NiControllerSequence))||sequence->owner!=s->manager.get()||raw[0x6C]!=std::byte{}){
            diagnostic::report(!runtimeReadable(sequence,sizeof(RE::NiControllerSequence))?"wing-audio.sequence-unreadable"
                :sequence->owner!=s->manager.get()?"wing-audio.sequence-owner-mismatch":"wing-audio.generator-not-initialized",
                "use native generator update",generator);original(generator,context,delta);return;}
        EventKey* keys{};std::int32_t count{};std::memcpy(&keys,raw+0x58,sizeof(keys));std::memcpy(&count,raw+0x60,sizeof(count));
        if(count<1||count>128||!runtimeReadable(keys,sizeof(EventKey)*static_cast<std::size_t>(count))){
            // Zero events is a normal sequence, not a failed sound filter.
            if(count!=0)diagnostic::report(count<1||count>128?"wing-audio.event-count-invalid":"wing-audio.events-unreadable",
                "use native generator update",generator,{},count,128);
            original(generator,context,delta);return;}
        const auto& names=context.behavior->data->stringData->eventNames;
        std::array<EventKey,128> retained{};std::int32_t kept=0;
        for(std::int32_t i=0;i<count;++i){
            const auto id=keys[i].event;const char* name=id>=0&&id<names.size()?names[id].c_str():nullptr;
            if(!name||std::string_view(name)!="SoundPlay")retained[kept++]=keys[i];
        }
        if(kept==count){original(generator,context,delta);return;}
        // Borrow the payload references only for this synchronous Update. Never
        // free or mutate native/NIF text keys, and retain end/lifecycle events.
        struct BorrowedKeys {
            std::byte* generator;EventKey* original;std::int32_t count;
            ~BorrowedKeys(){std::memcpy(generator+0x58,&original,sizeof(original));std::memcpy(generator+0x60,&count,sizeof(count));}
        } restore{raw,keys,count};
        auto temporary=retained.data();std::memcpy(raw+0x58,&temporary,sizeof(temporary));std::memcpy(raw+0x60,&kept,sizeof(kept));
        original(generator,context,delta);
        if(logging::detailed()){std::lock_guard lock(s->mutex);if(s->audioSamples++<3)SKSE::log::debug("Runtime wing audio isolated: removed={} retained={} (player art only)",count-kept,kept);}
    }
    static inline REL::Relocation<decltype(thunk)> original;
};
}
struct WingRuntime::Impl {
    std::vector<std::shared_ptr<State>> states;
    bool installed{};
    float amplitude{1};
};
WingRuntime::WingRuntime():impl_(std::make_unique<Impl>()){}
WingRuntime::~WingRuntime(){release(false);}
bool WingRuntime::install(float amplitude){
    impl_->amplitude=amplitude;
    // Additional actors own separate samplers, not another copy of the hooks.
    if(hooksReady.load()){impl_->installed=true;return true;}
    REL::Relocation<std::uintptr_t> multi{RE::VTABLE_NiMultiTargetTransformController[0]};
    REL::Relocation<std::uintptr_t> gen{RE::VTABLE_BGSGamebryoSequenceGenerator[0]};
    const auto m=runtime::checkedSlot(multi.address(),0x27,ControllerUpdate::thunk);
    const auto g=runtime::checkedSlot(gen.address(),5,GeneratorUpdate::thunk);
    const auto clone=REL::RelocationID(68839,70191).address();
    const auto sampler=*reinterpret_cast<std::uintptr_t*>(REL::Relocation<std::uintptr_t>(RE::VTABLE_NiTransformInterpolator[0]).address()+0x25*8);
    if(!m||!g||!verifyWingEntrypoints(m,g,clone,sampler)){
        SKSE::log::error("Runtime {} wing driver disabled: required engine functions are not callable",runtimeName());return false;
    }
    ControllerUpdate::original=multi.write_vfunc(0x27,ControllerUpdate::thunk);
    GeneratorUpdate::original=gen.write_vfunc(5,GeneratorUpdate::thunk);
    impl_->installed=true;hooksReady=true;
    SKSE::log::info("Runtime wing driver installed: private sampling; no patched wing NIF/HKX required");return true;
}
void WingRuntime::advance(float dt){
    std::vector<std::shared_ptr<State>> states;{
        std::lock_guard guard(registryMutex);for(const auto& [key,s]:controllers)if(s->owner==impl_.get())states.push_back(s);
    }
    for(auto& s:states){bool expired=false;{
        std::lock_guard lock(s->mutex);s->delta=std::isfinite(dt)?std::clamp(dt,0.0f,0.1f):0;++s->requested;
        s->unobserved+=s->delta;expired=s->releasing&&s->unobserved>2;
        if(expired)diagnostic::report("wing.release-update-timeout","unregister released visual state",s->root.get(),{},s->unobserved,2);
        if(expired)s->cancelled=true;
    }if(expired)unregisterState(s);}
}
WingPlayback WingRuntime::prepare(WingMatch match){
    WingAppearancePass appearance(match.owner?match.owner->Get3D(false):nullptr);
    WingPlayback out;if(!impl_->installed||(!match.effect&&!match.runtimeArt)){
        if(match.effect&&match.profile)diagnostic::report(!impl_->installed?"binding.driver-not-installed":"binding.hit-effects-unavailable",
            "return unavailable visual binding",match.effect,match.profile->id);
        return out;}
    unsigned modelCount{},attachedCount{},rootCount{};
    for(const auto& owned:wingModels(match)){
        ++modelCount;
        auto model=owned.get();if(!model->GetAttached())continue;
        ++attachedCount;
        auto root=model->Get3D();if(!root){
            diagnostic::report("binding.model-root-unavailable","skip wing model",model,match.profile->id);continue;}
        ++rootCount;
        auto found=std::find_if(impl_->states.begin(),impl_->states.end(),[&](const auto& s){return s->root.get()==root;});
        std::shared_ptr<State> s;
        if(found!=impl_->states.end())s=*found;
        else{
            RE::BSTSmartPointer<RE::BSAnimationGraphManager> graph;if(!model->GetAnimationGraphManager(graph)||!graph){
                diagnostic::report("binding.animation-graph-missing","skip wing model",root,match.profile->id);continue;}
            RE::BSSpinLockGuard graphLock(graph->GetRuntimeData().updateLock);
            auto manager=managerOf(root);if(!manager){
                diagnostic::report("binding.controller-manager-missing","skip wing model",root,match.profile->id);continue;}
            // The experimental build must be tested against provider originals,
            // not an accidentally winning older Wingflight resource override.
            if(manager->GetSequenceByName("Wingflight_PowerLoop")||root->GetObjectByName("Wingflight_Pitch_L_Inner")){
                SKSE::log::error("Runtime wing driver rejected old Wingflight model patch; disable the older Wingflight mod for0.3.0 testing");continue;
            }
            auto controller=manager->target?manager->target->GetController<RE::NiMultiTargetTransformController>():nullptr;
            if(!controller||controller->numInterps==0||controller->numInterps>128){
                diagnostic::report(!controller?"binding.controller-missing":"binding.target-count-invalid",
                    "skip wing model",root,match.profile->id,controller?controller->numInterps:0,128);continue;}
            std::array<RE::NiControllerSequence*,3> seq{manager->GetSequenceByName(match.profile->flapSequence),
                manager->GetSequenceByName(match.profile->glideSequence),manager->GetSequenceByName(match.profile->spreadSequence)};
            if(!seq[0]||!seq[1]||!seq[2]){
                diagnostic::report("binding.sequence-missing","skip wing model",root,
                    fmt::format("adapter={} power='{}' present={} fast='{}' present={} spread='{}' present={}",match.profile->id,
                        match.profile->flapSequence,bool(seq[0]),match.profile->glideSequence,bool(seq[1]),match.profile->spreadSequence,bool(seq[2])));continue;}
            s=std::make_shared<State>();s->owner=impl_.get();s->root=RE::NiPointer<RE::NiAVObject>(root);s->graph=graph;
            s->manager=RE::NiPointer<RE::NiControllerManager>(manager);s->controller=RE::NiPointer<RE::NiMultiTargetTransformController>(controller);
            s->amplitude=impl_->amplitude;s->fastEntry=match.profile->timing.glideEntryPhase;
            s->desired={0,0,0,1};s->displayed=s->desired;
            bool good=true;const auto table=REL::Relocation<std::uintptr_t>(RE::VTABLE_NiTransformInterpolator[0]).address();
            for(unsigned i=0;i<3;++i){
                const auto q=seq[i];if(q->arraySize!=seq[0]->arraySize||q->arraySize<1||q->arraySize>128
                    ||!q->idTagArray.data()||!q->interpArray.data()){
                    diagnostic::report("binding.track-layout-invalid","reject wing binding",root,
                        fmt::format("adapter={} sequence={} tagsPresent={} samplersPresent={}",match.profile->id,i,bool(q->idTagArray.data()),bool(q->interpArray.data())),
                        q->arraySize,seq[0]->arraySize);good=false;break;}
                s->begin[i]=q->beginKeyTime;s->originalRates[i]=q->frequency;
                s->clocks[i].duration=q->endKeyTime-q->beginKeyTime;s->clocks[i].rate=i==0?0.01f:q->frequency;
                if(!std::isfinite(s->clocks[i].duration)||s->clocks[i].duration<=0||s->clocks[i].duration>30){
                    diagnostic::report("binding.duration-invalid","reject wing binding",root,
                        fmt::format("adapter={} sequence={} begin={} end={}",match.profile->id,i,q->beginKeyTime,q->endKeyTime),s->clocks[i].duration,30);good=false;break;}
            }
            if(!good)continue;s->clocks[1].phase=s->fastEntry;
            std::unordered_set<RE::NiInterpolator*> originals,clones;
            for(auto q:seq)for(unsigned i=0;i<q->arraySize;++i)originals.insert(q->interpArray[i].interpolator.get());
            for(unsigned j=0;j<seq[0]->arraySize&&good;++j){
                Track t;const auto& name=seq[0]->idTagArray[j].avObjectName;auto node=root->GetObjectByName(name);
                if(!node||!inside(node,root)){
                    diagnostic::report(!node?"binding.bone-missing":"binding.bone-outside-root","reject wing binding",root,name.c_str(),j);good=false;break;}
                bool controlled=false;for(unsigned k=0;k<controller->numInterps;++k)if(controller->targets[k]==node)controlled=true;
                if(!controlled){diagnostic::report("binding.bone-not-controlled","reject wing binding",root,name.c_str(),j);good=false;break;}
                t.node=RE::NiPointer<RE::NiAVObject>(node);t.reference=readTransform(node->local);
                for(unsigned i=0;i<3;++i){
                    auto q=seq[i];if(q->idTagArray[j].avObjectName!=name){
                        diagnostic::report("binding.track-name-mismatch","reject wing binding",root,
                            fmt::format("sequence={} track={} expected='{}' actual='{}'",i,j,name.c_str(),q->idTagArray[j].avObjectName.c_str()));good=false;break;}
                    auto interp=q->interpArray[j].interpolator.get();if(!interp||*reinterpret_cast<std::uintptr_t*>(interp)!=table){
                        diagnostic::report(!interp?"binding.sampler-missing":"binding.sampler-type-mismatch","reject wing binding",root,
                            fmt::format("bone={} sequence={} input={:X} actualVtable={:X} expectedVtable={:X}",name.c_str(),i,
                                reinterpret_cast<std::uintptr_t>(interp),interp?*reinterpret_cast<std::uintptr_t*>(interp):0,table));good=false;break;}
                    RE::NiPointer<RE::NiObject> copy;interp->CreateDeepCopy(copy);
                    auto privateInterp=copy?static_cast<RE::NiInterpolator*>(copy.get()):nullptr;
                    const auto resultTable=privateInterp?*reinterpret_cast<std::uintptr_t*>(privateInterp):0;
                    const char* copyFailure=!privateInterp?"null-result":resultTable!=table?"wrong-sampler-type"
                        :originals.contains(privateInterp)?"returned-original-sampler":!clones.insert(privateInterp).second?"reused-private-sampler":nullptr;
                    if(copyFailure){
                        SKSE::log::error("Runtime wing copy failed: reason={} bone={} sequence={} input={:X} inputRefCount={} output={:X} outputVtable={:X} expectedVtable={:X}",
                            copyFailure,name.c_str(),i,reinterpret_cast<std::uintptr_t>(interp),interp->GetRefCount(),reinterpret_cast<std::uintptr_t>(privateInterp),resultTable,table);
                        good=false;break;
                    }
                    t.samplers[i]=RE::NiPointer<RE::NiInterpolator>(privateInterp);
                }
                if(good&&!centerOf(t.samplers[2].get(),t.flutterCenter)){
                    Sample sample{};auto& value=*reinterpret_cast<RE::NiQuatTransform*>(&sample);
                    if(t.samplers[2]->Update1(s->begin[2],node,value))sample=visual::validSample(sample,t.reference,node);else{
                        diagnostic::report("flutter.center-sample-failed","use current bone pose as center",node,name.c_str());sample=t.reference;}
                    t.flutterCenter={sample.qx,sample.qy,sample.qz,sample.w};
                }
                if(good&&match.profile->awuCompatibility&&match.owner==RE::PlayerCharacter::GetSingleton()){
                    const std::string_view boneName=name.c_str()?name.c_str():"";
                    if(boneName.starts_with("NPC L"))t.steeringSide=-1;
                    else if(boneName.starts_with("NPC R")&&!boneName.starts_with("NPC Root"))t.steeringSide=1;
                    t.flexJoint=airflow::joint(boneName);
                    t.forearm=t.steeringSide&&boneName.ends_with("Forearm1");
                    if(t.forearm){
                        const auto child=root->GetObjectByName(t.steeringSide<0?"NPC LForearm2":"NPC RForearm2");
                        if(child&&child->parent==node){
                            const auto& v=child->local.translate;t.span={v.x,v.y,v.z};
                        }else t.forearm=false;
                    }
                    constexpr std::array names{"NPC LUpArm1","NPC LUpArm2","NPC LHand","NPC RUpArm1","NPC RUpArm2","NPC RHand"};
                    for(unsigned n=0;n<names.size();++n)if(name==names[n]){
                        s->steeringJoints[n]=static_cast<int>(s->tracks.size());
                        if(n%3!=2)for(unsigned k=0;k<2;++k)
                            t.steerAmplitude[k]=centerOf(t.samplers[k].get(),t.strokeCenters[k]);
                        break;
                    }
                }
                if(good)s->tracks.push_back(std::move(t));
            }
            if(!good){SKSE::log::error("Runtime wing binding rejected: targets/sampler ownership validation failed");continue;}
            bindSprintPoses(*s,manager,*match.profile);
            for(const auto& g:graph->graphs)if(g)s->characters.push_back(&g->characterInstance);
            if(s->characters.empty()){
                diagnostic::report("binding.character-missing","skip wing model",root,match.profile->id);continue;}
            {std::lock_guard guard(registryMutex);controllers[controller]=s;for(auto c:s->characters)characters[c]=s;}
            impl_->states.push_back(s);
            SKSE::log::debug("Runtime wing bound: root={} privateSamplers={} tracks={} durations={:.4f}/{:.4f}/{:.4f}; NIF keys/manager/graph unchanged",
                root->name.c_str(),clones.size(),s->tracks.size(),s->clocks[0].duration,s->clocks[1].duration,s->clocks[2].duration);
        }
        std::lock_guard lock(s->mutex);out.found=true;out.active=out.gliding=out.spreadActive=s->applied>0;
        out.steerable=out.steerable||(s->steeringJoints[0]>=0&&s->steeringJoints[3]>=0);
        out.duration=s->clocks[0].duration;out.phase=s->displayedPhase[0];out.frequency=s->displayedRate[0];
        out.flapWeight=s->displayed.flap;out.glideWeight=s->displayed.fast;out.spreadWeight=s->displayed.spread;
        out.spreadPhase=s->displayedPhase[2];out.spreadFrequency=s->displayedRate[2];
        // The flutter sound follows the visible flutter: the sprint glide share, fading out
        // as the dive fold closes the wings (silent from half the fold clip).
        out.spreadAudible=(1-s->sprintOwn*(1-s->sprintFlutter))*(1-std::min(1.f,s->sprintOwn*s->sprintFold/.5f));
        out.graphWeight=s->desired.flap;out.graphGlideWeight=s->desired.fast;out.graphSpreadWeight=s->desired.spread;
        out.glidePhase=s->displayedPhase[1];out.glideFrequency=s->displayedRate[1];out.otherWeight=s->displayed.original;
        out.activeSequence="runtime: power,fast,spread";
    }
    if(!out.found&&rootCount==0)diagnostic::report("binding.no-attached-model","return unavailable visual binding",match.effect,
        fmt::format("adapter={} models={} attached={} roots={}",match.profile->id,modelCount,attachedCount,rootCount));
    return out;
}
bool WingRuntime::blend(float flap,float ownership,float fast){
    if(!std::isfinite(flap)||!std::isfinite(ownership)||!std::isfinite(fast)){
        diagnostic::report("wing.blend-nonfinite","ignore blend command",impl_.get(),fmt::format("flap={} ownership={} fast={}",flap,ownership,fast));return false;}
    const auto weights=waveContributions(std::clamp(flap,0.0f,1.0f),std::clamp(fast,0.0f,1.0f),std::clamp(ownership,0.0f,1.0f));
    for(auto& s:impl_->states){std::lock_guard lock(s->mutex);
        if(s->previewing){s->previewSeed=s->displayed;s->previewFlutterSeed=s->previewFlutter;s->previewHandoff=true;s->previewing=false;}
        s->desired=s->previewHandoff?interpolateWeights(s->previewSeed,waveContributions(std::clamp(flap,0.f,1.f),std::clamp(fast,0.f,1.f),1),ownership):weights;
        s->previewFlutter=s->previewHandoff?previewFlutterHandoff(ownership,s->previewFlutterSeed,s->amplitude):s->amplitude;
        if(ownership>=1)s->previewHandoff=false;
    }
    return !impl_->states.empty();
}
bool WingRuntime::preview(float amount,float period,float amplitude){
    if(!std::isfinite(amount)||!std::isfinite(period)||!std::isfinite(amplitude)||period<=0)return false;
    for(auto& s:impl_->states){std::lock_guard lock(s->mutex);
        s->steering={};s->action={};
        s->airflowMotion.reset();
        s->stuntPose=s->stuntCrest={};
        const float desiredAmplitude=std::clamp(amplitude,0.f,2.f);
        s->previewFlutter=s->previewing?desiredAmplitude+(s->previewFlutter-desiredAmplitude)*std::exp(-12*s->delta):desiredAmplitude;
        s->previewing=true;s->previewHandoff=false;s->pitch=0;s->sprintOwn=s->sprintFold=0;s->brakeWeight=0;s->brakeTime=-1;
        const float weight=std::clamp(amount,0.f,1.f);
        s->desired={0,0,weight,1-weight};
        // Keep the authored loop moving gently; preserve its current phase so
        // takeoff/glide continues from the exact displayed wing pose.
        s->clocks[2].rate=s->clocks[2].duration/period;
    }
    return !impl_->states.empty();
}
bool WingRuntime::parkPower(){bool ok=!impl_->states.empty();for(auto& s:impl_->states){std::lock_guard lock(s->mutex);
    const bool parked=s->displayed.flap==0&&s->desired.flap==0&&s->clocks[0].resetHidden(s->displayed.flap);
    if(parked)s->displayedPhase[0]=0;ok=parked&&ok;}return ok;}
bool WingRuntime::parkFast(){bool ok=!impl_->states.empty();for(auto& s:impl_->states){std::lock_guard lock(s->mutex);
    const bool parked=s->displayed.fast==0&&s->desired.fast==0&&s->clocks[1].resetHidden(s->displayed.fast,s->fastEntry);
    if(parked)s->displayedPhase[1]=s->fastEntry;ok=parked&&ok;}return ok;}
void WingRuntime::powerRate(float rate){if(!std::isfinite(rate)||rate<0||rate>40){
    diagnostic::report("wing.playback-rate-invalid","ignore rate command",impl_.get(),{},rate,40);return;}
    for(auto& s:impl_->states){std::lock_guard lock(s->mutex);s->clocks[0].rate=rate;}}
void WingRuntime::loopRate(float fast,float spread){for(auto& s:impl_->states){std::lock_guard lock(s->mutex);
    s->clocks[1].rate=s->originalRates[1]*glidePlaybackScale(s->displayed.fast,fast);s->clocks[2].rate=s->originalRates[2]*spread;}}
void WingRuntime::sprintStyle(float ownership,float fold,float flutter){
    const float own=std::isfinite(ownership)?std::clamp(ownership,0.f,1.f):0.f;
    const float progress=std::isfinite(fold)?std::clamp(fold,0.f,1.f):0.f;
    const float kept=std::isfinite(flutter)?std::clamp(flutter,0.f,1.f):1.f;
    for(auto& s:impl_->states){std::lock_guard lock(s->mutex);s->sprintOwn=own;s->sprintFold=progress;s->sprintFlutter=kept;}
}
void WingRuntime::updateAirflow(float dt,float speedRatio,float turn,float load,float weight){
    for(auto& s:impl_->states){
        std::lock_guard lock(s->mutex);
        // Only the player AWU binding resolves both shoulders and wrists.
        const auto& joints=s->steeringJoints;
        if(joints[0]<0||joints[2]<0||joints[3]<0||joints[5]<0)continue;
        s->airflowMotion.update(dt,speedRatio,turn,load,weight);
    }
}
void WingRuntime::setStuntWings(const stunt::Pose& pose){
    const auto sample=stunt_wings::sample(pose);
    const auto crest=stunt_wings::sample({stunt::Clip::loop,pose.crest,pose.crestWeight()});
    for(auto& s:impl_->states){
        std::lock_guard lock(s->mutex);
        if(s->steeringJoints[0]>=0&&s->steeringJoints[3]>=0){
            s->stuntPose=sample;s->stuntCrest=crest;
        }
    }
}
void WingRuntime::brakePose(float time,float weight,float retarget,float basePhase){
    const float w=std::isfinite(weight)?std::clamp(weight,0.f,1.f):0.f;
    const float t=std::isfinite(time)?time:-1.f;
    const float r=std::isfinite(retarget)?std::clamp(retarget,0.f,1.f):0.f;
    const float b=std::isfinite(basePhase)&&basePhase>=0?basePhase-std::floor(basePhase):-1.f;
    for(auto& s:impl_->states){std::lock_guard lock(s->mutex);s->brakeTime=t;s->brakeWeight=t>=0?w:0.f;s->brakeRetarget=r;s->brakeBase=b;}
}
void WingRuntime::pitch(float degrees){for(auto& s:impl_->states){std::lock_guard lock(s->mutex);s->pitch=degrees;}}
void WingRuntime::steer(const steering::Settings& settings,steering::Input input,float dt,float downEnd,const steering::ManeuverPose& action){
    for(auto& s:impl_->states){
        std::lock_guard lock(s->mutex);
        if(s->steeringJoints[0]<0||s->steeringJoints[3]<0)continue;
        s->action=action;
        s->steering.update(settings,input,dt,s->displayed.flap,s->clocks[0].phase,downEnd,false,action.movement);
    }
}
void WingRuntime::release(bool smooth){
    auto states=impl_->states;
    if(!smooth){std::lock_guard guard(registryMutex);for(const auto& [key,s]:controllers)
        if(s->owner==impl_.get()&&std::find(states.begin(),states.end(),s)==states.end())states.push_back(s);}
    for(auto& s:states){bool fade=false;{
        std::lock_guard lock(s->mutex);fade=smooth&&s->applied>0&&s->displayed.original<0.999999f;
        if(fade){s->releasing=true;s->desired=s->displayed;s->releaseSeconds=0;}else s->cancelled=true;
    }if(!fade)unregisterState(s);}
    impl_->states.clear();
}
}
