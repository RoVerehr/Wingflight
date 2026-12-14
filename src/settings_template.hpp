#pragma once
#include <string_view>
namespace wingflight {
inline constexpr std::string_view settingsTemplate = R"WF_INI(; Wingflight configuration schema 1.0.
; Player settings: Data/SKSE/Plugins/Wingflight/Settings.ini (normally MO2 Overwrite).
; First startup imports Wingflight.ini; later startups use only the player file.
; Startup preserves recognized values, adds new keys and removes obsolete keys.
; Migrated player files are backed up beside Settings.ini; the shipped INI is unchanged.
; The Flight panel includes automatic wingbeat impulse and cost, manual wingbeat cost and stamina drain.
; Other settings remain startup-only. External INI edits still require a restart.
; Wingflight: original provider wings are sampled and blended at runtime.
[WingAppearance]
; Legacy defaults for wings without individual appearance settings.
; Wing Appearance now edits only the current equipped/summoned wings.
; Individual NormalScalePercent, FlightScalePercent and VerticalOffset values
; are saved in Wingflight/Appearance/Presets.ini, keyed by plugin/local FormID.
; This legacy size initializes BOTH size modes (10..200%).
ScalePercent=100
; Torso-local Skyrim units (-60..60). Negative moves toward the waist.
; Legacy initial height for unconfigured wings. 0 is the original height.
VerticalOffset=0

[General]
Enabled=1
; Apply/save live in Mod Control Panel / Logging. Off by default.
; 0: initialization, compatibility decisions, warnings and errors only.
; 1: also record flight, wings, animation, NPC and combat details in Wingflight.log.
; Includes distinct lower-body clip paths (max 256 per launch) for LowerBodyExceptions.txt.
; Replaces the old DiagnosticSamples switch; its old value is intentionally retired.
DetailedLogging=0
; Wingflight panel only: 0 English, 1 Simplified Chinese. Change under Controls.
; Use a Chinese font in SKSE Menu Framework. Sidebar names update on restart.
ChineseInterface=0

[NPCFlight]
; Nearby loaded NPCs currently following the player can follow full flight if their wings bind.
; Uses the same wing-provider INIs as the player. No autonomous NPC takeoff.
; Ground follower packages, recruitment and waiting orders remain owned by their original mods.
; Apply/save live. Disabling prevents takeoff and safely lands airborne NPCs.
Enabled=1
; Apply/save live. 0: land safely for combat. 1: already-flying followers can fight in air.
; Native AI selects enemies, weapons/spells and attacks; Wingflight controls aerial positioning.
; Melee approaches the enemy; ranged flight uses the equipped attack's native range.
; Fleeing or unresolved target/equipment falls back to safe ground combat.
; After combat: resume following if the player is flying, otherwise land.
AirCombat=1
; Give wingless followers temporary AWU wings only while the player is in full flight.
; Requires installed AWU and its wing provider; existing supported wings take priority.
; No equipment or permanent abilities are added. Followers land before removal.
; Apply/save live. Default off.
AutoWings=0
; AWU local magic-effect ID (hex), selected by the AWU wing style menu.
; Existing airborne followers retain their current pair until landing.
AutoWingsEffect=00089A
; Maximum simultaneous NPC flight contexts (1..64); startup-only, not a recruitment limit.
MaxActors=32
; Distance behind the player's current position, in Skyrim units (70..2000).
; Apply/save live. No recorded routes. Later rows stay farther behind; collisions remain enabled.
FollowDistance=500.00

[Keyboard]
; Keyboard scan codes or mouse buttons: 256 left, 257 right, 258 middle, 259..263 extra.
; 0 = unbound. Scrolling the wheel is not a button press. Jump follows Skyrim's mapping.
; Takeoff: release Jump after a normal jump, then press Jump again in the air.
; K: manual/free flight. Space flaps inside either mode. C: native freefall.
; Outside flight: short AIR tap+release takes off; hold glides until release.
; K choice is remembered for the next takeoff and saved per character in the SKSE co-save.
; Missing preference defaults to Free Flight; outside-flight glide does not change it.
CycleMode=37
Land=46
Descend=29
; In sprint flight, tap Stunt while turning the view to roll. A sharper turn rolls faster.
; Hold Jump to glide and pull up past 50 degrees. Release Jump while inverted to roll upright.
; Defaults to X. If another Wingflight control already uses X, migration leaves Stunt unbound.
Stunt=45

[Gamepad]
; Raw XInput button masks, 0 = unbound. Jump follows the game mapping.
; Bind CycleMode, Land, Descend and Stunt in Mod Control Panel / Controls, then Apply and Save.
; Jump and Sprint follow the game mapping. 0 = Unbound. Deadzone is INI-only.
CycleMode=0
Land=0
Descend=0
Stunt=0
Deadzone=0.2

[Flight]
; Third-person flight with TDM. Face the camera heading while moving; orbit freely when hovering.
; Off restores the original forward / diagonal assist and leaves strafing and backing up to TDM.
ControlFlightFacing=1
; Experimental horizontal thrust for the player's AWU dragon and feather wings.
; In Free Flight, starts and turns redirect the stroke and shorten the return.
; Lift adjusts to support the current hover height. Manual Flight needs wingbeats to accelerate.
; Speed and Drag still apply. Acceleration and TurnResponse no longer set ordinary
; horizontal thrust. Sprint, its brake, continuous flight and ground movement stay unchanged.
WingbeatPropulsion=0
; Apply/save live. Default off: native overencumbrance blocks takeoff and held-Jump glide.
; Becoming overencumbered during flight/glide ends it through normal cleanup.
; 1 restores flight while overencumbered. Player only; ordinary jumps are unchanged.
AllowOverencumberedFlight=0
; Apply/save live. 1: normal ground contact ends full flight.
; 0 (default): retain flight on the ground; Jump lifts off again, Exit Flight releases it.
; GroundWingIdle chooses how retained flight behaves. Held-Jump glide still lands normally.
; Damaging collisions and other flight interruptions still end flight.
EndFlightOnGround=0
; Only when EndFlightOnGround=0. Apply/save live in the Flight panel.
; 0: normal flight; both K modes keep continuous low wingbeats after ground contact.
; Farther than GroundBeatDistance from the floor below, beat speed adjusts to sink at DescentSpeed; Jump restores normal flight.
; 1: grounded visual wingbeats without automatic lift/cost; Space provides takeoff lift.
GroundWingIdle=0
; GroundWingIdle=0 only. Havok units (1 = about 70 Skyrim units), 0.1..3. Space keeps full lift.
GroundHoverHeight=0.70
; GroundWingIdle=0 only. Floor distance below (vertical ray) for normal-speed ground beats, Havok units 0.1..3.
GroundBeatDistance=0.70
; Shared target sink speed: Manual Flight at rest, held Descend in Free/Continuous flight, and Normal ground descent.
; Havok units/s 0.5..8. Continuous flight uses this directly; physical wingbeats adjust speed.
; Manual Space keeps full strength. Outside-flight held-Jump glide uses GlideFallSpeed instead.
; Beats swing the speed slightly around the target; near 8 a swing can pass Collision/MinImpactSpeed and cause damage.
DescentSpeed=5.00
; GroundWingIdle=1 only. Visual wingbeat speed, 10..200 percent; 75 is 25% slower, 200 is double speed.
; Manual Jump wingbeats keep normal speed. Apply/save live in the Flight panel.
GroundWingIdleSpeedPercent=100.00
; Controller velocity units (Havok); tune in game after basic collision tests.
Speed=7.00
; Native actor sprint state selects this horizontal multiplier in all flight modes.
; Final target speed = Speed * SprintSpeedMultiplier (while sprinting) * flap bonus.
; Range 1..4; 1 disables base sprint acceleration. No effect on vertical speed.
SprintSpeedMultiplier=1.50
; 0 allows armed native sprint/high-speed flight; 1 forbids it during full flight.
; With 1, drawing a weapon ends high speed. Ground sprint and held glide stay native.
DisableSprintWhenArmed=0
; Acceleration changes speed; TurnResponse changes horizontal heading (larger = faster).
TurnResponse=12.00
Acceleration=4.00
Drag=1.20
; Total velocity lift budget per beat, delivered during visible downstroke progress.
FlapImpulse=6.50
MaxRise=10.00
; Shared simulated downward acceleration (Havok units/s^2) in both flight modes.
Gravity=6.00
; Glide speed limit without automatic wingbeat stamina and for outside-flight held Jump.
; Also sets the low-speed sink reference during a sprint glide. Pitch and speed affect the actual sink.
; Continuous flight's held Descend uses DescentSpeed instead.
GlideFallSpeed=3.00
; Maximum reduction of falling speed per second on entering held-Jump glide (0.1..30).
; Havok velocity units/s per second. Lower brakes more gently; faster falls take longer.
; GlideFallSpeed remains the final speed. Full-flight Descend is unchanged.
GlideDeceleration=10.00
FlapCooldown=0.50
; Actual sprint state + movement: each accepted flap adds this excess over 1x.
; 1.15 adds 0.15 to the separate flap multiplier per beat; 1 disables this bonus.
FlapSpeedMultiplier=1.15
MaxFlapSpeedMultiplier=1.60
FlapSpeedHoldSeconds=1.50
FlapSpeedFadeSeconds=3.00

[Stamina]
; 0..100, once at the first visible manual downstroke, including takeoff/high-speed entry.
; Raising is not charged; canceled beats release their pending reservation.
FlapCost=10.00
; 0..100 per second in Free Flight; this remains a continuous drain.
SustainPerSecond=0.00

[SprintFlight]
; Sprint flight normally follows the camera. Angles are degrees from horizontal.
; With beating wings, tap Jump in level flight or a dive to accelerate on release.
; Hold Jump for 0.20 s to glide with spread wings without an acceleration beat.
; Hold Descend during sprint flight to fold into a steep dive without moving the camera.
; Release to follow the current view or resume a still-held Jump glide.
; Pitch down to trade height for airspeed, then pull up to climb or level out.
; A prolonged climb loses speed and stalls. Release to resume automatic control.
; Climbing steeper than ClimbAngle: continuous large wingbeats; Space adds no sprint speed.
ClimbAngle=20.00
; Diving steeper than DiveAngle enters the same unpowered glide automatically.
; The wings fold as the angle steepens. Pull up to open them and coast until
; speed drops to normal sprint speed. Holding Jump overrides folding and recovery.
DiveAngle=10.00
; Full fold and dive multiplier angle, 10..85.94 degrees and at least 1 degree beyond DiveAngle.
FullFoldAngle=70.00
; AWU fold animation progress at FullFoldAngle; 100 folds the wings onto the back.
MaxFoldPercent=90.00
; Dive multiplier at FullFoldAngle. Wingbeat bonuses add on top. Set to 1 to disable extra folded acceleration.
DiveSpeedMultiplier=2.00
; Extra speed per second scales with actual descent and wing fold. A held Jump
; adds none. Then seconds for the full fold bonus to fade when coasting.
DiveAcceleration=0.90
DiveSpeedFadeSeconds=3.00
; Small flutter of the folded wings, as a percentage of the fold animation. 0 holds still.
DiveShakePercent=3.00
; Share of the open-wing flutter kept in the sprint glide, for the motion and its sound.
; Folding in a dive fades the sound out. 100 keeps the normal glide flutter.
GlideFlutterPercent=30.00

)WF_INI"
R"WF_INI([Compatibility]
; Suppress native sprint/exhaustion breathing during full airborne flight; preserves ground/NPC voices.
; Runtime dialogue conditions only; no voice files or saved forms are modified.
MuteFlightSprintBreath=1
; Optional AWU input and grounded-wing compatibility; auto-detected. AWU jump/damage settings stay unchanged.
AWU=1
; Keep custom weapon idle during flight: graph walk/run weights and visual sprint requests are suppressed.
ArmedFlightIdle=1
; Suppress foot contacts and direct foot SoundPlay annotations during flight, including retained ground contact.
; Ordinary ground movement and real landings after flight exit remain native.
MuteFlightFootsteps=1
; Use the resource's drawn-weapon / spell-hand flight poses too.
; Custom BFCO/MCO attack slots keep their own animations unless separately adapted.
PoseWhenWeaponsDrawn=1
; Master switch for the optional TDM yaw interface, including the original forward-flight assist.
; Armed attacks/aim, blocking and TDM target lock retain their own facing control.
TDMFlightFacing=1

