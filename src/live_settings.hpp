#pragma once
#include "config.hpp"
#include "gamepad_bindings.hpp"
#include <array>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <string>
#include <string_view>
#include <SKSE/InputMap.h>

namespace wingflight {
// Groups are presentation only. Sections and keys remain the persisted INI names.
// Appearance defaults are replaced by a per-wing editor in the menu.
enum class MenuGroup {
    movement,vertical,glide,manual,automatic,boost,angles,dive,fold,ground,idle,
    direction,response,turn,brake,settle,appearanceDefaults,followers,
    jump,opening,flutter,impact,legs,swing
};
struct LiveFloatSetting {
    const char* section;
    const char* key;
    const char* help;
    float minimum, maximum;
    float& (*value)(Configuration&);
    MenuGroup group;
    const char* label;
    const char* unit;
};
// This is the complete menu allowlist. All other settings remain startup-only.
inline constexpr auto liveFloatSettings = std::to_array<LiveFloatSetting>({
    {"WingSteering","ForwardSweepDegrees","How far both wings sweep back in forward flight. Zero removes this sweep.",0.0f,50.0f,[](Configuration& c)->float&{return c.wingSteering.forwardSweep;},MenuGroup::direction,"Forward sweep"," deg"},
    {"WingSteering","BackwardSweepDegrees","How far the wings cup forward in backward flight.",0.0f,55.0f,[](Configuration& c)->float&{return c.wingSteering.backwardSweep;},MenuGroup::direction,"Reverse sweep"," deg"},
    {"WingSteering","StrafeHeightDegrees","Total difference in wing elevation. When moving left the right wing rises and the left wing lowers.",0.0f,35.0f,[](Configuration& c)->float&{return c.wingSteering.sideHeight;},MenuGroup::direction,"Strafe height"," deg"},
    {"WingSteering","StrafeAmplitudePercent","Difference in stroke size between the pushing and trailing wing. Both stay on the same beat.",0.0f,100.0f,[](Configuration& c)->float&{return c.wingSteering.sideAmplitude;},MenuGroup::direction,"Stroke difference","%"},
    {"WingSteering","CruiseStrafePercent","How much of the sideways lean and stroke difference remains once sideways speed stabilizes.",0.0f,100.0f,[](Configuration& c)->float&{return c.wingSteering.cruiseSide;},MenuGroup::direction,"Steady strafe","%"},
    {"WingSteering","TipDragDegrees","How far the outer wing can trail acceleration or swing forward when braking.",0.0f,35.0f,[](Configuration& c)->float&{return c.wingSteering.tipDrag;},MenuGroup::response,"Wingtip drag"," deg"},
    {"WingSteering","TipLagSeconds","Time for the outer wing to follow about 90% of a change. Larger values give a slower follow-through.",0.03f,1.0f,[](Configuration& c)->float&{return c.wingSteering.tipLag;},MenuGroup::response,"Wingtip response"," s"},
    {"WingSteering","ResponseSeconds","Time to reach about 90% of a new direction in recovery. During a power downstroke the response is gentler.",0.05f,1.5f,[](Configuration& c)->float&{return c.wingSteering.response;},MenuGroup::response,"Wing response"," s"},
    {"WingSteering","WingTwistDegrees","Twist the two wing surfaces in different directions around their span.",0.0f,40.0f,[](Configuration& c)->float&{return c.wingSteering.wingTwist;},MenuGroup::turn,"Wing twist"," deg"},
    {"WingSteering","RedirectKickPercent","Strengthen the outside stroke and twist for one beat on lateral starts or reversals.",0.0f,100.0f,[](Configuration& c)->float&{return c.wingSteering.sideKick;},MenuGroup::turn,"Redirect kick","%"},
    {"WingSteering","OuterLeadPercent","Advance only the rendered outside wing within its existing beat.",0.0f,20.0f,[](Configuration& c)->float&{return c.wingSteering.outerLead;},MenuGroup::turn,"Outside wing lead","%"},
    {"WingSteering","BrakeSpeedPercent","Minimum speed along the flight path, dives and climbs included, for the brake after sprint flight, as a share of configured unboosted sprint speed.",0.0f,100.0f,[](Configuration& c)->float&{return c.wingSteering.brakeSpeed;},MenuGroup::brake,"Speed threshold","%"},
    {"WingSteering","BrakeLeanDegrees","Backward body lean added to the brake pose while braking after sprint flight.",0.0f,45.0f,[](Configuration& c)->float&{return c.wingSteering.brakeLean;},MenuGroup::brake,"Body lean"," deg"},
    {"WingSteering","BrakeBodyDelaySeconds","Seconds the body waits before it swings into the brake pose. 0.08 starts during the brake wingbeat, 0.13 as it begins to slow you; larger values swing later.",0.0f,0.3f,[](Configuration& c)->float&{return c.wingSteering.brakeBodyDelay;},MenuGroup::brake,"Body delay"," s"},
    {"WingSteering","BrakeImpulse","Speed each forward brake wingbeat takes away, in meters per second, spent as the wings sweep down. The brake beat repeats while more speed is left than the settle beat removes. Zero restores normal flight deceleration.",0.0f,20.0f,[](Configuration& c)->float&{return c.wingSteering.brakeImpulse;},MenuGroup::brake,"Brake beat"," m/s"},
    {"WingSteering","SettleImpulse","Speed the last, settling wingbeat takes away, in meters per second. It is applied in full: what it overshoots pushes the body back a little.",0.0f,20.0f,[](Configuration& c)->float&{return c.wingSteering.settleImpulse;},MenuGroup::settle,"Settle beat"," m/s"},
    {"WingSteering","BrakeReboundSeconds","Seconds for the backward drift after the settling wingbeat to come to rest.",0.05f,3.0f,[](Configuration& c)->float&{return c.wingSteering.brakeReboundSeconds;},MenuGroup::settle,"Rebound time"," s"},
    {"WingAppearance","ScalePercent","Player wing size, as a percentage of the original model. 100 restores original size. Applies to recognized AWU, custom and Vampire Lord wings on the ground and in flight; does not change the body or flight physics.",10,200,[](Configuration& c)->float&{return c.wingAppearance.scalePercent;},MenuGroup::appearanceDefaults,"Size","%"},
    {"WingAppearance","VerticalOffset","Move wings up (+) or down (-) along the torso, in character-local Skyrim units. Negative values allow waist placement. 0 restores the original attachment height. Independent of wing size; applies on the ground and in flight.",-60,60,[](Configuration& c)->float&{return c.wingAppearance.verticalOffset;},MenuGroup::appearanceDefaults,"Vertical offset",""},
    {"NPCFlight","FollowDistance","Distance behind the player's current position, in Skyrim units (70 units is about one metre). Saved values apply to airborne followers immediately.",70,2000,[](Configuration& c)->float&{return c.actors.followDistance;},MenuGroup::followers,"Follow distance"," units"},
    {"Jump","OverOpenPercent","Initial jump wing opening, independently set from 0 to 100. 100 opens fully, then WingSettleSeconds transitions to WingOpenPercent. Set both percentages equal for no return motion.",0,100,[](Configuration& c)->float&{return c.jumpWingOverOpenPercent;},MenuGroup::opening,"Peak opening","%"},
    {"Jump","WingOpenSeconds","Seconds to ease into the jump opening peak; also used to fold on landing.",.05f,3,[](Configuration& c)->float&{return c.jumpWingOpenSeconds;},MenuGroup::opening,"Time to open"," s"},
    {"Jump","WingSettleSeconds","Seconds to transition from OverOpenPercent to WingOpenPercent.",.05f,3,[](Configuration& c)->float&{return c.jumpWingSettleSeconds;},MenuGroup::opening,"Time to settle"," s"},
    {"Jump","WingFlutterPeriod","Seconds per jump wing flutter cycle. Smaller is faster; phase continues when adjusted. Uses the same authored spread loop as glide.",.2f,5,[](Configuration& c)->float&{return c.jumpWingFlutterPeriod;},MenuGroup::flutter,"Flutter period"," s"},
    {"Jump","WingFlutterAmplitude","Jump-only flutter amplitude: 0 = still, 1 = source motion, 2 = double. Independent of SpreadAmplitudeMultiplier. The wing opening pose blend still reduces visible motion at partial opening.",0,2,[](Configuration& c)->float&{return c.jumpWingFlutterAmplitude;},MenuGroup::flutter,"Flutter amplitude","x"},
    {"Jump","WingOpenPercent","Settled AWU dragon/feather wing opening during ordinary jumps: 0 = folded, 30 = subtle, 100 = fully spread. OverOpenPercent independently sets the initial opening. Does not change flight/glide, lift or jump height.",0,100,[](Configuration& c)->float&{return c.jumpWingOpenPercent;},MenuGroup::opening,"Settled opening","%"},
    {"Collision","Multiplier","Collision damage scale for the player and contacted actors. 0 disables damage.",0,10,[](Configuration& c)->float&{return c.collision.multiplier;},MenuGroup::impact,"Damage multiplier","x"},
    {"Collision","MinImpactSpeed","Safe closing speed into a surface, in Havok units. Tangential speed does not count. Base damage = 5 * (closing speed - this value)^2 * Multiplier, then native damage rules apply.",0,100,[](Configuration& c)->float&{return c.collision.minSpeed;},MenuGroup::impact,"Safe impact speed"," m/s"},
    {"Flight","Speed","Ordinary flight speed in Havok velocity units.",0.5f,20,[](Configuration& c)->float&{return c.tuning.speed;},MenuGroup::movement,"Flight speed"," m/s"},
    {"Flight","SprintSpeedMultiplier","Multiplier while the actor is actually sprinting; wingbeats add a separate bonus.",1,4,[](Configuration& c)->float&{return c.tuning.sprintSpeedMultiplier;},MenuGroup::movement,"Sprint multiplier","x"},
    {"Flight","TurnResponse","Horizontal steering response. Larger values turn faster.",0.1f,60,[](Configuration& c)->float&{return c.tuning.turnResponse;},MenuGroup::movement,"Turn response",""},
    {"Flight","Acceleration","Response when accelerating toward the requested speed.",0.1f,30,[](Configuration& c)->float&{return c.tuning.acceleration;},MenuGroup::movement,"Acceleration",""},
    {"Flight","Drag","Response when slowing down after movement input ends.",0.1f,30,[](Configuration& c)->float&{return c.tuning.drag;},MenuGroup::movement,"Drag",""},
    {"Flight","FlapImpulse","Vertical velocity budget per large wingbeat, delivered during its downstroke. Not a height distance.",0.1f,10,[](Configuration& c)->float&{return c.tuning.lift;},MenuGroup::manual,"Wingbeat impulse"," m/s"},
    {"Flight","MaxRise","Upper bound for wingbeat-added upward velocity, not height. Inherited faster native upward momentum is not abruptly braked in free flight.",0.5f,15,[](Configuration& c)->float&{return c.tuning.maxRise;},MenuGroup::vertical,"Maximum rise"," m/s"},
    {"Flight","Gravity","Shared simulated downward acceleration (Havok units/s^2) in manual and free flight. Native player gravity is temporarily disabled during full flight.",0.1f,20,[](Configuration& c)->float&{return c.tuning.gravity;},MenuGroup::vertical,"Gravity"," m/s^2"},
    {"Flight","GlideFallSpeed","Fall speed for outside-flight held-Jump glide and when automatic wingbeat stamina is unavailable. In a sprint glide this sets the low-speed sink reference. Actual sink depends on pitch and airspeed. Continuous flight's held Descend uses DescentSpeed instead.",0.1f,8,[](Configuration& c)->float&{return c.tuning.glideFall;},MenuGroup::glide,"Glide fall speed"," m/s"},
    {"Flight","GlideDeceleration","Maximum reduction of falling speed per second while entering outside-flight held-Jump glide, in Havok velocity units per second. Smaller values brake more gently; a faster initial fall takes longer to reach GlideFallSpeed. Does not change full-flight Descend or native horizontal/upward movement.",0.1f,30,[](Configuration& c)->float&{return c.tuning.glideDeceleration;},MenuGroup::glide,"Glide braking"," m/s^2"},
    {"Flight","GroundHoverHeight","Only with End Flight on Ground off and normal ground behavior: automatic beats in either K mode that start on the floor lift only to this clearance (Havok units; 1 is about 70 Skyrim units). Space keeps its full lift.",0.1f,3,[](Configuration& c)->float&{return c.tuning.groundHoverHeight;},MenuGroup::ground,"Hover height"," m"},
    {"Flight","GroundBeatDistance","Only with End Flight on Ground off and normal ground behavior: after touching down, automatic beats keep the normal speed while the floor below (vertical ray) is within this distance, and aim GroundHoverHeight above it. Farther away they slow, so you sink gently. Havok units; 1 is about 70 Skyrim units.",0.1f,3,[](Configuration& c)->float&{return c.tuning.groundBeatDistance;},MenuGroup::ground,"Ground range"," m"},
    {"Flight","DescentSpeed","Target sink speed outside sprint flight. Manual Flight descends with the wings raised. Hold Descend in Free or Continuous Flight to sink at this rate. In a wingbeat sprint, Descend commands a folded dive instead.",0.5f,8,[](Configuration& c)->float&{return c.tuning.descentSpeed;},MenuGroup::vertical,"Descent speed"," m/s"},
    {"Flight","GroundWingIdleSpeedPercent","Ground wing idle only: visual wingbeat speed as a percentage of normal speed. 100 = normal; 75 = 25% slower; 50 = half speed; 120 = 20% faster; 200 = double speed. Manual Space wingbeats keep their normal speed. Apply and Save takes effect immediately.",10,200,[](Configuration& c)->float&{return c.tuning.groundWingIdleSpeedPercent;},MenuGroup::idle,"Idle wing speed","%"},
    {"Flight","FlapCooldown","Minimum seconds between accepted manual wingbeats.",0.1f,2,[](Configuration& c)->float&{return c.tuning.flapCooldown;},MenuGroup::manual,"Wingbeat interval"," s"},
    {"Flight","FlapSpeedMultiplier","Each accepted sprint wingbeat adds this value minus 1 to the extra speed multiplier.",1,3,[](Configuration& c)->float&{return c.tuning.flapSpeedMultiplier;},MenuGroup::boost,"Speed per beat","x"},
    {"Flight","MaxFlapSpeedMultiplier","Upper limit of the separate wingbeat speed bonus.",1,4,[](Configuration& c)->float&{return c.tuning.maxFlapSpeedMultiplier;},MenuGroup::boost,"Wingbeat cap","x"},
    {"Flight","FlapSpeedHoldSeconds","Seconds to hold the wingbeat speed bonus before it fades.",0,10,[](Configuration& c)->float&{return c.tuning.flapSpeedHoldSeconds;},MenuGroup::boost,"Hold time"," s"},
    {"Flight","FlapSpeedFadeSeconds","Seconds used by the wingbeat speed bonus fade.",0.1f,10,[](Configuration& c)->float&{return c.tuning.flapSpeedFadeSeconds;},MenuGroup::boost,"Fade time"," s"},
    {"FreeFlight","AutoFlapImpulse","Automatic wingbeat velocity budget. With wingbeat propulsion on, Free Flight adjusts lift up to this limit to hold altitude. Also controls the available horizontal impulse.",0.1f,100,[](Configuration& c)->float&{return c.tuning.autoFlapImpulse;},MenuGroup::automatic,"Wingbeat impulse"," m/s"},
    {"FreeFlight","AutoFlapCost","Stamina once when a visible automatic downstroke starts. 0 makes automatic beats free; manual Space uses Stamina/FlapCost.",0,100,[](Configuration& c)->float&{return c.tuning.autoFlapCost;},MenuGroup::automatic,"Stamina per beat",""},
    {"Stamina","FlapCost","Stamina once when a visible manual downstroke starts, including takeoff and automatic high-speed entry. 0 disables this cost.",0,100,[](Configuration& c)->float&{return c.tuning.flapCost;},MenuGroup::manual,"Stamina per beat",""},
    {"SprintFlight","ClimbAngle","Sprint flight climbing steeper than this uses continuous large wingbeats. Space wingbeats cannot add sprint speed while climbing.",5,80,[](Configuration& c)->float&{return c.tuning.sprint.climbAngle;},MenuGroup::angles,"Climb angle"," deg"},
    {"SprintFlight","DiveAngle","Pitch down past this angle to glide without power. Pull up to spread the wings and coast until you slow to normal sprint speed. Hold Jump for 0.20 s to keep the wings open at any angle and speed. Tap to accelerate.",sprint::postureHysteresis,45,[](Configuration& c)->float&{return c.tuning.sprint.diveAngle;},MenuGroup::angles,"Dive angle"," deg"},
    {"SprintFlight","FullFoldAngle","Angle for full fold and the full dive multiplier. Set at least 1 degree beyond the dive angle. Hold Descend in sprint flight to dive without moving the camera. Release to follow your view again.",10,sprint::maxFoldAngle,[](Configuration& c)->float&{return c.tuning.sprint.fullFoldAngle;},MenuGroup::angles,"Full fold angle"," deg"},
    {"SprintFlight","MaxFoldPercent","How far the AWU fold animation plays at the full fold angle. 100 folds the wings onto the back; 0 keeps the glide open.",0,100,[](Configuration& c)->float&{return c.tuning.sprint.maxFoldPercent;},MenuGroup::angles,"Maximum fold","%"},
    {"SprintFlight","DiveSpeedMultiplier","Speed multiplier at full dive. Folded wings reach it faster. Tap Jump for a separate wingbeat boost. At 1, folding adds no extra acceleration. Gravity still acts.",1,4,[](Configuration& c)->float&{return c.tuning.sprint.diveSpeedMultiplier;},MenuGroup::dive,"Dive multiplier","x"},
    {"SprintFlight","DiveAcceleration","Extra acceleration during an automatic dive, in sprint speed multiples per second. Increases as the wings fold and the path steepens. Holding Jump keeps the wings open with gravity alone.",0.05f,5,[](Configuration& c)->float&{return c.tuning.sprint.diveAcceleration;},MenuGroup::dive,"Dive acceleration","x/s"},
    {"SprintFlight","DiveSpeedFadeSeconds","Time for the full folded dive bonus to fade after opening the wings. Drag and climbing can use up the speed sooner.",0.1f,10,[](Configuration& c)->float&{return c.tuning.sprint.diveSpeedFadeSeconds;},MenuGroup::dive,"Speed fade"," s"},
    {"SprintFlight","DiveShakePercent","Small flutter of the folded wings while diving, as a percentage of the fold animation. 0 holds them still.",0,10,[](Configuration& c)->float&{return c.tuning.sprint.diveShakePercent;},MenuGroup::fold,"Wing shake","%"},
    {"SprintFlight","GlideFlutterPercent","Share of the open-wing flutter kept in the sprint glide, both the motion and its flutter sound. Folding in a dive fades the sound out. 100 keeps the normal glide flutter; 0 holds the wings and the sound still.",0,100,[](Configuration& c)->float&{return c.tuning.sprint.glideFlutterPercent;},MenuGroup::fold,"Glide flutter","%"},
    {"Stamina","SustainPerSecond","Stamina consumed per second in free-flight mode. Manual flight and outside-flight held glide do not pay this cost. 0 disables it.",0,100,[](Configuration& c)->float&{return c.tuning.sustainCost;},MenuGroup::automatic,"Stamina per second",""},
    {"Jump","WingedHeightMultiplier","Multiplier of native ground-jump HEIGHT with supported wings. 1 disables the extra boost; AWU's boost may stack.",1,4,[](Configuration& c)->float&{return c.jumpHeightMultiplier;},MenuGroup::jump,"Jump height","x"},
    {"LowerBody","BlendInSeconds","Seconds to blend flight legs in, including armed relaxation when drawing a weapon.",0.05f,2,[](Configuration& c)->float&{return c.lowerBodyBlendIn;},MenuGroup::legs,"Blend in"," s"},
    {"LowerBody","BlendOutSeconds","Seconds to release the flight-leg overlay or armed relaxation when sheathing.",0.05f,2,[](Configuration& c)->float&{return c.lowerBodyBlendOut;},MenuGroup::legs,"Blend out"," s"},
    {"LowerBody","ThighAnimationWeight","Authored thigh animation retained during armed flight: 0 = current flight animation, 1 = original weapon/attack thighs.",0,1,[](Configuration& c)->float&{return c.legRelaxation.thighAnimationWeight;},MenuGroup::legs,"Thigh animation",""},
    {"LowerBody","SwingMaxDegrees","Maximum additional calf rotation about the knee hinge, relative to its flight pose. Feet receive a small ankle correction.",0,30,[](Configuration& c)->float&{return c.legRelaxation.maxSwingDegrees;},MenuGroup::swing,"Maximum swing"," deg"},
    {"LowerBody","SwingStiffness","Restoring spring strength. Larger values return to the target more firmly/quickly.",1,100,[](Configuration& c)->float&{return c.legRelaxation.stiffness;},MenuGroup::swing,"Stiffness",""},
    {"LowerBody","SwingDamping","Angular damping. Larger values reduce wobble; 0 allows continued oscillation.",0,40,[](Configuration& c)->float&{return c.legRelaxation.damping;},MenuGroup::swing,"Damping",""},
    {"LowerBody","SwingInertia","Acceleration and parent-rotation influence. Larger values make swing more noticeable; 0 removes driven swing.",0,3,[](Configuration& c)->float&{return c.legRelaxation.inertia;},MenuGroup::swing,"Inertia",""}
});

inline std::string validateLiveSettings(Configuration candidate) {
    for (const auto& setting : liveFloatSettings) {
        const auto value=setting.value(candidate);
        if (!std::isfinite(value) || value<setting.minimum || value>setting.maximum)
            return std::string(setting.section)+"/"+setting.key+" is out of range: value="+std::to_string(value)
                +" expected="+std::to_string(setting.minimum)+".."+std::to_string(setting.maximum)+".";
    }
    if(!sprint::foldAnglesOrdered(candidate.tuning.sprint))
        return "Full fold angle must be at least 1 degree beyond the glide/dive angle.";
    if(candidate.actors.autoWingsEffect==0||candidate.actors.autoWingsEffect>0xFFFFFF)return "Temporary AWU wings must use a valid local effect ID.";
    const auto keys=std::array{candidate.modeKey,candidate.landKey,candidate.descendKey,candidate.stuntKey};
    for (const auto code : keys)
        if (code >= SKSE::InputMap::kMacro_MouseWheelOffset) return "Use a keyboard key or mouse button (0..263).";
    for(std::size_t i=0;i<keys.size();++i)
        for(std::size_t j=i+1;j<keys.size();++j)
            if(keys[i]!=0 && keys[i]==keys[j]) return "Cycle Mode, Exit Flight, Descend and Stunt must use different keys or buttons. Duplicate binding="+std::to_string(keys[i])+".";
    if(const auto error=validateGamepadBindings({candidate.padMode,candidate.padLand,candidate.padDescend,candidate.padStunt});!error.empty())return error;
    return {};
}

// Use the same decimal conversion as INI output so live and reloaded values
// agree exactly, including halfway cases and floating-point representation.
inline void roundLiveSettings(Configuration& settings) {
    for(const auto& setting:liveFloatSettings) {
        auto& value=setting.value(settings);
        if(!std::isfinite(value))continue; // Validation still rejects invalid input.
        char text[64];
        const auto [end,writeError]=std::to_chars(text,text+sizeof(text),value,std::chars_format::fixed,2);
        float rounded{};
        if(writeError!=std::errc{})throw std::runtime_error("Cannot round a setting.");
        const auto [parsed,readError]=std::from_chars(text,end,rounded);
        if(readError!=std::errc{}||parsed!=end)throw std::runtime_error("Cannot read a rounded setting.");
        value=rounded;
    }
}

inline void applyLiveSettings(Configuration& current, Configuration candidate, float /*inverseWorldScale*/) {
    roundLiveSettings(candidate);
    for (const auto& setting : liveFloatSettings) setting.value(current)=setting.value(candidate);
    current.disableSprintWhenArmed=candidate.disableSprintWhenArmed;
    current.controlFlightFacing=candidate.controlFlightFacing;
    current.wingbeatPropulsion=candidate.wingbeatPropulsion;
    current.tuning.allowOverencumberedFlight=candidate.tuning.allowOverencumberedFlight;
    current.tuning.endFlightOnGround=candidate.tuning.endFlightOnGround;
    current.tuning.groundWingIdle=candidate.tuning.groundWingIdle;
    current.actors.enabled=candidate.actors.enabled;
    current.actors.airCombat=candidate.actors.airCombat;
    current.actors.autoWings=candidate.actors.autoWings;
    current.actors.autoWingsEffect=candidate.actors.autoWingsEffect;
    current.chineseInterface=candidate.chineseInterface;
    current.logSamples=candidate.logSamples;
    current.controlJumpWingAnimations=candidate.controlJumpWingAnimations;
    current.foldWingsWhileSneaking=candidate.foldWingsWhileSneaking;
    current.collision.enabled=candidate.collision.enabled;
    current.collision.damageActors=candidate.collision.damageActors;
    current.legRelaxation.enabled=candidate.legRelaxation.enabled;
    current.legRelaxation.secondaryMotion=candidate.legRelaxation.secondaryMotion;
    current.modeKey=candidate.modeKey;current.landKey=candidate.landKey;current.descendKey=candidate.descendKey;
    current.padMode=candidate.padMode;current.padLand=candidate.padLand;current.padDescend=candidate.padDescend;
    current.stuntKey=candidate.stuntKey;current.padStunt=candidate.padStunt;
}
}
