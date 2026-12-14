#pragma once
#include <memory>
#include "wing_maneuvers.hpp"
#include "stunt_pose.hpp"
namespace wingflight {
struct WingMatch;
struct WingPlayback;
class WingRuntime {
public:
    WingRuntime();
    ~WingRuntime();
    bool install(float amplitude);
    void advance(float delta);
    WingPlayback prepare(WingMatch match);
    bool blend(float flap,float ownership,float fast);
    bool preview(float amount,float period,float amplitude);
    bool parkPower();
    bool parkFast();
    void powerRate(float rate);
    void loopRate(float fast,float spread);
    void pitch(float degrees);
    // Sprint overlays (WF-066): ownership 0..1 of the sprint small wingbeat and
    // glide poses, and the AWU fold clip progress for dives.
    void sprintStyle(float ownership,float fold,float flutter);
    void updateAirflow(float dt,float speedRatio,float turn,float load,float weight);
    void setStuntWings(const stunt::Pose& pose);
    void brakePose(float time,float weight,float retarget,float basePhase);
    void steer(const steering::Settings&,steering::Input,float dt,float downEnd,const steering::ManeuverPose&);
    void release(bool smooth);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