[FreeFlight]
; Automatic hover uses visible downstroke lift and Wingflight's simulated gravity.
; Full flight temporarily disables the owned player's native gravity; exit/load restores it.
; Flight/Gravity and Flight/FlapImpulse are shared by manual and free flight.
; The reference altitude schedules raising early enough to absorb descent near it.
; Velocity budget per automatic beat, NOT a height distance. Flight/MaxRise caps added lift.
; With WingbeatPropulsion, ordinary automatic beats use only the lift required up to this limit.
; Lower impulse makes smaller hover excursions; very weak lift or slow raising can still lose altitude.
AutoFlapImpulse=7.00
; Stamina once at the first visible automatic downstroke. 0 is free; manual Space uses Stamina/FlapCost.
; Raising is not charged. Canceled beats release their pending reservation.
; Stamina/SustainPerSecond remains a separate optional free-flight drain.
AutoFlapCost=5.00
; INI only: UpstrokeSeconds, DownstrokeSeconds and RecoveryRate are read at startup.
; Seconds for automatic raising and the resisted power downstroke.
UpstrokeSeconds=0.65
DownstrokeSeconds=0.34
; Maximum recovery playback speed; automatically slows to bridge the next altitude-triggered beat.
; Recovery stays in motion. Does not change gravity, impulse or the downstroke duration.
RecoveryRate=0.90
; Manual Space uses FastUpstrokeSeconds/FastDownstrokeSeconds from the wing adapter INI.
; Hold Descend for physical wingbeats targeting Flight/DescentSpeed; Space can still climb.
; In Manual Flight the wings return to a raised resting pose without automatic descent beats.
; Press Jump for a power stroke. Tap again at any point to queue one follow-up.
; Release resumes automatic hover at the new altitude. For sprint dives see SprintFlight.

