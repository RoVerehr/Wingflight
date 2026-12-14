#pragma once
#include "config.hpp"
#include "wing_sound.hpp"
#include "wing_runtime.hpp"
#include "ground_wing_recovery.hpp"
#include "logical_wings.hpp"
#include "registered_wings.hpp"
#include <RE/Skyrim.h>
#include <unordered_map>
#include <memory>

namespace wingflight {
// Borrowed for this update. runtimeArt is only supplied by an actor flight state
// holding its own temporary model; ordinary providers leave it null.
struct WingMatch { const WingProfile* profile{}; RE::ActiveEffect* effect{}; RE::Actor* owner{}; RE::NiAVObject* model{}; RE::TESForm* source{}; RE::ModelReferenceEffect* runtimeArt{};
    // Only hot-reloadable registrations need an owning reference.
    std::shared_ptr<const WingProfile> registration{};
};
struct WingPlayback {
    bool found{}, active{}, gliding{},spreadActive{};
    float spreadWeight{},graphSpreadWeight{};
    float spreadPhase{},spreadFrequency{};
    float spreadAudible{1}; // Flutter sound scale for the visible flutter (sprint glide/dive).
    float phase{}, frequency{}, duration{3.166667f};
    float flapWeight{}, glideWeight{}, graphWeight{-1}, otherWeight{}, graphGlideWeight{-1}, glidePhase{}, glideFrequency{};
    std::string activeSequence;
    bool steerable{};
};
class Wings {
public:
    bool initialize(float amplitude);
    void advanceVisual(float delta);
    void resolve(const Configuration& cfg);
    WingMatch find(RE::Actor* actor,bool ownedFlight=false,bool appearanceOnly=false) const;
    bool hasWingSource(RE::Actor* actor) const;
    bool send(WingMatch match, const std::string& event) const;
    WingPlayback prepareVisual(WingMatch match);
    void prepareContinuousAnimation(WingMatch match,bool active,bool highSpeed,float fastMultiplier,float dt=0);
    void setFlapRate(float rate);
    bool setBlend(WingMatch match, float flapWeight, float ownership=1,float fast=0) const;
    bool setJumpPreview(WingMatch match,float amount,float period,float amplitude);
    void playJumpOpeningSound(WingMatch match);
    bool parkInvisibleFlap();
    bool parkInvisibleGlide();
    void updateGlideRate(float multiplier,float spreadMultiplier=1);
    void updatePowerPitch(float degrees);
    void updateSprintStyle(float ownership,float fold,float flutter){if(!nativeActive_&&!registeredActive_&&!logicalActive_)runtime_.sprintStyle(ownership,fold,flutter);}
    void updateAirflow(float dt,float speedRatio,float turn,float load,float weight){
        if(!nativeActive_&&!registeredActive_&&!logicalActive_)runtime_.updateAirflow(dt,speedRatio,turn,load,weight);
    }
    void setStuntWings(const stunt::Pose& pose){if(!nativeActive_&&!registeredActive_&&!logicalActive_)runtime_.setStuntWings(pose);}
    // Sprint brake wing pose from the Blender work file (time < 0: none).
    void updateBrakePose(float time,float weight,float retarget,float basePhase){if(!nativeActive_&&!registeredActive_&&!logicalActive_)runtime_.brakePose(time,weight,retarget,basePhase);}
    void playBrakeBeat(WingMatch match);
    void steer(const steering::Settings& settings,steering::Input input,float dt,float downEnd,const steering::ManeuverPose& action){
        if(!nativeActive_&&!registeredActive_&&!logicalActive_)runtime_.steer(settings,input,dt,downEnd,action);
    }
    // quiet: the clips' own markers are consumed without sound (the brake wings are shown).
    void updatePowerSound(WingMatch match, const WingPlayback& playback, bool powerStroke=true,
                          bool quiet=false);
    void clearVisual(bool smooth=false);
    void updateGroundRecovery(WingMatch match,float dt,bool grounded,bool fullFlight);
    void resetGroundRecovery(){groundRecovery_.clear();}
private:
    bool nativeActive_{},artReady_{},registeredActive_{};
    bool logicalActive_{};
    LogicalWings logical_;
    WingProfile vampireProfile_;
    WingRuntime runtime_;
    mutable RegisteredWingRuntime registered_;
    std::unordered_map<const RE::ModelReferenceEffect*,GroundWingRecovery> groundRecovery_;
    std::unordered_map<RE::EffectSetting*, const WingProfile*> effects_;
    std::unordered_map<const WingProfile*, RE::BGSSoundDescriptorForm*> sounds_;
    std::unordered_map<const WingProfile*, RE::BGSSoundDescriptorForm*> fastSounds_;
    std::unordered_map<const WingProfile*, RE::BGSSoundDescriptorForm*> spreadSounds_;
    void clearRegistrationSounds();
    std::shared_ptr<const WingProfile> soundRegistration_;
    WingStrokeSound strokeSound_;
    WingStrokeSound fastSound_;
    WingFlutterSound flutterSound_;
};
float continuousWingClipRate(const RE::hkbClipGenerator* clip,const RE::hkbContext& context);
void observeContinuousWingClip(const RE::hkbClipGenerator* clip,float before,float dt,float rate);
}