[Body]
; Add flight-path elevation to the existing high-speed body pose (armed and unarmed).
; Level flight keeps the authored/base lean. Climbing reduces lean; diving increases it.
; Code-only COM rotation; 0 disables this additional layer. Startup-only; restart after edits.
HighSpeedPitch=1
; Response time constant in seconds: larger values follow climbing/diving more slowly.
HighSpeedPitchBlendSeconds=0.25

; Unarmed humanoid flight poses: native idle, movement and sprint entries.
UnarmedFlightPoses=1
; Native flight-only pose transition times in seconds (0.05..3). Larger is slower.
; Movement sets the return to hover. Player movement starts and direction changes use half this time.
; Sprint has separate in/out times.
; These do not change physical acceleration or OAR's custom replacement blends.
MovementBlendSeconds=0.75
SprintBlendInSeconds=0.75
SprintBlendOutSeconds=0.75
; Master switch for left/right turn banking, armed and unarmed.
Banking=1

; Armed high-speed COM lean, retaining custom idle/attacks. Independent of LowerBody/Enabled.
; Target pitch0..90 degrees; FAR sprint COM is about 59.34. 0 switch disables the new lean.
; In/out are full-range blend seconds0.05..3; larger values change posture more slowly.
ArmedSprintLean=1
; Auto-straighten authored root/pelvis/spine yaw and side tilt during armed high-speed idle.
; Retain forward/back bends and hand keys; release for attack/aim/block. 0 disables it.
ArmedSprintAutoAlign=1
ArmedSprintLeanDegrees=60
ArmedSprintLeanInSeconds=0.5
ArmedSprintLeanOutSeconds=0.5

; Shared runtime banking for armed/unarmed ordinary and high-speed forward flight.
; OAR selects neutral forward poses; the code overlay supplies all turn banking.
; ArmedBanking below disables ONLY armed banking.
; Applied about actor forward, after armed sprint straightening. Banking is the shared master switch.
; Attacks, blocking and target lock release banking.
ArmedBanking=1

; Shared maximum left/right bank in degrees (0..45); 0 disables runtime banking for both states.
; Gentle turns produce a smaller lean. The bank grows with the heading difference
; between the camera and character, reaching full strength at 8 degrees.
BankDegrees=20

; Shared seconds from flat to maximum bank, or maximum back to flat (0.05..3).
; Does not control the authored forward/sprint pose transitions.
; Changing from full left to full right takes twice this time.
BankBlendSeconds=0.35

[Collision]
; Physical collision damage during full flight, including hard landings. 0 disables.
; Damaging impacts end flight and play a vanilla body-impact sound.
; Ordinary walking/falling and outside-flight held-Jump glide are unchanged.
Enabled=1
; Scale for player and directly contacted NPC/creature damage (0..10). 0 disables damage.
Multiplier=1.00
; Also hurt directly contacted actors, including allies. 0 = player damage only.
DamageActors=1
; Safe velocity into the collision surface in Havok units (0..100), not total movement speed.
; Base damage = 5 * max(0, impact speed - MinImpactSpeed)^2 * Multiplier.
; Native health/difficulty rules apply. Sliding along a wall does not count as a head-on hit.
; One continuous contact causes at most one hit; separate before hitting again.
MinImpactSpeed=8.00

[Wings]
; One Space-equivalent power beat on actual high-speed entry. 0 disables; 1 enables.
; Includes normal flap bonus/cost; waits for cooldown and cancels on high-speed exit.
FlapOnHighSpeedEntry=1
; Seconds after a high-speed large downstroke before blending back to small wingbeats (0..5).
; 0 starts the blend immediately; does not change the downstroke or blend duration.
; Does not affect ordinary flight or the Vampire Lord continuous large-wing loop. Restart after editing.
HighSpeedFlapHoldSeconds=0.50
; Wing-only counter-pitch during high-speed large beats, degrees 0..90.
; Fitted root stays fixed; subsequent two wing joints share correction 25/75%.
; Relative correction, not absolute world pitch. 0 disables; body/cruise unchanged.
HighSpeedPowerStrokeWingPitch=30
; Expanded flutter: stamina fallback glide and outside-flight held-Jump glide.
; Independent controls: playback speed changes frequency; amplitude changes motion around the expanded pose.
; Playback speed multiplier: 1 = original, 0.5 = half speed, 2 = double speed. Range: 0.25..4.
SpreadPlaybackMultiplier=1.00
; Flutter amplitude: 1 = original, 0.5 = half, 0 = fixed expanded center pose, 2 = double joint excursion. Range: 0..2.
; Amplitude does not change descent speed, cycle duration, large power strokes or high-speed small wingbeats.
SpreadAmplitudeMultiplier=0.5

; Sprint / high-speed flight: playback speed of the small-amplitude cruise wingbeats. Range: 0.25..4.
; 1 = original speed, 1.2 = 1.2x speed. Does not control Space-triggered large power strokes.
; Fairy/Chaurus: flight (including Descend) and held-Jump glide use the full jump loop at 4x.
; Sprint wing rate is 4x multiplied by this value. Ground animation is unchanged.
FastFlapPlaybackMultiplier=1.20

)WF_INI"
R"WF_INI([WingSteering]
; Player AWU dragon and feathered wings. Change these in Wing Steering, then Apply and Save.
ForwardSweepDegrees=9.00
BackwardSweepDegrees=22.00
StrafeHeightDegrees=8.00
StrafeAmplitudePercent=20.00
CruiseStrafePercent=20.00
TipDragDegrees=8.00
TipLagSeconds=0.10
ResponseSeconds=0.42
WingTwistDegrees=12.00
RedirectKickPercent=40.00
OuterLeadPercent=5.00
BrakeSpeedPercent=70.00
BrakeLeanDegrees=20.00
; Seconds the body waits before it swings into the brake pose. 0.08 starts during the brake wingbeat, 0.13 as it begins to slow you.
BrakeBodyDelaySeconds=0.12
; Sprint brake (animated in Wingflight - Brake Animation): speed each brake wingbeat takes away, m/s.
; The brake beat repeats while more is left than the settle beat takes. 0 restores normal deceleration.
BrakeImpulse=7.00
; The settling wingbeat into hover, m/s, applied in full; the overshoot drifts back and settles.
SettleImpulse=6.00
BrakeReboundSeconds=0.80

)WF_INI"
R"WF_INI([Jump]
; Control partial jump opening; AWU dragon/feather airborne flutter requires held Jump.
; Includes native falling after flight exit or stepping off a ledge, without controlling other wing actions.
; 0 restores native jump/fall wing behavior; full flight and Glide/Enabled are unchanged.
; While swimming, block wing jump-opening events only; normal ascent and swimming animations remain native.
; Sneaking, weapon draw and casting remain native. Live in the Jump panel.
ControlWingAnimations=1
; Fold player AWU dragon/feather wings during grounded sneaking, in either camera view.
; Independent of ControlWingAnimations. Airborne motion, flight and swimming take priority.
FoldWingsWhileSneaking=0
; AWU dragon/feather wing opening during ordinary jumps (0..100 percent).
; 0 = folded, 30 = subtle opening, 100 = fully spread. Live in Mod Control Panel / Jump.
; Final opening after the initial OverOpenPercent pose; small continuous motion remains.
; Does not change flight/glide wing control, lift or jump height.
WingOpenPercent=15.00
; Initial opening (0..100), independently set. 100 = fully open before settling.
; Example: OverOpenPercent=100 and WingOpenPercent=20 opens fully, then settles to 20.
; Set both percentages equal to remove the return motion.
OverOpenPercent=30.00
; Seconds to open to the peak, also used to fold on landing (0.05..3).
WingOpenSeconds=0.40
; Seconds to transition from OverOpenPercent to WingOpenPercent (0.05..3).
WingSettleSeconds=1.00
; Seconds per jump flutter cycle; smaller is faster (0.2..5).
; Same original spread/flutter loop as glide, with independent timing and amplitude.
WingFlutterPeriod=1.00
; Jump-only flutter amplitude (0..2): 0 = still, 1 = original, 2 = double.
; NOT multiplied by Wings/SpreadAmplitudeMultiplier. Partial WingOpenPercent still blends the motion with folded wings.
WingFlutterAmplitude=1.00
; Both AWU and Wingflight jump boosts can stack. Set WingedHeightMultiplier=1 for no extra Wingflight boost.
; Height multiplier, not velocity multiplier. Only the winged player native ground jump.
WingedHeightMultiplier=1.00

[Glide]
; Outside full flight: 1 = Wingflight held-Jump glide; 0 = AWU/other mods control it.
; Full-flight flapping/coasting are unaffected. AWU keeps its own MCM Gliding toggle.
Enabled=1
; Outside flight only: hold mapped Jump to spread wings; release returns to native falling.
HoldSeconds=0.25

[LowerBody]
; Lower Body tuning applies live through Mod Control Panel / Apply and Save.
; Direct INI edits require a restart. Enabled remains startup-only.
; Animation path logging follows General/DetailedLogging and applies live.
; Armed full flight only: preserve some authored thigh motion and add bounded knee inertia.
; 0 uses the selected flight animation legs without thigh retention or secondary swing.
RelaxedArmedLegs=1
; Original weapon/attack thigh animation retained: 0 = flight animation, 1 = original thighs. Range 0..1.
; Applied gradually with BlendInSeconds/BlendOutSeconds on drawing/sheathing.
ThighAnimationWeight=0.40
; Visual spring motion for calves/feet; 0 disables swing while keeping thigh retention.
SecondaryMotion=1
; Maximum added knee hinge rotation around the flight reference, degrees (0..30). 0 disables swing.
; This is a limit, not constant swing. Motion settles during steady flight.
; Feet inherit the calf and receive a small ankle correction. No sideways knee bending.
SwingMaxDegrees=30.00
; Restoring spring strength (1..100): larger values return to the target more firmly/quickly.
SwingStiffness=3.00
; Angular damping (0..40): larger values reduce wobble; 0 allows continued oscillation.
SwingDamping=5.00
; Acceleration/body-rotation influence (0..3): larger values make swing more noticeable.
; 0 removes driven swing. Bounded procedural motion only, not Havok ragdoll physics.
SwingInertia=2.00

; Armed third-person flight legs follow Hover, Forward Flight and Fast Flight HKX loops.
; Uses the installed flight pose set. FAR poses require Flying Animations - Resource.
; Changes between references use Body/MovementBlendSeconds and SprintBlendIn/OutSeconds.
; Upper-body animation/events and bone translations/scales stay authored.
; Body/ArmedSprintLean separately controls armed high-speed COM pitch.
; Full flight only; outside-flight held-space glide keeps its native falling pose.
; 0 restores the original weapon/attack legs. Unarmed full-body poses are unaffected.
; FlightLegPose.ini is obsolete; the reference is sampled from the animation files.
Enabled=1
BlendInSeconds=0.30
BlendOutSeconds=0.25
)WF_INI";
}
