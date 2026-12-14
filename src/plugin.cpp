#include <RE/Skyrim.h>
#include "callback_slot.hpp"
#include "actor_state.hpp"
#include <SKSE/SKSE.h>
#include <Windows.h>
#include <spdlog/sinks/basic_file_sink.h>
#include <array>
#include <atomic>
#include <mutex>
#include "config.hpp"
#include "flight_save.hpp"
#include "wings.hpp"
#include "wing_appearance.hpp"
#include "continuous_wing_rate.hpp"
#include "vampire_runtime.hpp"
#include "vampire_policy.hpp"
#include "vampire_travel.hpp"
#include "wing_blend.hpp"
#include "tdm_yaw.hpp"
#include "air_input.hpp"
#include "glide_clip.hpp"
#include "awu_compatibility.hpp"
#include "lower_body.hpp"
#include "flight_pitch.hpp"
#include "footstep_policy.hpp"
#include "flight_audio.hpp"
#include "flight_effects.hpp"
#include "armed_idle_policy.hpp"
#include "armed_sprint_clip.hpp"
#include "flight_pose.hpp"
#include "flight_direction.hpp"
#include "flight_pose_policy.hpp"
#include "settings_menu.hpp"
#include "settings_file.hpp"
#include "live_settings.hpp"
#include "runtime_support.hpp"
#include "sprint_fall_guard.hpp"
#include "gravity_lease.hpp"
#include "flight_foot_ik.hpp"
#include "controller_support.hpp"
#include "external_flight_policy.hpp"
#include "airborne_exit.hpp"
#include "flight_buttons.hpp"
#include "menu_flight_pause.hpp"
#include "diagnostics.hpp"
#include "flight_collision.hpp"
#include "held_wings.hpp"
#include "wing_models.hpp"
#include "jump_wing_preview.hpp"
#include "actor_flight.hpp"
#include "logging.hpp"
#include "brake_flight.hpp"

namespace {
using namespace wingflight;
Configuration config;
Flight flight;
FlightFootIK flightFootIK;
FlightCollision flightCollision;
MenuFlightPause menuFlightPause;
vampire::BatTravel nativeBatTravel;
bool nativeTravelWasPaused{};
unsigned nativeBatVelocitySamples{};
std::atomic_bool tweenHandoffPending{},flightMenuSuspended{};
std::atomic_bool sceneLoadRequested{},sceneLoading{};
RE::TESGlobal* worldTransitionInProgress{};
bool sceneFlightPending{};
float sceneFlightWait{};
struct OwnedGravity {
    RE::NiPointer<RE::bhkCharacterController> controller;
    GravityLease lease;
    void release(){if(controller){lease.release(controller->gravity);controller.reset();}}
    void apply(RE::bhkCharacterController* current){
        if(current!=controller.get()){release();controller.reset(current);}
        if(controller)lease.apply(controller->gravity);
    }
} ownedGravity;
RE::TESGlobal* freeClimbState{};
bool freeClimbOwnsPlayer{};
std::optional<float> gravityBeforeFreeClimb;
RE::NiPointer<RE::bhkCharacterController> freeClimbController;

bool freeClimbAttached(){return freeClimbState&&freeClimbState->value==100.0f;}

Wings wings;
std::atomic_bool ready{};
bool loaded{}, resetGraphs{true};
int resumeMode{-1};
Mode preferredFlightMode{Mode::free};
float resumeWait{}, resumeRetry{}, sampleTimer{}, wingRetry{}, ceilingTimer{}, bodyRetry{};
// Brief wing-visual or graph-variable gaps (rebinds, other animation mods) are
// tolerated; only a persistent failure ends flight.
float visualMissing{}, graphMissing{};
FlightExitWingWindow flightExitWings;
constexpr float visualFailureGrace=1.5f;
std::atomic_bool managedAirAnimation{};
std::atomic_uint blockedBodyEvents{};
std::atomic_uint blockedSprintEvents{};
ArmedSprintLatch armedSprintLatch;
WingMotion wingMotion;
BodyMotion bodyMotion;
float flightBankTurn{};
steering::Maneuvers wingManeuvers;
// Sprint brake animated in Blender ("Wingflight - Brake Animation", WF-066); replaces the single counterstroke.
brake::Controller sprintBrake;
// DetailedLogging: per-frame wing positions around the brake handoff (WF-066 jump check).
float brakeTraceSeconds{};RE::NiPoint3 brakeTraceTip{};
RE::NiPoint3 bodyRelative(RE::NiAVObject* root,const char* name){
    auto node=root?root->GetObjectByName(name):nullptr;
    if(!node)return {NAN,NAN,NAN};
    return root->world.rotate.Transpose()*(node->world.translate-root->world.translate);
}
steering::BodyAction bodyAction;
pose::TravelInput travelInput;
void clearManeuvers(){
    resetFlightEffects();
    wingManeuvers.reset();sprintBrake={};bodyAction={};travelInput={};
    flight.clearStunt();setStuntBody({});wings.setStuntWings({});
}
FlightFacing flightFacing;
WingBlend wingBlend;
WingBlend fastBlend;
// Sprint postures (WF-066): level rhythm, dive fold and the overlay ownership.
sprint::Rhythm sprintRhythm;
WingBlend sprintStyleBlend;
sprint::Posture loggedSprintPosture{sprint::Posture::level};
bool loggedSprintGlide{};
AirInput airInput;
JumpBoost jumpBoost;
JumpWingPreview jumpWingPreview;
bool jumpPreviewOwned{};
RE::ActiveEffect* jumpPreviewEffect{}; // identity only
std::atomic_bool groundJumpRequested{};
WingEntry wingEntry;
float blendTrace{}, blendSample{};
bool blendTarget{true}, blendMissingReported{};
RE::bhkCharacterController* flightController{}; // identity only; always reacquire before access
ControllerSupport controllerSupport;
RE::ActiveEffect* visualEffect{}; // identity only, never dereferenced after the frame
RE::FormID flightRace{};
bool flightLordBody{};
RE::NiAVObject* visualActorRoot{}; // identity only
RE::TESObjectCELL* lastCell{};
RE::TESWorldSpace* lastWorld{};
bool lastInterior{};
RE::NiPoint3 lastPosition{};
std::string lastEvent, lastProfile;
bool supported(RE::bhkCharacterController* controller);
bool physicalSupported(RE::bhkCharacterController* controller);
bool presentationSupported(RE::bhkCharacterController* controller);
bool actorGraphSafe(RE::PlayerCharacter* player) {
    return player && player->Is3DLoaded() && !player->IsDead() && !knockedDown(player)
        && player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth) > 0;
}
bool externalFrameworkPresent{};
RE::TESGlobal* externalFlyingToggle{};
ExternalFlightOwner currentExternalFlight(RE::PlayerCharacter* player){
    bool frameworkFlying{};
    if(externalFrameworkPresent&&actorGraphSafe(player))
        player->GetGraphVariableBool("FlightFramework_IsFlying",frameworkFlying);
    return externalFlightOwner(frameworkFlying,externalFlyingToggle?externalFlyingToggle->value:0.f);
}
// Names every failed hard condition, so a single user log identifies the cause.
std::string unsafeActorReason(RE::PlayerCharacter* player){
    if(!player)return "unsafe actor: no player";
    std::string failed;
    auto add=[&](const char* what){if(!failed.empty())failed+=", ";failed+=what;};
    if(!player->Is3DLoaded())add("3D unloaded");
    if(player->IsDead())add("dead");
    if(knockedDown(player))add(fmt::format("knock state {}",static_cast<unsigned>(player->AsActorState()->GetKnockState())).c_str());
    if(!(player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth)>0))add("health not positive");
    if(player->Is3DLoaded()&&!player->GetCharController())add("no character controller");
    return "unsafe actor: "+(failed.empty()?std::string("state changed during update"):failed);
}
void adoptFlightController(RE::bhkCharacterController* live){
    if(!live||live==flightController)return;
    // A rebuilt 3D/physics proxy replaces the controller. Follow the live one:
    // the gravity lease moves with ownedGravity, and flight state is unchanged.
    if(flight.flying())controllerSupport.replaced();
    SKSE::log::info("Flight controller replaced: previous={:X} current={:X}; continuing flight on the live controller; rawSupported={} heldSupported={} supportHandoff={}",
        reinterpret_cast<std::uintptr_t>(flightController),reinterpret_cast<std::uintptr_t>(live),
        physicalSupported(live),controllerSupport.supported(physicalSupported(live)),controllerSupport.pending());
    flightController=live;flightCollision.reset();flight.resetPropulsion();ceilingTimer=0;
}
bool nativeBatAnimationDriven(RE::PlayerCharacter* actor){
    bool value{};return ready&&loaded&&flight.flying()&&usesVampireLordBehavior(actor)&&actorGraphSafe(actor)
        &&actor->GetGraphVariableBool("bAnimationDriven",value)&&value;
}
bool armedFlightGate(RE::PlayerCharacter* player,bool enabled){
    if(!player||!actorGraphSafe(player)||usesVampireLordBehavior(player))return false;
    const auto controller=player->GetCharController();
    return useArmedFlightIdle(enabled,ready&&managedAirAnimation,
        player->AsActorState()->IsWeaponDrawn(),controller&&controller==flightController&&!player->IsInKillMove(),
        presentationSupported(controller));
}
bool armedIdleEligible(RE::PlayerCharacter* player){return armedFlightGate(player,config.armedFlightIdle);}
bool firstPersonSprintIdleEligible(RE::PlayerCharacter* player){
    if(!ready||!loaded||!flight.flying()||!actorGraphSafe(player)||player->IsInKillMove())return false;
    const auto camera=RE::PlayerCamera::GetSingleton();
    const auto controller=player->GetCharController();
    return camera&&camera->IsInFirstPerson()&&controller&&controller==flightController&&!supported(controller);
}
bool unarmedPoseEligible(RE::PlayerCharacter* player){
    if(!player||!actorGraphSafe(player))return false;
    const auto controller=player->GetCharController();
    return flightPoseReady()&&pose::allowed(ready&&loaded&&flight.flying(),player->AsActorState()->IsWeaponDrawn(),
        !usesVampireLordBehavior(player),controller&&controller==flightController&&!player->IsInKillMove(),
        presentationSupported(controller),config.bodyTiming.enabled);
}
bool armedSprintForbidden(RE::PlayerCharacter* player){return armedFlightGate(player,config.disableSprintWhenArmed);}

bool uiMenuOpen() {
    const auto ui = RE::UI::GetSingleton();
    return settingsMenuOpen() || !ui || ui->GameIsPaused() || ui->IsApplicationMenuOpen() || ui->IsItemMenuOpen()
        || ui->IsModalMenuOpen() || ui->IsMenuOpen(RE::Console::MENU_NAME)
        || ui->IsMenuOpen(RE::TweenMenu::MENU_NAME);
}
bool worldPaused(){
    const auto ui=RE::UI::GetSingleton();const auto main=RE::Main::GetSingleton();
    return !ui||worldSimulationPaused(ui->GameIsPaused(),main&&main->GetRuntimeData().freezeTime);
}
bool menuOpen(){return worldPaused()||flightMenuSuspended.load()||tweenHandoffPending.load();}
struct FlightMenuEvents : RE::BSTEventSink<RE::MenuOpenCloseEvent> {
    RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* event,RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override {
        // UI events still run while the paused player receives no updates.
        if(event&&event->menuName==RE::TweenMenu::MENU_NAME)tweenHandoffPending=true;
        if(event&&event->menuName==RE::LoadingMenu::MENU_NAME){
            sceneLoading=event->opening;
            if(event->opening&&ready&&loaded&&flight.flying())sceneLoadRequested=true;
        }
        return RE::BSEventNotifyControl::kContinue;
    }
} flightMenuEvents;
struct InputState {
    struct Held { bool forward{}, back{}, left{}, right{}, jump{}, down{}, sprint{}; };
    stunt::Look look;
    std::array<Held, 3> held{};
    float stickX{}, stickY{};
    bool flap{}, takeoff{},cycle{},land{},released{};
} input;
std::mutex inputMutex;
void clearInput() { std::lock_guard lock(inputMutex); input = {}; }
bool jumpHeld() {
    std::lock_guard lock(inputMutex);
    for(const auto& held:input.held)if(held.jump)return true;
    return false;
}

void discardExternalFlightInput(){
    std::lock_guard lock(inputMutex);
    bool held{};for(const auto& device:input.held)held|=device.jump;
    airInput.cancel(held);
    input.flap=input.takeoff=input.cycle=input.land=input.released=false;
    input.look={};
    jumpBoost.reset();groundJumpRequested=false;
}
struct InputEvents : RE::BSTEventSink<RE::InputEvent*> {
    RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* events, RE::BSTEventSource<RE::InputEvent*>*) override {
        if (!ready || !loaded || !events) { return RE::BSEventNotifyControl::kContinue; }
        if (worldPaused()||freeClimbAttached()) { clearInput(); return RE::BSEventNotifyControl::kContinue; }
        std::lock_guard lock(inputMutex);
        for (auto event = *events; event; event = event->next) {
            if(const auto mouse=event->AsMouseMoveEvent()){
                input.look.mouseUp-=static_cast<float>(mouse->mouseInputY);
                continue;
            }
            if(event->GetEventType()==RE::INPUT_EVENT_TYPE::kDeviceConnect){
                input.look.stickUp=0;
            }
            if (const auto axis = event->AsThumbstickEvent()) {
                if (axis->IsLeft()) {
                    input.stickX = axis->xValue; input.stickY = axis->yValue;
                    stick(input.stickX, input.stickY, config.deadzone);
                }else if(axis->IsRight()){
                    input.look.stickUp=std::abs(axis->yValue)>.24f?axis->yValue:0.f;
                }
                continue;
            }
            const auto button = event->AsButtonEvent();
            if (!button) { continue; }
            const bool pad = button->device == RE::INPUT_DEVICE::kGamepad;
            const bool keyboard = button->device == RE::INPUT_DEVICE::kKeyboard;
            auto& held = input.held[pad ? 1 : keyboard ? 0 : 2];
            const auto binding = flightButton(button->GetDevice(), button->GetIDCode());
            const std::string_view name = button->QUserEvent().c_str();
            const bool pressed = button->IsPressed();
            const bool edge = button->IsDown();
            if (name == "Forward") { held.forward = pressed; }
            if (name == "Back") { held.back = pressed; }
            if (name == "Strafe Left") { held.left = pressed; }
            if (name == "Strafe Right") { held.right = pressed; }
            if (name == "Sprint") { held.sprint = pressed; }
            if (name == "Jump") {
                bool airborneAtPress = false;
                if (edge && !held.jump) {
                    const auto player = RE::PlayerCharacter::GetSingleton();
                    const auto controller = player ? player->GetCharController() : nullptr;
                    airborneAtPress = controller && player->IsInMidair() && !supported(controller);
                }
                const auto request = classifyJumpPress(edge, held.jump, airborneAtPress);
                input.flap |= request.flap;
                input.takeoff |= request.takeoff;
                if(button->IsUp())input.released=true;
                held.jump = pressed;
            }
            if (edge && binding.matches(config.modeKey, config.padMode)) { input.cycle = true; }
            if (edge && binding.matches(config.landKey, config.padLand)) { input.land = true; }
            if (binding.matches(config.descendKey, config.padDescend)) { held.down = pressed; }
            if(edge&&binding.matches(config.stuntKey,config.padStunt))input.look.tap=true;
        }
        return RE::BSEventNotifyControl::kContinue;
    }
} inputEvents;

Controls consumeInput() {
    std::lock_guard lock(inputMutex);
    Controls result;
    for (const auto& held : input.held) {
        result.forward += static_cast<float>(held.forward) - static_cast<float>(held.back);
        result.right += static_cast<float>(held.right) - static_cast<float>(held.left);
        result.up |= held.jump; result.down |= held.down; result.sprint |= held.sprint;
    }
    result.right += input.stickX; result.forward += input.stickY;
    result.look=input.look;
    input.look.mouseUp=0;input.look.tap=false;
    result.flap = input.flap; result.takeoff = input.takeoff; result.cycle = input.cycle; result.land = input.land;
    result.jumpPressed=input.flap;result.airPress=input.takeoff;result.jumpReleased=input.released;
    input.flap = input.takeoff = input.cycle = input.land = input.released = false;
    return result;
}

// States that genuinely end flight: physics/animation ownership belongs elsewhere.
bool usable(RE::PlayerCharacter* player) {
    return player && player->Is3DLoaded() && player->GetCharController() && !player->IsDead()
        && !player->AsActorState()->IsSwimming() && !player->IsOnMount()
        && !player->AsActorState()->IsBleedingOut() && player->AsActorState()->GetKnockState() == RE::KNOCK_STATE_ENUM::kNormal
        && player->AsActorState()->GetSitSleepState() == RE::SIT_SLEEP_STATE::kNormal;
}
bool ownedSprintFallCheck(RE::Actor* actor){
    const auto player=RE::PlayerCharacter::GetSingleton();
    return ready&&loaded&&actor==player&&flight.flying()&&!nativeBatTravel.yielding()
        &&actorGraphSafe(player)&&usable(player)&&player->GetCharController()==flightController;
}
// Temporary control/camera locks from scenes, camera or animation mods. Flight
// is held in place rather than ended; new flight still waits for them to clear.
bool controlsAvailable() {
    const auto controls = RE::ControlMap::GetSingleton();
    const auto camera = RE::PlayerCamera::GetSingleton();
    return controls && controls->IsMovementControlsEnabled()
        && camera && (camera->IsInFirstPerson() || camera->IsInThirdPerson());
}
void updateMenuPause(float delta) {
    if(tweenHandoffPending.exchange(false))menuFlightPause.tweenEvent();
    const auto camera=RE::PlayerCamera::GetSingleton();
    const auto controls=RE::ControlMap::GetSingleton();
    const bool transition=camera&&camera->currentState
        &&(camera->currentState->id==RE::CameraStates::kTween||camera->currentState->id==RE::CameraStates::kPCTransition);
    const bool gameplayReady=controls&&controls->IsMovementControlsEnabled()&&camera
        &&(camera->IsInFirstPerson()||camera->IsInThirdPerson());
    const bool suspended=menuFlightPause.update(delta,ready&&loaded&&flight.active(),worldPaused(),transition,gameplayReady,
        uiMenuOpen()&&!worldPaused());
    const bool previous=flightMenuSuspended.exchange(suspended);
    if(previous!=suspended&&flight.active())
        SKSE::log::debug("Flight menu handoff: suspended={} camera={} movementEnabled={}",suspended,
            camera&&camera->currentState?static_cast<int>(camera->currentState->id):-1,
            controls&&controls->IsMovementControlsEnabled());
}
Vec3 velocity(RE::bhkCharacterController* controller) {
    RE::hkVector4 vector;
    controller->GetLinearVelocityImpl(vector);
    return {vector.quad.m128_f32[0], vector.quad.m128_f32[1], vector.quad.m128_f32[2]};
}
bool physicalSupported(RE::bhkCharacterController* controller) {
    return controller&&controller->surfaceInfo.supportedState == RE::hkpSurfaceInfo::SupportedState::kSupported
        && controller->surfaceInfo.surfaceNormal.quad.m128_f32[2] > 0.45f;
}
bool supported(RE::bhkCharacterController* controller) {
    const bool raw=physicalSupported(controller);
    return controller&&controller==flightController&&flight.flying()?controllerSupport.supported(raw):raw;
}
// One vertical ray, the same LOS pick NPC flight uses, measures the floor
// under the feet for the Normal ground cycle. Infinity when nothing is hit.
float groundDistanceBelow(RE::bhkCharacterController* controller,const RE::NiPoint3& feet) {
    constexpr float range=4.0f; // Havok units, beyond the largest GroundBeatDistance.
    const auto world=controller?controller->GetHavokWorld():nullptr;
    if(!world)return INFINITY;
    const float scale=RE::bhkWorld::GetWorldScale();
    constexpr float startAbove=0.05f; // Start inside the capsule, not under a floor the feet rest on.
    const float x=feet.x*scale,y=feet.y*scale,z=feet.z*scale+startAbove;
    RE::bhkPickData pick{};pick.rayInput.from=RE::hkVector4(x,y,z,0);pick.rayInput.to=RE::hkVector4(x,y,z-range,0);
    pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kLOS);pick.rayOutput.Reset();
    {RE::BSReadLockGuard lock(world->worldLock);world->PickObject(pick);}
    if(!pick.rayOutput.HasHit()||!std::isfinite(pick.rayOutput.hitFraction))return INFINITY;
    if(pick.rayOutput.normal.quad.m128_f32[2]<=0.45f)return INFINITY; // A wall is not a floor.
    return rayFloorDistance(range,startAbove,pick.rayOutput.hitFraction);
}
bool presentationSupported(RE::bhkCharacterController* controller) {
    if(!controller)return true;
    const bool ground=supported(controller);
    return ready&&loaded&&controller==flightController?flight.presentationSupported(ground,config.tuning):ground;
}
bool muteAirFootEvent(const RE::BSAnimationGraphEvent* event){
    if(!ready||!loaded||!config.muteFlightFootsteps||!event||!event->tag.c_str())return false;
    const auto player=RE::PlayerCharacter::GetSingleton();
    if(!player||event->holder!=player||!actorGraphSafe(player))return false;
    const auto controller=player->GetCharController();
    if(!controller||presentationSupported(controller)||(!managedAirAnimation&&!player->IsInMidair()))return false;
    const std::string_view tag=event->tag.c_str();
    const std::string_view payload=event->payload.c_str()?event->payload.c_str():"";
    const auto sound=directSoundName(tag,payload);
    if(!tag.starts_with("Foot")&&sound.empty())return false;
    return airborneFootAudio(true,true,true,tag,payload,registeredFootContact(tag),
        !sound.empty()&&!sound.starts_with("FST")&&registeredFootSound(sound));
}
bool muteNativeWingEvent(const RE::BSAnimationGraphEvent* event){
    if(!ready||!loaded||!flight.active()||!event||!event->tag.c_str())return false;
    const auto p=RE::PlayerCharacter::GetSingleton();if(event->holder!=p||!usesVampireLordBehavior(p))return false;
    const auto payload=event->payload.c_str()?event->payload.c_str():"";
    return directSoundName(event->tag.c_str(),payload)=="NPCVampireLordWing";
}
struct AirborneExitEvents : RE::BSTEventSink<RE::BSAnimationGraphEvent> {
    AirborneExit window;
    std::mutex mutex;
    std::atomic_uint samples{};
    float registrationWait{};
    void reset(){std::lock_guard lock(mutex);window.reset();registrationWait=0;}
    void registerGraphs(RE::PlayerCharacter* player){
        RE::BSTSmartPointer<RE::BSAnimationGraphManager> manager;
        if(!player||!player->GetAnimationGraphManager(manager)||!manager)return;
        RE::BSSpinLockGuard lock(manager->GetRuntimeData().updateLock);
        // Source filtering also prevents footstep particles and mod listeners.
        for(const auto& graph:manager->graphs)if(graph&&graph->holder==player)
            graph->GetEventSource<RE::BSAnimationGraphEvent>()->PrependEventSink(this);
    }
    void begin(RE::PlayerCharacter* player,bool fullFlight){
        const auto controller=actorGraphSafe(player)?player->GetCharController():nullptr;
        {
            std::lock_guard lock(mutex);
            window.begin(fullFlight,controller&&controller==flightController,
                !controller||supported(controller),reinterpret_cast<std::uintptr_t>(controller));
        }
        if(!fullFlight||!controller||supported(controller))return;
        // Filter at each player's graph source, before native and mod subscribers.
        // A player-only consumer filter cannot prevent footstep particle listeners.
        registerGraphs(player);
    }
    void update(RE::PlayerCharacter* player,float dt){
        const auto controller=actorGraphSafe(player)?player->GetCharController():nullptr;
        {
            std::lock_guard lock(mutex);
            window.update(dt,controller!=nullptr,!controller||supported(controller),reinterpret_cast<std::uintptr_t>(controller));
        }
        // Refresh after graph replacement or an external mod's new subscriber.
        // Ordinary grounded players pass the filter. Retained full flight still
        // owns its cosmetic events even when the real proxy touches a floor.
        registrationWait=std::max(0.0f,registrationWait-(std::isfinite(dt)?std::max(0.0f,dt):0.0f));
        if(ready&&loaded&&(config.muteFlightFootsteps||(flight.active()&&usesVampireLordBehavior(player)))&&controller&&!presentationSupported(controller)
            &&(managedAirAnimation||player->IsInMidair())&&registrationWait<=0){
            registerGraphs(player);registrationWait=0.25f;
        }
    }
    RE::BSEventNotifyControl ProcessEvent(const RE::BSAnimationGraphEvent* event,
        RE::BSTEventSource<RE::BSAnimationGraphEvent>*)override{
        if(!ready||!loaded||!event||!event->tag.c_str())return RE::BSEventNotifyControl::kContinue;
        const auto player=RE::PlayerCharacter::GetSingleton();
        const bool ours=player&&event->holder==player;
        const auto controller=ours&&actorGraphSafe(player)?player->GetCharController():nullptr;
        bool block=muteAirFootEvent(event)||muteNativeWingEvent(event),observe=false;
        {
            std::lock_guard lock(mutex);
            block=block||window.suppress(ours,controller!=nullptr,!controller||supported(controller),
                reinterpret_cast<std::uintptr_t>(controller),event->tag.c_str());
            const std::string_view tag=event->tag.c_str();
            observe=ours&&window.owns(controller!=nullptr,!controller||supported(controller),
                reinterpret_cast<std::uintptr_t>(controller))&&(tag.starts_with("Foot")||tag.starts_with("JumpLand"));
        }
        if(observe&&samples.fetch_add(1)<24)SKSE::log::debug("Airborne exit graph event: {} suppressed={} supported=false",event->tag.c_str(),block);
        else if(block&&samples.fetch_add(1)<48)SKSE::log::debug("Suppressed airborne foot audio: tag={} payload={}",event->tag.c_str(),event->payload.c_str()?event->payload.c_str():"");
        if(!block)return RE::BSEventNotifyControl::kContinue;
        return RE::BSEventNotifyControl::kStop;
    }
} airborneExitEvents;
void clearFall(RE::bhkCharacterController* controller) {
    RE::hkVector4 position;
    controller->GetPositionImpl(position, false);
    controller->fallTime = 0;
    // Controller position is in Havok units; fallStartHeight is in Skyrim units.
    controller->fallStartHeight = fallHeightInGameUnits(position.quad.m128_f32[2], RE::bhkWorld::GetWorldScaleInverse());
}
bool publish(RE::PlayerCharacter* player, bool flying) {
    updateFlightBreath(player,flying&&!usesVampireLordBehavior(player)&&player->GetCharController()&&!presentationSupported(player->GetCharController()));
    const bool written = player->SetGraphVariableBool("Wingflight_IsFlying", flying);
    const bool poses = flying && !usesVampireLordBehavior(player) && (config.poseWhenArmed || !player->AsActorState()->IsWeaponDrawn());
    player->SetGraphVariableBool("Wingflight_UsePose", poses&&player->AsActorState()->IsWeaponDrawn());
    player->SetGraphVariableBool("Wingflight_ForwardPose", poses && bodyMotion.forward());
    player->SetGraphVariableInt("Wingflight_BodyPose",bodyMotion.pose());
    player->SetGraphVariableBool("Wingflight_BodyPoses", poses && config.bodyTiming.enabled);
    return written;
}
void pay(RE::Actor* player, float cost) {
    if (cost > 0) { player->AsActorValueOwner()->ModActorValue(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kStamina, -cost); }
}
void finish(RE::PlayerCharacter* player, WingMatch match, const char* reason, bool freeFall=false, bool endedFullFlight=false) {
    clearManeuvers();
    // tick may already have reset flight (manual exit, landing or exhaustion).
    // Each exit owns fresh debounce/retry state, even on the same wing ART.
    if(flight.flying()||endedFullFlight){wings.resetGroundRecovery();flightExitWings.begin();}
    flightFootIK.release();
    jumpWingPreview.reset();jumpPreviewOwned=false;jumpPreviewEffect=nullptr;
    flightCollision.reset();
    if (flight.active() || !lastProfile.empty()) {
        SKSE::log::debug("Flight ended: {}", reason);
    }
    // Register the cosmetic guard before publishing the pose change or JumpFall.
    // Keep native gravity, falling state messages and damage completely native.
    airborneExitEvents.begin(player,freeFall&&managedAirAnimation);
    // Release ownership before invoking any graph callbacks. Never notify a dying
    // model or write into a ragdoll controller as part of flight cleanup.
    nativeBatTravel.reset();nativeTravelWasPaused=false;pauseVampireWingOverlay(false);
    nativeBatVelocitySamples=0;
    flightFacing.release();bodyMotion.reset();flightBankTurn=0;
    ownedGravity.release();
    flight.reset();controllerSupport.reset(); lastEvent.clear(); lastProfile.clear(); flightRace = 0; flightLordBody=false;visualActorRoot=nullptr;
    setGlideClipGuard(nullptr,false);
    managedAirAnimation = false; wings.clearVisual(actorGraphSafe(player)); bodyRetry = 0;
    if(actorGraphSafe(player))updateFlightBreath(player,false);
    wingMotion.reset(); wingRetry = ceilingTimer = visualMissing = graphMissing = 0; flightController = nullptr; visualEffect = nullptr;
    if (actorGraphSafe(player)) {
        if (!match.profile) { match = wings.find(player); }
        if(const auto controller=player->GetCharController();controller&&physicalSupported(controller)&&!player->AsActorState()->IsSwimming())landHeldWings(0);
        else {
            // Register the closed wing-only gate BEFORE JumpFall is relayed by
            // the actor. Keep native body falling/gravity, but do not let AWU
            // reopen its flutter loop without a fresh held-Jump intent.
            updateHeldWings(match,0,false,true,false,false,false,config.glideHoldSeconds,
                config.controlJumpWingAnimations);
        }
        if (match.profile) {
            wings.setBlend(match,0,0);
            wings.send(match, freeFall?match.profile->fall:match.profile->land);
        }
        publish(player, false);
        if (freeFall) { player->NotifyAnimationGraph(RE::BSFixedString("JumpFall")); }
    } else { resetGraphs = true;resetHeldWings(); }
}

bool yieldToFreeClimb(RE::PlayerCharacter* player,float dt){
    if(!ready||!loaded||!freeClimbState)return false;
    const bool attached=freeClimbAttached();
    if(!attached&&!freeClimbOwnsPlayer)return false;
    auto* controller=actorGraphSafe(player)?player->GetCharController():nullptr;
    if(!attached){
        // FreeClimb restores the gravity it sampled when it attached. If it
        // inherited Wingflight's zero, restore the pre-flight value after release.
        const bool restore=gravityBeforeFreeClimb&&controller&&controller==freeClimbController.get()&&controller->gravity==0.0f;
        if(restore)controller->gravity=*gravityBeforeFreeClimb;
        SKSE::log::info("FreeClimb released player: gravity restored={} value={}",restore,controller?controller->gravity:0.0f);
        gravityBeforeFreeClimb.reset();freeClimbController.reset();freeClimbOwnsPlayer=false;
        discardExternalFlightInput();
        return false;
    }
    if(!freeClimbOwnsPlayer){
        freeClimbOwnsPlayer=true;
        if(controller&&ownedGravity.controller.get()==controller){
            gravityBeforeFreeClimb=ownedGravity.lease.transfer(controller->gravity);
            ownedGravity.controller.reset();
        }
        SKSE::log::info("FreeClimb took player control: flight={} deferred gravity={}",flight.active(),gravityBeforeFreeClimb.has_value());
        finish(player,{},"FreeClimb wall traversal");
        prepareLowerBody(player,false,dt);
        prepareArmedSprintIdle(player,false,false);
        prepareFlightPose(player,false);
        sceneFlightPending=false;resumeMode=-1;resumeWait=0;
        discardExternalFlightInput();clearInput();
    }
    if(controller&&gravityBeforeFreeClimb)freeClimbController.reset(controller);
    // Flight simulation yields, but the wing driver's cosmetic release must
    // keep ticking or the last sampled wingbeat stays frozen against the wall.
    if(std::isfinite(dt)&&dt>0&&!worldPaused())wings.advanceVisual(std::min(dt,0.1f));
    return true;
}

float cameraYaw(RE::PlayerCharacter* player) {
    const auto camera = RE::PlayerCamera::GetSingleton();
    if (!camera || !camera->currentState) { return player->GetAngleZ(); }
    if (camera->IsInThirdPerson()) {
        const auto state=static_cast<RE::ThirdPersonState*>(camera->currentState.get());
        const float heading=player->GetAngleZ()+state->freeRotation.x;
        if(std::isfinite(heading))return heading;
    }
    RE::NiQuaternion q;
    camera->currentState->GetRotation(q);
    const float yaw = -std::atan2(2.0f * (q.w * q.z + q.x * q.y), 1.0f - 2.0f * (q.y * q.y + q.z * q.z));
    return std::isfinite(yaw) ? yaw : player->GetAngleZ();
}
const char* modeName(Mode mode) {
    switch (mode) {
    case Mode::flap: return "Wingflight: manual flight";
    case Mode::free: return "Wingflight: free flight";
    default: return "Wingflight: manual flight";
    }
}
FlightStart start(RE::PlayerCharacter* player, WingMatch match, bool restoring,bool glideOnly=false) {
    // Recheck at entry: a provider may activate after input collection.
    if(freeClimbAttached()||currentExternalFlight(player)!=ExternalFlightOwner::none){discardExternalFlightInput();return FlightStart::blocked;}
    if(!flightLoadAllowed(config.tuning,player->IsOverEncumbered())){
        if(!glideOnly)SKSE::log::debug("Flight blocked: player is overencumbered");
        return FlightStart::blocked;
    }
    flightCollision.reset();
    if(!wings.prepareVisual(match).found){
        if(!restoring)SKSE::log::error("Flight blocked: original wing resources could not be bound by the runtime driver; disable older Wingflight resource patches");
        return FlightStart::waitingForAssets;
    }
    bool graphValue{};
    if (!player->GetGraphVariableBool("Wingflight_IsFlying", graphValue)) {
        if(!restoring)SKSE::log::error("Flight blocked: BDI graph variable missing");
        return FlightStart::waitingForAssets;
    }
    const auto controller = player->GetCharController();
    if (!restoring && !glideOnly && !match.profile->continuousFlight && player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kStamina) < config.tuning.flapCost) { return FlightStart::blocked; }
    const auto initialVelocity = velocity(controller);
    if (!std::isfinite(initialVelocity.x) || !std::isfinite(initialVelocity.y) || !std::isfinite(initialVelocity.z)) {
        SKSE::log::error("Flight blocked: invalid controller velocity x={} y={} z={} controller={:X}",
            initialVelocity.x,initialVelocity.y,initialVelocity.z,reinterpret_cast<std::uintptr_t>(controller)); return FlightStart::blocked;
    }
    airborneExitEvents.reset();
    bodyMotion.reset();jumpBoost.reset();flightBankTurn=0;
    ownedGravity.release();
    flightExitWings.reset();wings.resetGroundRecovery();
    clearManeuvers();
    if(glideOnly)flight.beginGlide(initialVelocity,config.tuning);else flight.begin(initialVelocity, !restoring, config.tuning);
    // Keep the preview's displayed wing weights in the runtime driver. Its
    // entry blend will continue from them, rather than going back to folded.
    jumpWingPreview.reset();jumpPreviewOwned=false;jumpPreviewEffect=nullptr;
    updateAWUCompatibility(player,true);
    if(!glideOnly)flight.restoreMode(restoring?savedMode(resumeMode):preferredFlightMode);
    flight.setContinuousFlight(!glideOnly&&match.profile->continuousFlight);
    wings.prepareContinuousAnimation(match,true,false,config.bodyTiming.forwardGlideSpeed);
    if (const auto race = player->GetRace()) { flightRace = race->GetFormID(); }
    flightLordBody=usesVampireLordBehavior(player);visualActorRoot=player->Get3D(false);
    lastCell = player->GetParentCell(); lastPosition = player->GetPosition();
    lastWorld = player->GetWorldspace(); lastInterior = lastCell && lastCell->IsInteriorCell();
    wingMotion.reset();
    if(!glideOnly&&!match.profile->continuousFlight&&(!restoring||!flight.manualAirborne()))
        wingMotion.pulse(!restoring,false,config.tuning.flapCost);
    wingBlend.reset(glideOnly?0.0f:1.0f);fastBlend.reset(0);wingEntry.reset();sprintRhythm.reset();sprintStyleBlend.reset(0);
    blendTarget=true; blendTrace=0.8f; blendSample=0; blendMissingReported=false;
    wingRetry = ceilingTimer = visualMissing = graphMissing = 0; flightController = controller; visualEffect = match.effect;
    controllerSupport.reset(physicalSupported(controller));
    lastEvent.clear(); lastProfile = match.profile->id;
    managedAirAnimation = !glideOnly;
    wings.prepareVisual(match);
    wings.setFlapRate(0.01f);
    wings.setBlend(match,1.0f,0.0f);
    // Set OAR conditions before entering its idle/locomotion slots. Ending the
    // jump state skips the landing clip; it does not claim physical ground.
    // Outside-flight hold-glide controls only the wings and descent speed.
    // Full flight, including its own glide, retains the managed body poses.
    publish(player, flight.flying());
    flightFootIK.update(player,flight.flying());
    // JumpLandEnd can activate locomotion immediately during takeoff. Register
    // the owned character before that activation, including a sprint from ground.
    prepareArmedSprintIdle(player,!glideOnly&&!usesVampireLordBehavior(player),config.armedFlightIdle);
    prepareFlightPose(player,!glideOnly&&config.bodyTiming.enabled&&!usesVampireLordBehavior(player));
    // Enter the isolated wing state before the body exit can relay ground events.
    if (wings.send(match, match.profile->takeoff)) { lastEvent = match.profile->takeoff; }
    const char* bodyEvent=usesVampireLordBehavior(player)?"JumpStandingEnd":"JumpLandEnd";
    const bool bodyAccepted = !glideOnly && player->NotifyAnimationGraph(RE::BSFixedString(bodyEvent));
    // Ordinary jumps preserve sneak for landing. Once full humanoid flight has
    // actually started, request the same native ActionSneak used by Sneak input.
    // The native action synchronizes actor state and behavior variables. Never
    // clear the sneak bit or force SneakStop; request once, with no frame retry.
    if(!glideOnly&&!usesVampireLordBehavior(player)&&player->AsActorState()->IsSneaking()){
        const bool accepted=RE::SourceActionMap::DoAction(player,RE::DEFAULT_OBJECT::kActionSneak);
        // ActionSneak updates actor/animation state, but entry from an airborne
        // state can leave the HUD's cached stealth mode visible. Use the native
        // HUD message once, only after the actor has actually left sneak.
        bool hudQueued{};
        if(accepted&&!player->AsActorState()->IsSneaking()){
            const auto queue=RE::UIMessageQueue::GetSingleton();
            const auto strings=RE::InterfaceStrings::GetSingleton();
            if(queue&&strings)if(auto data=static_cast<RE::HUDData*>(queue->CreateUIMessageData(strings->hudData))){
                data->type=RE::HUD_MESSAGE_TYPE::kCrosshairSneak;
                data->show=false;
                data->discovery=RE::MARKER_TYPE::kNone; // Native message uses this slot for detection level.
                queue->AddMessage(RE::HUDMenu::MENU_NAME,RE::UI_MESSAGE_TYPE::kUpdate,data);
                hudQueued=true;
            }
            if(!hudQueued)SKSE::log::warn("Flight entry unsneak HUD message unavailable; native sneak state retained");
        }
        bool graphSneaking{};const bool graphRead=player->GetGraphVariableBool("IsSneaking",graphSneaking);
        SKSE::log::debug("Flight entry native unsneak: actionAccepted={} actorSneaking={} graphReadable={} graphSneaking={} hudHideQueued={}; one request, native state ownership",accepted,player->AsActorState()->IsSneaking(),graphRead,graphSneaking,hudQueued);
        if(!accepted)SKSE::log::warn("Flight entry native ActionSneak was rejected; no forced sneak-state writes or repeated requests");
    }
    bodyRetry = 0.25f;
    SKSE::log::debug("Flight body handoff {} accepted={} armedPoses={}",bodyEvent, bodyAccepted, config.poseWhenArmed&&!usesVampireLordBehavior(player));
    wingRetry = 0.20f; // Private graph blends into the raised-wing pose first.
    SKSE::log::debug("Flight started adapter={} restored={} glideOnly={} runtime={} body={} wingBackend={} continuousFlight={}", lastProfile, restoring,glideOnly,runtimeName(),usesVampireLordBehavior(player)?"VampireLord":"Character",match.profile->animationless?"logical invisible":match.profile->continuousFlight?"provider loop":match.profile->nativeVampire?"skeletal":"effect ART",flight.continuousFlight());
    resumeMode=-1;
    return FlightStart::started;
}
// Returns true while native loading/transition code must retain control.
// Save loading uses resetSession and never enters through this live-flight path.
bool sceneFlightHandoff(RE::PlayerCharacter* player,float delta){
    if(!flight.flying()){sceneFlightPending=false;sceneLoadRequested=false;sceneFlightWait=0;return false;}
    const auto cell=player->GetParentCell();
    const bool changed=cell&&lastCell&&(lastWorld!=player->GetWorldspace()
        ||(cell!=lastCell&&(lastInterior||cell->IsInteriorCell())));
    const bool providerBusy=worldTransitionInProgress&&worldTransitionInProgress->value>0;
    const bool requested=sceneLoadRequested.exchange(false);
    if((requested||changed||providerBusy)&&!sceneFlightPending){
        sceneFlightPending=true;sceneFlightWait=0;flightCollision.reset();clearInput();clearManeuvers();
        SKSE::log::debug("Flight scene handoff pending: loading={} worldChanged={} providerBusy={}",requested,changed,providerBusy);
    }
    if(!sceneFlightPending)return false;
    if(sceneLoading.load()||worldPaused())return true;
    if(std::isfinite(delta)&&delta>0)sceneFlightWait+=std::min(delta,.1f);
    if(sceneFlightWait>15.f){
        sceneFlightPending=false;finish(player,{},"scene handoff timed out");return false;
    }
    if(providerBusy||!actorGraphSafe(player)||!cell||!player->GetCharController())return true;
    if(!usable(player)||(flightRace&&player->GetRace()&&flightRace!=player->GetRace()->GetFormID())
        ||currentExternalFlight(player)!=ExternalFlightOwner::none){
        sceneFlightPending=false;finish(player,{},"scene destination no longer eligible");return false;
    }
    if(!controlsAvailable())return true;
    const auto controller=player->GetCharController();
    // Check actual nearby geometry; a newly constructed proxy may still carry
    // its default Supported flag even at the airborne destination.
    const auto floor=groundDistanceBelow(controller,player->GetPosition());
    if(physicalSupported(controller)&&std::isfinite(floor)&&floor<=.08f){
        sceneFlightPending=false;finish(player,{},"scene destination grounded");return false;
    }
    auto match=wings.find(player,true);bool graph{};
    if(!match.profile||!player->GetGraphVariableBool("Wingflight_IsFlying",graph))return true;
    // Drop old model references before binding the destination. Preserve only
    // the live flight's mode, never its old hover coordinates or velocity.
    wings.clearVisual(false);resetWingModelCache();
    if(!wings.prepareVisual(match).found)return true;
    const float height=player->GetPosition().z/RE::bhkWorld::GetWorldScaleInverse();
    if(!flight.resumeAfterNativeTravel(height))return true;
    ownedGravity.release();flightController=controller;ownedGravity.apply(controller);
    controllerSupport.reset(false);controllerSupport.replaced();
    clearFall(controller);controller->SetLinearVelocityImpl(RE::hkVector4(0,0,0,0));
    lastCell=cell;lastWorld=player->GetWorldspace();lastPosition=player->GetPosition();lastInterior=cell->IsInteriorCell();
    visualActorRoot=nullptr;lastProfile.clear();visualEffect=nullptr;
    flightCollision.reset();wingMotion.reset();wingEntry.reset();ceilingTimer=0;bodyRetry=.25f;
    publish(player,true);clearInput();sceneFlightPending=false;sceneFlightWait=0;
    SKSE::log::debug("Flight scene handoff resumed at destination: mode={} Z={:.2f}",static_cast<int>(flight.mode()),player->GetPosition().z);
    return false;
}
void update(RE::PlayerCharacter* player, float delta) {
    if (!ready || !loaded || !player) { return; }
    if(sceneFlightHandoff(player,0))return;
    if (!actorGraphSafe(player)) {
        jumpWingPreview.reset();jumpPreviewOwned=false;jumpPreviewEffect=nullptr;
        if (flight.active()) { finish(player, {}, (unsafeActorReason(player)+"; no controller/graph writes").c_str()); }
        else wings.clearVisual();
        clearInput(); return;
    }
    const auto external=currentExternalFlight(player);
    static auto lastExternal=ExternalFlightOwner::none;
    if(external!=lastExternal){
        SKSE::log::debug("External flight input owner: {}; Wingflight new takeoff/glide requests yield while active",externalFlightName(external));
        lastExternal=external;
    }
    if(!flight.active()&&external!=ExternalFlightOwner::none){
        discardExternalFlightInput();resumeMode=-1;resumeWait=0;
        // Clear only our saved graph flags; do not send wing/body landing events.
        if(resetGraphs){publish(player,false);resetGraphs=false;}
        jumpWingPreview.reset();
        if(jumpPreviewOwned){wings.clearVisual(false);jumpPreviewOwned=false;jumpPreviewEffect=nullptr;}
        // Finish only our queued visual release, without body events or velocity writes.
        if(!menuOpen()&&std::isfinite(delta)&&delta>0)wings.advanceVisual(std::min(delta,.1f));
        return;
    }
    refreshVampireContext(player);
    updateAWUCompatibility(player,config.glideEnabled || flight.active());
    if(player->AsActorState()->IsWeaponDrawn() && !player->AsActorState()->IsSwimming())
        awuAnimationEvent(player,RE::BSFixedString("TailCombatIdle"));
    if (resetGraphs && player->Is3DLoaded()) {
        bool value{};
        const bool hasFlight = player->GetGraphVariableBool("Wingflight_IsFlying", value);
        const bool hasPose = player->GetGraphVariableBool("Wingflight_UsePose", value);
        SKSE::log::info("Initial BDI graph check: IsFlying={} UsePose={}", hasFlight, hasPose);
        // Release a private art state left in a loaded save or an unsafe exit.
        // Fresh ownership is checked; no pointer from the old session is used.
        const auto resetMatch=wings.find(player);
        if (resetMatch.profile) { wings.setBlend(resetMatch,0,0); wings.send(resetMatch, resetMatch.profile->land); }
        publish(player, false); resetGraphs = false;
    }
    const bool wasActive = flight.active();
    auto match = wings.find(player,wasActive);
    // Inventory/camera-tween states may temporarily disable movement controls.
    // Suspend before applying the gameplay-control gate, preserving an airborne save.
    if (menuOpen()) {
        flight.clearGestures();
        flightCollision.reset();
        clearInput();
        // Preserve the camera handoff position hold, but not a visual freeze
        // when the world is still running.
        if(!worldPaused()&&std::isfinite(delta)&&delta>0)wings.advanceVisual(std::min(delta,.1f));
        if (wasActive && player->GetCharController() && match.profile && !player->IsDead()
            && !player->AsActorState()->IsSwimming() && !player->IsOnMount()
            && RE::UI::GetSingleton() && !RE::UI::GetSingleton()->GameIsPaused() && !nativeBatTravel.yielding()) {
            clearFall(player->GetCharController());
            player->GetCharController()->SetLinearVelocityImpl(RE::hkVector4(0, 0, 0, 0));
        }
        return;
    }
    const bool nativeTravel=wasActive&&usesVampireLordBehavior(player)&&nativeBatTravel.yielding();
    const bool safeTravelActor=nativeTravel&&!player->AsActorState()->IsSwimming()&&!player->IsOnMount()
        &&!player->AsActorState()->IsBleedingOut()&&player->AsActorState()->GetKnockState()==RE::KNOCK_STATE_ENUM::kNormal
        &&player->AsActorState()->GetSitSleepState()==RE::SIT_SLEEP_STATE::kNormal&&!player->IsInKillMove();
    if ((!usable(player)&&!safeTravelActor) || (wasActive && player->GetRace() && player->GetRace()->GetFormID() != flightRace)) {
        if(wasActive){
            const auto controls=RE::ControlMap::GetSingleton();const auto camera=RE::PlayerCamera::GetSingleton();
            diagnostic::report("flight.actor-eligibility-lost","finish flight",player,
                fmt::format("3D={} dead={} swim={} mount={} ragdoll={} bleedOut={} knock={} sitSleep={} movement={} camera={} race={:08X} expectedRace={:08X}",
                    player->Is3DLoaded(),player->IsDead(),player->AsActorState()->IsSwimming(),player->IsOnMount(),player->IsInRagdollState(),
                    player->AsActorState()->IsBleedingOut(),static_cast<unsigned>(player->AsActorState()->GetKnockState()),
                    static_cast<unsigned>(player->AsActorState()->GetSitSleepState()),controls&&controls->IsMovementControlsEnabled(),
                    camera&&camera->currentState?static_cast<int>(camera->currentState->id):-1,
                    player->GetRace()?player->GetRace()->GetFormID():0,flightRace));
        }
        if (wasActive) { finish(player, match, "actor unavailable, transformed, swimming, mounted, knocked down or seated"); }
        else if(jumpPreviewOwned){wings.clearVisual(true);jumpWingPreview.reset();jumpPreviewOwned=false;jumpPreviewEffect=nullptr;}
        // Being ineligible for flight must not pause its queued visual release.
        // The native swim/action graph keeps updating; fade our last pose out
        // instead of holding it over that graph until the actor leaves water.
        if(std::isfinite(delta)&&delta>0)wings.advanceVisual(std::min(delta,.1f));
        clearInput(); return;
    }
    static bool controlLockHeld{};
    const auto menuCamera=RE::PlayerCamera::GetSingleton();
    const bool unpausedMenuFlight=wasActive&&uiMenuOpen()&&!worldPaused()&&menuCamera;
    if(!controlsAvailable()&&!safeTravelActor&&!unpausedMenuFlight){
        // A scene, camera or animation mod owns the controls: hold position, as
        // menus do, instead of dropping the player out of the sky.
        if(wasActive){
            if(!controlLockHeld)SKSE::log::debug("Flight held in place: movement controls or camera temporarily unavailable");
            controlLockHeld=true;flightCollision.reset();
            const auto held=player->GetCharController();clearFall(held);held->SetLinearVelocityImpl(RE::hkVector4(0,0,0,0));
        }else if(jumpPreviewOwned){wings.clearVisual(true);jumpWingPreview.reset();jumpPreviewOwned=false;jumpPreviewEffect=nullptr;}
        // A suspended active flight stays paused. An already released preview
        // still needs clock ticks to finish yielding to the native animation.
        if(!flight.active()&&std::isfinite(delta)&&delta>0)wings.advanceVisual(std::min(delta,.1f));
        clearInput(); return;
    }
    if(controlLockHeld){controlLockHeld=false;if(wasActive)SKSE::log::debug("Flight resumed: controls and camera available");}
    const auto controller = player->GetCharController();
    if (wasActive && controller != flightController) adoptFlightController(controller);
    const auto cell = player->GetParentCell();
    const bool interiorTransition = lastCell != cell && (lastInterior || (cell && cell->IsInteriorCell()));
    if (wasActive && (interiorTransition || lastWorld != player->GetWorldspace()
        || player->GetPosition().GetDistance(lastPosition) > 4096.0f)) {
        finish(player, match, "cell transition or teleport"); clearInput(); return;
    }
    if (wasActive && !match.profile) { finish(player, {}, "wings removed or selected provider unavailable"); clearInput(); return; }
    if(wasActive&&flightLordBody!=usesVampireLordBehavior(player)){finish(player,{},"body graph changed during transformation");clearInput();return;}
    if (!std::isfinite(delta) || delta <= 0) {
        if(!std::isfinite(delta)||delta<0)diagnostic::report("player.delta-invalid","skip Wingflight update",player,{},delta);
        return; }
    const float dt = std::min(delta, 0.1f);
    if(nativeTravel){
        flightCollision.reset();
        if(!nativeTravelWasPaused)SKSE::log::debug("Native Vampire Lord bat travel: yielding velocity, controller state, facing and wing pose to the original skill");
        nativeTravelWasPaused=true;flightFacing.release();flightBankTurn=0;clearInput();
        lastCell=player->GetParentCell();lastPosition=player->GetPosition();lastWorld=player->GetWorldspace();
        lastInterior=lastCell&&lastCell->IsInteriorCell();
        return; // No simulation, lift/cost, wing clock, velocity or InAir writes.
    }
    if(nativeTravelWasPaused){
        flightCollision.reset();
        nativeTravelWasPaused=false;
        const auto height=player->GetPosition().z/RE::bhkWorld::GetWorldScaleInverse();
        if(!flight.resumeAfterNativeTravel(height)){finish(player,match,"invalid bat-travel destination");return;}
        wingMotion.reset();wingEntry.reset();ceilingTimer=0;bodyRetry=0.5f;
        SKSE::log::debug("Native Vampire Lord bat travel: resumed existing mode={} at actual destination Z={:.2f}",static_cast<int>(flight.mode()),player->GetPosition().z);
    }
    if(wasActive&&(lastProfile!=match.profile->id||visualEffect!=match.effect||visualActorRoot!=player->Get3D(false))){
        SKSE::log::debug("Flight wing provider rebind: previous={} next={} body={} backend={}; saved ordinary mode preference retained",lastProfile,match.profile->id,usesVampireLordBehavior(player)?"VampireLord":"Character",match.profile->animationless?"logical invisible":match.profile->continuousFlight?"provider loop":match.profile->nativeVampire?"skeletal":"effect ART");
        clearManeuvers();wings.clearVisual();lastEvent.clear();wingMotion.reset();flight.resetPropulsion();
        if(!flight.glideOnly()&&!match.profile->continuousFlight&&!flight.manualAirborne())wingMotion.pulse(false);
        wingBlend.reset();fastBlend.reset(0);wingEntry.reset();sprintRhythm.reset();sprintStyleBlend.reset(0);blendTarget=true;blendTrace=0.8f;blendSample=0;blendMissingReported=false;
        visualEffect=match.effect;lastProfile=match.profile->id;visualActorRoot=player->Get3D(false);wingRetry=0;
    }
    wings.advanceVisual(dt);
    const bool exitFold=flightExitWings.update(dt,flight.active(),supported(controller));
    if(!heldWingGateInstalled()||!heldWingsEligible(match.profile)||exitFold)
        wings.updateGroundRecovery(match,dt,supported(controller),flight.active());
    if(resumeMode>=0){
        resumeWait+=dt;
        resumeRetry=std::max(0.f,resumeRetry-dt);
        if(supported(controller)||!flightLoadAllowed(config.tuning,player->IsOverEncumbered()))resumeMode=-1;
        else if(match.profile&&resumeRetry<=0&&(player->IsInMidair()||
                controller->context.currentState==RE::hkpCharacterStateTypes::kInAir)){
            const auto attempt=start(player,match,true);
            if(attempt!=FlightStart::waitingForAssets)resumeMode=-1;
            else if(retrySavedFlight(attempt,resumeWait))resumeRetry=.1f;
        }
        if(resumeMode>=0&&resumeWait>=resumeWindow){
            resumeMode=-1;
            SKSE::log::warn("Saved flight not resumed: wing/controller/animation state unavailable");
        }
    }
    auto controls = consumeInput();
    setFlightPoseMovementInput(controls.forward!=0.f||controls.right!=0.f);
    const bool providerLoop=match.profile&&match.profile->continuousFlight;
    if(providerLoop){wingManeuvers.reset();sprintBrake={};bodyAction={};}
    if(flight.flying()&&flight.continuousFlight()!=providerLoop) {
        flight.setContinuousFlight(providerLoop);
        if(!providerLoop)flight.restoreMode(preferredFlightMode);
    }
    if(providerLoop&&flight.flying())controls.cycle=controls.flap=false;
    controls.yaw = unpausedMenuFlight&&menuCamera&&!menuCamera->IsInFirstPerson()&&!menuCamera->IsInThirdPerson()
        ?player->GetAngleZ():cameraYaw(player);
    const bool sprintHeld=controls.sprint;
    controls.sprint=flightSprintAllowed(player->AsActorState()->IsSprinting(),armedSprintForbidden(player));
    controls.pitch=player->GetAngleX();
    if(const auto cam=RE::PlayerCamera::GetSingleton();cam&&cam->IsInThirdPerson())
        controls.pitch+=static_cast<RE::ThirdPersonState*>(cam->currentState.get())->freeRotation.y;
    controls.pitch=std::clamp(controls.pitch,-sprint::pitchLimit,sprint::pitchLimit);
    // While holding a glide, physical support is authoritative. Body graph
    // transitions must not turn a held key into repeated exit/re-entry cycles.
    const bool airborne=(flight.glideOnly() || player->IsInMidair())&&!supported(controller);
    if(controls.land){resumeMode=-1;airInput.cancel(controls.up);}
    const auto action=airInput.update(dt,controls.up,controls.jumpPressed,controls.jumpReleased,controls.airPress,
        airborne,flight.flying(),config.glideHoldSeconds);
    controls.glideHeld=action.glide && config.glideEnabled;
    controls.takeoff=action.takeoff;
    if(groundJumpRequested.exchange(false)){
        jumpBoost.arm();if(config.controlJumpWingAnimations)jumpWingPreview.arm();
    }
    if(!flight.active()){
        auto native=velocity(controller);
        const float boosted=jumpBoost.sample(dt,match.profile!=nullptr,airborne,native.z,config.jumpHeightMultiplier);
        if(boosted!=native.z)controller->SetLinearVelocityImpl(RE::hkVector4(native.x,native.y,boosted,0));
    }
    if (!flight.active() && match.profile && controls.takeoff && airborne) {
        start(player, match, false);
        controls.flap = false; // Initial animation beat is already queued; no immediate lift.
    }
    if(config.glideEnabled&&!flight.active()&&match.profile&&action.glide&&!controls.land)start(player,match,false,true);
    if (!flight.active()) {
        const bool previewEligible=config.controlJumpWingAnimations&&!player->AsActorState()->IsSwimming()&&heldWingGateInstalled()&&heldWingsEligible(match.profile);
        if(jumpPreviewOwned&&(!previewEligible||jumpPreviewEffect!=match.effect)){
            wings.clearVisual(config.controlJumpWingAnimations);jumpPreviewOwned=false;jumpPreviewEffect=nullptr;jumpWingPreview.reset();
        }
        if(!previewEligible)jumpWingPreview.reset();
        const float preview=jumpWingPreview.update(dt,airborne,previewEligible,config.jumpWingOpenPercent,
            config.jumpWingOverOpenPercent,config.jumpWingOpenSeconds,config.jumpWingSettleSeconds);
        if(preview>0&&previewEligible){
            if(wings.setJumpPreview(match,preview,config.jumpWingFlutterPeriod,config.jumpWingFlutterAmplitude)){
                jumpPreviewOwned=true;jumpPreviewEffect=match.effect;
                if(jumpWingPreview.takeOpeningSound())wings.playJumpOpeningSound(match);
            }
        }else if(jumpPreviewOwned){wings.clearVisual(false);jumpPreviewOwned=false;jumpPreviewEffect=nullptr;}
        flightFacing.release();return;
    }
    const auto previousMode = flight.mode();
    const auto observedVelocity = velocity(controller);
    if(!std::isfinite(observedVelocity.x)||!std::isfinite(observedVelocity.y)||!std::isfinite(observedVelocity.z))
        diagnostic::report("flight.measured-velocity-nonfinite","retain existing simulation policy",controller,
            fmt::format("x={} y={} z={}",observedVelocity.x,observedVelocity.y,observedVelocity.z));
    const auto position = player->GetPosition();
    // Inspect last physics step before landing can release flight ownership.
    bool collided=false;
    if(flight.flying()&&!controls.land)collided=flightCollision.update(player,controller,delta,config.collision);
    else flightCollision.reset();
    if(collided){
        const bool collisionAirborne=actorGraphSafe(player)&&player->GetCharController()==controller&&!supported(controller);
        airInput.cancel(controls.up);
        finish(player,match,"damaging collision: release to native falling",collisionAirborne);
        clearInput();return; // Never reapply this frame's commanded flight velocity.
    }
    if(!actorGraphSafe(player)){finish(player,match,unsafeActorReason(player).c_str());clearInput();return;}
    if(player->GetCharController()!=controller){
        // Continue on the live controller next frame; never write this frame's
        // commands through a controller pointer that is no longer current.
        if(const auto live=player->GetCharController())adoptFlightController(live);
        else finish(player,match,unsafeActorReason(player).c_str());
        clearInput();return;
    }
    // A stopped upward controller beneath a ceiling should not store thrust indefinitely.
    if (flight.velocity().z > 0.5f && observedVelocity.z <= 0.05f && std::abs(position.z - lastPosition.z) < 0.01f) {
        ceilingTimer += dt;
        if (ceilingTimer > 0.2f) { flight.ceilingContact(); }
    } else { ceilingTimer = 0; }
    // Predict raising lead from the visible clip. Our shared simulated gravity
    // controls momentum; lift still requires real downstroke progress.
    const auto hoverPlayback=flight.flying()?wings.prepareVisual(match):WingPlayback{};
    const auto hoverTiming=config.hoverTiming.apply(match.profile->timing);
    const auto stuntCamera=RE::PlayerCamera::GetSingleton();
    const bool canStunt=flight.flying()&&!providerLoop&&match.profile->awuCompatibility&&hoverPlayback.steerable&&
        !supported(controller)&&!flightLordBody&&stuntCamera&&stuntCamera->IsInThirdPerson()&&
        !flightFacing.targetLocked()&&!armedSprintForbidden(player);
    if(canStunt&&controls.up){
        using namespace RE::literals;
        if("bInvertYValues:Controls"_pref.value_or(false)){
            controls.look.mouseUp*=-1;
            controls.look.stickUp*=-1;
        }
    }
    if(canStunt&&config.logSamples&&(controls.look.tap||(controls.up&&controls.pitch<-.64f&&
        !flight.stunts().active()&&(controls.look.mouseUp!=0||controls.look.stickUp!=0)))){
        SKSE::log::debug("Stunt look: tap={} yaw={:.3f} elevation={:.1f} mouseUp={:.1f} padUp={:.2f} spread={} moving={} sprint={}",
            controls.look.tap,controls.yaw,-controls.pitch/stunt::degree,controls.look.mouseUp,controls.look.stickUp,
            flight.manualGlide(),controls.forward,controls.sprint);
    }
    const bool priorStunt=flight.stunts().active();
    const auto priorResult=flight.stunts().result();
    const bool stunting=flight.routeStunt(controls,canStunt,observedVelocity,dt,config.tuning);
    const bool nextFast=stunting||(controls.sprint&&std::hypot(controls.right,controls.forward)>0.05f);
    const bool cancelAutomatic=!flight.flying()||nextFast||flight.groundWingIdle(config.tuning);
    auto flightTuning=config.tuning;
    if(providerLoop)flightTuning.continuousRiseSpeed=match.profile->continuousRiseSpeed;
    Observation observation{match.profile != nullptr, true, supported(controller), player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kStamina),
        position.z/RE::bhkWorld::GetWorldScaleInverse(),hoverPlayback.active?hoverPlayback.phase:-1.0f,
        hoverPlayback.flapWeight,match.profile->timing.downstrokeEnd,
        wingMotion.automaticLead(hoverTiming,hoverPlayback.phase),hoverTiming.downstrokeSeconds,wingMotion.pending()>0,
        wingMotion.reservedCost(true,cancelAutomatic),wingMotion.reservedCost(false,cancelAutomatic)};
    observation.overencumbered=!config.tuning.allowOverencumberedFlight&&player->IsOverEncumbered();
    observation.measuredVelocity=observedVelocity;
    observation.manualWingStroke=wingMotion.hasManualStroke();
    observation.wingQueueHasRoom=wingMotion.hasRoomForBeat();
    observation.wingDown=wingMotion.stroke()==WingMotion::Stroke::down;
    if(flight.normalGroundHover())observation.groundDistance=groundDistanceBelow(controller,position);
    const bool fullFlightBeforeTick=flight.flying();
    const float heading=player->GetAngleZ();
    brake::Frame brakeNow;
    bool fromClimb=false;
    const bool wasSprintGliding=flight.sprintGliding(),wasManualGlide=flight.manualGlide(),wasDiving=flight.descendDive();
    const bool steerableFlight=fullFlightBeforeTick && !observation.supported && !providerLoop &&
        match.profile->awuCompatibility && hoverPlayback.steerable;
    if(steerableFlight&&!stunting){
        observation.sprintFold=sprintRhythm.foldProgress()*sprintStyleBlend.value();
        const float sprintSpeed=flightTuning.speed*flightTuning.sprintSpeedMultiplier;
        // A glider can point across its incoming velocity during a pull.
        // Only a horizontal reversal should request the sprint brake.
        const bool pitchCommand=nextFast&&!flight.glideSteering()&&!controls.down;
        const float forward=controls.forward*(pitchCommand?std::cos(controls.pitch):1.f);
        const auto brakeInput=steering::bodyInput(controls.right,forward,controls.yaw,heading,
            observedVelocity.x,observedVelocity.y,sprintSpeed);
        const float intentUp=pitchCommand?-controls.forward*std::sin(controls.pitch)/std::max(1.f,std::hypot(controls.right,controls.forward)):0.f;
        const auto& ws=config.wingSteering;
        const bool wasBraking=sprintBrake.running();
        brakeNow=sprintBrake.update(ws.brakeSpeed,{ws.brakeImpulse,ws.settleImpulse,ws.brakeReboundSeconds,ws.brakeBodyDelay},ws.brakeLean,brakeInput,
            flight.highSpeed(),observedVelocity.x,observedVelocity.y,sprintSpeed,dt,
            hoverTiming.downstrokeSeconds,hoverTiming.upstrokeSeconds,match.profile->timing.downstrokeEnd,hoverPlayback.phase,
            observedVelocity.z,intentUp,heading);
        if(!wasBraking&&brakeNow.owns&&!nextFast&&flight.mode()==Mode::free){
            fromClimb=wingMotion.beginSprintBrake();
            observation.wingBusy=wingMotion.pending()>0;
            observation.wingDown=wingMotion.stroke()==WingMotion::Stroke::down;
        }
        if(config.logSamples&&(wasBraking!=sprintBrake.running()||brakeNow.sound))
            SKSE::log::debug("Sprint brake: running={} time={:.3f} speed={:.3f} path=({:.2f},{:.2f},{:.2f}) weight={:.2f} retarget={:.2f} beatSound={} velocityZ={:.3f}",
                sprintBrake.running(),brakeNow.time,brakeNow.speed,brakeNow.dirX,brakeNow.dirY,brakeNow.dirZ,brakeNow.weight,brakeNow.retarget,brakeNow.sound,observedVelocity.z);
    }else if(stunting)sprintBrake.stuntForward();
    else sprintBrake={};
    if(brakeNow.owns)flight.brakeTravel(brakeNow.dirX*brakeNow.speed,brakeNow.dirY*brakeNow.speed,brakeNow.dirZ*brakeNow.speed);
    else flight.releaseTravel();
    observation.wingbeatPropulsion=config.wingbeatPropulsion && steerableFlight && !brakeNow.owns;
    const bool wasDescending=flight.automaticDescent();
    const float incomingZ=flight.velocity().z;
    const auto result = flight.tick(dt, controls, observation, flightTuning);
    const auto actionPose=flight.stunts().pose(heading);
    if(config.logSamples&&(priorStunt!=stunting||priorResult!=flight.stunts().result()||(stunting&&sampleTimer>=.08f))){
        const auto v=flight.velocity();
        SKSE::log::debug("Flight stunt: clip={} progress={:.3f} weight={:.3f} pitch={:.1f} bank={:.1f} result={} speed={:.2f} vz={:.2f} gesture=({},{:.2f},{:.2f})",
            static_cast<int>(actionPose.clip),actionPose.phase,actionPose.weight,actionPose.pitch,actionPose.bank,
            static_cast<int>(flight.stunts().result()),std::hypot(v.x,v.y,v.z),v.z,controls.stuntInput.held,controls.stuntInput.side,controls.stuntInput.pull);
    }
    if(config.logSamples&&(wasSprintGliding!=flight.sprintGliding()||wasManualGlide!=flight.manualGlide()||wasDiving!=flight.descendDive())){
        const auto v=flight.velocity();
        SKSE::log::debug("Sprint glide: active={} pitch={:.1f} measured=({:.2f},{:.2f}) path=({:.2f},{:.2f}) beat={} height={:.2f} held={} descend={}",
            flight.sprintGliding(),-controls.pitch/sprint::degreesToRadians,std::hypot(observedVelocity.x,observedVelocity.y),observedVelocity.z,
            std::hypot(v.x,v.y),v.z,observation.manualWingStroke,observation.height,flight.manualGlide(),flight.descendDive());
    }
    if(config.logSamples&&wasDescending&&!controls.down&&flight.automaticHover()&&flight.mode()==Mode::free&&!flight.automaticDescent())
        SKSE::log::debug("Descent released: sink={:.3f} gravity={:.3f} beatRate={:.3f} height={:.3f}",
            -incomingZ,flightTuning.gravity,flight.releaseBeatRate(),observation.height);
    pay(player, result.cost);
    if (result.released) {
        airInput.cancel(controls.up);
        finish(player,match,"manual exit: native free fall and AWU falling wings",!supported(controller),fullFlightBeforeTick);
        return; // No velocity, fall-time or fall-height writes after releasing.
    }
    if (result.landed || result.aborted) { airInput.cancel(controls.up);finish(player, match,
        result.landed ? "ground contact" : observation.overencumbered ? "overencumbered" : "eligibility lost",
        false,fullFlightBeforeTick); return; }
    if (controls.cycle && previousMode != flight.mode() && flight.flying() && !flight.continuousFlight()) {
        preferredFlightMode=flight.mode();
        RE::SendHUDMessage::ShowHUDMessage(modeName(flight.mode()));
    }
    const float observedForward=observedVelocity.x*std::sin(heading)+observedVelocity.y*std::cos(heading);
    bool continuous = flight.automaticHover();
    const bool groundWingIdle=flight.groundWingIdle(config.tuning);
    // Climbing sprint flight repeats the large wingbeat like the native large-wing loop:
    // visual-only beats at the FreeFlight timing, no lift, cost or sprint bonus.
    const bool sprintFlight=flight.flying()&&flight.highSpeed()&&!providerLoop;
    const auto sprintPosture=sprintFlight?flight.sprintPosture():sprint::Posture::level;
    const bool nativeLargeSprint=!flight.sprintGliding()&&vampire::largeSprintLoop(largeWingSprint(match.profile),flight.flying(),flight.highSpeed());
    const bool nativeSprintLoop=nativeLargeSprint||sprintPosture==sprint::Posture::climb;
    const auto timing=(flight.automaticHover()||flight.normalGroundHover()||nativeSprintLoop)
        ?config.hoverTiming.apply(match.profile->timing):match.profile->timing;
    const float bodyTurn=pose::bankInput(std::remainder(controls.yaw-heading,6.2831853f),controls.right,
        usesDirectionalFlightBank());
    auto playback=fullFlightBeforeTick?hoverPlayback:wings.prepareVisual(match);
    if(!playback.found){
        flight.resetPropulsion();
        visualMissing+=dt;
        if(visualMissing>visualFailureGrace){finish(player,match,"selected wing animation resources unavailable");return;}
        return; // Keep flight momentum; retry the wing binding next frame.
    }
    visualMissing=0;
    wings.prepareContinuousAnimation(match,continuousWingVisualActive(flight.flying(),flight.glideOnly(),presentationSupported(controller)),
        flight.flying()&&flight.highSpeed(),config.bodyTiming.forwardGlideSpeed,dt);
    bodyMotion.update(dt,!player->AsActorState()->IsWeaponDrawn(),controls.forward,
        observedForward,config.tuning.speed,config.bodyTiming,flight.highSpeed());
    if(!providerLoop) {
    if(groundWingIdle)wingMotion.groundIdle();
    wingMotion.setDescentGlide(false);
    wingMotion.setHover(continuous||groundWingIdle);
    if(nativeSprintLoop)wingMotion.setHover(true);
    if (canParkFlap(playback.graphWeight,playback.flapWeight,playback.active,playback.gliding)
        && (result.flapped || playback.phase>0.001f) && wings.parkInvisibleFlap()) {
        // Re-sample instead of assuming an engine method took effect.
        playback=wings.prepareVisual(match);
    }
    if (canParkFlap(playback.graphGlideWeight,playback.glideWeight,playback.gliding,playback.active)
        && wings.parkInvisibleGlide()) {
        playback=wings.prepareVisual(match);
    }
    bool reusedEntryDownstroke=false;
    if (result.flapped) {
        if(result.highSpeedEntryFlap)reusedEntryDownstroke=wingMotion.highSpeedEntryPulse(playback.phase,playback.flapWeight,timing,config.tuning.flapCost);
        else wingMotion.pulse(true,flight.mode()==Mode::free&&!flight.highSpeed(),config.tuning.flapCost);
    }
    if(result.automaticFlapped){
        wingMotion.automaticPulse(config.tuning.autoFlapCost,flight.mode()==Mode::flap && flight.normalGroundHover(),result.raiseLimit);
        if(fromClimb)wingMotion.alignBrakeLift(playback.phase,brake_keys::brakeStart);
        if(config.logSamples)SKSE::log::debug("Automatic hover beat: baseZ={:.2f} heightZ={:.2f} nativeVz={:.3f} gravity={:.3f} impulseLimit={:.3f} cost={:.2f}",
            flight.hoverTarget()*RE::bhkWorld::GetWorldScaleInverse(),position.z,observedVelocity.z,config.tuning.gravity,config.tuning.autoFlapImpulse,config.tuning.autoFlapCost);
    }
    if (result.highSpeedEntryFlap) {
        SKSE::log::debug("High-speed entry Space-equivalent beat accepted: multiplier={:.3f} pendingStrokes={} reuseDownstroke={} phase={:.4f} raisedThreshold=0.70",flight.speedMultiplier(),wingMotion.pending(),reusedEntryDownstroke,playback.phase);
    }
    if(!flight.movementEnabled())wingMotion.cancelMovement();
    else if(result.movementBeat){
        wingMotion.movementPulse(config.tuning.autoFlapCost);
        if(config.logSamples)SKSE::log::debug("Movement beat: input=({:.2f},{:.2f}) phase={:.4f} redirect={} quick={} pending={}",
            controls.right,controls.forward,playback.phase,observation.wingBusy,wingMotion.movementStroke(),wingMotion.pending());
    }
    // A visual-only credit repeats the large stroke in native high-speed flight.
    // It supplies neither impulse nor stamina payment/extra speed. Space still
    // queues its normal physical/manual credit and sprint acceleration.
    const bool sprintStyled=sprintFlight&&match.profile->awuCompatibility&&playback.steerable;
    const bool styledClimb=sprintStyled&&!nativeLargeSprint&&sprintPosture==sprint::Posture::climb;
    wingMotion.sprintClimb(styledClimb,sprintStyled&&!nativeLargeSprint,
        playback.phase,playback.flapWeight,timing.downstrokeEnd);
    if((nativeSprintLoop||groundWingIdle)&&!styledClimb&&wingMotion.pending()==0)wingMotion.pulse(false);
    // Resetting a hidden sample clock must never block input or blend progress.
    wingMotion.update(dt, {playback.active, playback.gliding, playback.phase, playback.duration, flight.velocity().z,playback.flapWeight,playback.frequency,
            flight.automaticRecoverySeconds(timing.upstrokeSeconds,timing.downstrokeSeconds,config.tuning),flight.highSpeed(),flight.sprintGliding()?0.f:config.highSpeedFlapHoldSeconds,.5f,flight.releaseBeatRate(),flight.manualAirborne()},
        continuous||nativeSprintLoop||groundWingIdle, timing);
    const bool powerSound=!flight.manualAirborne()||wingMotion.hasManualStroke()||wingMotion.liftFraction()>0;
    const auto charge=wingMotion.charge();
    if(charge.due){
        const float stamina=player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kStamina);
        if(!std::isfinite(stamina))diagnostic::report("stamina.value-nonfinite","retain current downstroke payment rule",player,{},stamina,charge.cost);
        const bool paid=charge.cost<=0||(std::isfinite(stamina)&&stamina>=charge.cost);
        if(paid)pay(player,charge.cost);
        wingMotion.settleCharge(paid);
        if(config.logSamples && charge.fromRaisedRest)
            SKSE::log::debug("Manual rest to ground downstroke: phase={:.4f} weight={:.3f} paid={}",playback.phase,playback.flapWeight,paid);
        if(!paid&&charge.kind==WingMotion::Credit::automatic){
            flight.rejectAutomaticStroke(config.tuning);continuous=flight.automaticHover();wingMotion.setHover(continuous);
        }
        if(config.logSamples&&(charge.cost>0||!paid))SKSE::log::debug("Downstroke stamina: type={} phase={:.4f} cost={:.2f} paid={} staminaBefore={:.2f}",
            charge.kind==WingMotion::Credit::automatic?"automatic":"manual",playback.phase,charge.cost,paid,stamina);
    }
    flight.applyWingLift(wingMotion.liftFraction(),wingMotion.liftStartsStroke(),config.tuning);
    const float beforeAutomatic=flight.velocity().z;
    flight.applyAutomaticWingLift(wingMotion,timing,flightTuning);
    if(config.logSamples && (flight.movementEnabled()||brakeNow.owns) && wingMotion.automaticLiftStartsStroke())
        SKSE::log::debug("Automatic support begins: quick={} offset={:.3f} vz={:.3f} fraction={:.4f} appliedVz={:.4f}",
            wingMotion.movementStroke(),flight.hoverExcursion(),beforeAutomatic,wingMotion.automaticLiftFraction(),
            flight.velocity().z-beforeAutomatic);
    // Both axes use the same paid animation sample. Never count an input request as thrust.
    flight.applyWingPropulsion(wingMotion,flightTuning);
    if (!continuous && wingMotion.liftStartsStroke() && config.logSamples) {
        SKSE::log::debug("Wing lift begins: phase={:.4f} visible={:.4f} fraction={:.4f} velocityZ={:.3f}",
            playback.phase,playback.flapWeight,wingMotion.liftFraction(),flight.velocity().z);
    }
    wingEntry.update(dt,playback.active && playback.gliding && playback.spreadActive,std::min(match.profile->timing.expandSeconds,0.40f));
    const bool parkedGlide=!wingMotion.wantsFlap() && wingBlend.value()==0;
    const float flapPlaybackRate=wingMotion.rate()*(groundWingIdle?wingMotion.groundIdleRateMultiplier(config.tuning.groundWingIdleSpeedPercent)
        :(wingMotion.hasManualStroke()||wingMotion.movementStroke())?1.f:flight.descentBeatRate(config.tuning,timing.upstrokeSeconds,timing.downstrokeSeconds));
    wings.setFlapRate((parkedGlide || !wingEntry.complete())?0.01f:flapPlaybackRate);
    const bool wantsFlap=!flight.glideOnly()&&(continuous || nativeSprintLoop || groundWingIdle || wingMotion.wantsFlap());

    if (wantsFlap!=blendTarget) {
        blendTarget=wantsFlap; blendTrace=0.8f; blendSample=0;
        SKSE::log::debug("Wing blend target={} startWeight={:.4f}", wantsFlap?"flap":"glide",wingBlend.value());
    }
    // The two private Gamebryo generators remain active. Only their shared
    // percentage changes, including when Space reverses an unfinished blend.
    if (playback.active || playback.gliding) {
        const auto& adapter=match.profile->timing;
        const float configured=wantsFlap?adapter.toFlapSeconds*wingMotion.raiseRatio(adapter):adapter.toGlideSeconds;
        const float response=sprintStyled&&!nativeLargeSprint&&!wingMotion.hasManualStroke()
            ?sprintRhythm.powerResponse(configured,wantsFlap,styledClimb):configured;
        wingBlend.update(dt,wingMotion.flapBlendTarget(wantsFlap),response);
    }
    // Incoming graph percentages can lead the displayed Ni contribution.
    // Use real visibility to avoid consuming the open pose while obscured.
    wings.updateGlideRate(bodyMotion.glideSpeed(),config.bodyTiming.glideSpeed);
    fastBlend.update(dt,flight.highSpeed(),0.50f);
    // Level: small wingbeats; dive: the glide, folding by angle (AWU runtime wings only).
    const auto sprintWings=sprintRhythm.update(config.tuning.sprint,dt,sprintStyled,sprintPosture,flight.sprintElevation(),
        playback.glidePhase,match.profile->timing.glideEntryPhase,playback.glideWeight,playback.glideFrequency,flight.descendDive());
    sprintStyleBlend.update(dt,sprintStyled?1.f:0.f,0.50f);
    auto wingPose=actionPose;
    if(wingPose.clip==stunt::Clip::roll){
        // Roll from the existing dive fold back to the same underlying
        // fold. Skip the clip's spread preparations in a tucked dive.
        const float folded=stunt::smooth(sprintWings.fold/.75f);
        wingPose.phase=std::lerp(wingPose.phase,std::clamp(wingPose.phase,.405f,.605f),folded);
    }
    if(steerableFlight&&flight.flying()&&!flightLordBody){
        updateFlightEffects(player,wings,dt,flightTuning.speed*flightTuning.sprintSpeedMultiplier,
            observedVelocity.x,observedVelocity.y,observedVelocity.z,sprintWings.fold,
            sprintWings.gliding&&!brakeNow.ownsBody()?sprintWings.glide*(1-wingBlend.value())*(1-wingPose.weight):0.f,
            config.logSamples);
    }else{
        wings.updateAirflow(0,0,0,0,0);
        resetFlightEffects();
    }
    wings.setStuntWings(wingPose);
    wings.updateSprintStyle(std::min(sprintStyleBlend.value(),fastBlend.value()),sprintWings.fold,
        std::clamp(config.tuning.sprint.glideFlutterPercent,0.f,100.f)/100);
    // The climb loop shows the large wingbeat as authored, without the high-speed counter-pitch.
    wings.updatePowerPitch(config.powerStrokeWingPitch*fastBlend.value()*(1-sprintWings.climb));
    if(config.logSamples&&sprintStyled&&(sprintPosture!=loggedSprintPosture||sprintWings.gliding!=loggedSprintGlide)){
        loggedSprintPosture=sprintPosture;loggedSprintGlide=sprintWings.gliding;
        SKSE::log::debug("Sprint wings: posture={} elevation={:.1f} gliding={} glide={:.2f} fold={:.3f} diveBoost={:.3f} speedMultiplier={:.3f} fastPhase={:.3f} powerPhase={:.3f} weights={:.3f}/{:.3f}/{:.3f}",
            sprintPosture==sprint::Posture::openGlide?"open":sprintPosture==sprint::Posture::climb?"climb":sprintPosture==sprint::Posture::dive?"dive":"level",flight.sprintElevation(),
            sprintWings.gliding,sprintWings.glide,sprintWings.fold,flight.diveBoost(),flight.speedMultiplier(),playback.glidePhase,
            playback.phase,playback.flapWeight,playback.glideWeight,playback.spreadWeight);
    }
    travelInput={};
    if(match.profile->awuCompatibility&&!providerLoop&&playback.steerable){
        const float planarForward=controls.forward*(flight.highSpeed()&&!flight.sprintGliding()?std::cos(controls.pitch):1.f);
        const float speed=flightTuning.speed*flight.horizontalMultiplier(controls.sprint,flightTuning);
        const auto steeringInput=flight.flying()?steering::bodyInput(controls.right,planarForward,controls.yaw,heading,
            observedVelocity.x,observedVelocity.y,speed):steering::Input{};
        if(flight.movementEnabled()&&!brakeNow.ownsBody())
            travelInput={steeringInput.intent.right,steeringInput.intent.forward,flightTuning.speed};
        steering::ManeuverPose maneuver;
        if(flight.flying()){
            const float turn=controls.forward>.05f?std::clamp(std::remainder(controls.yaw-heading,6.2831853f)*3.f,-1.f,1.f):0.f;
            maneuver=wingManeuvers.updateFlight(config.wingSteering,steeringInput,turn,dt,playback.phase,
                playback.glidePhase,playback.flapWeight,playback.glideWeight,timing.downstrokeEnd,
                wingMotion.movementStroke() && flight.movementEnabled(),
                flight.descentSpread(wingMotion,flightTuning));
            // The sprint brake owns the body pose and the hover clip's render phase at the handoff.
            if(brakeNow.ownsBody())maneuver.body=brakeNow.body;
            if(brakeNow.powerPhase>=0)maneuver.powerPhaseOverride=brakeNow.powerPhase;
            else if(brakeNow.powerOffset!=0)maneuver.powerPhaseOffset=brakeNow.powerOffset;
        }else wingManeuvers.reset();
        bodyAction=maneuver.body;
        wings.steer(config.wingSteering,steeringInput,dt,timing.downstrokeEnd,maneuver);
    }else{wingManeuvers.reset();bodyAction={};}
    wings.updateBrakePose(brakeNow.showing()?brakeNow.time:-1.f,brakeNow.weight,brakeNow.retarget,brakeNow.basePhase);
    if(config.logSamples){
        if(sprintBrake.running()||brakeNow.weight>0)brakeTraceSeconds=1.5f;
        if(brakeTraceSeconds>0){
            brakeTraceSeconds-=dt;
            auto root=player->Get3D();
            const auto hub=bodyRelative(root,"NPC Hub01"),tip=bodyRelative(root,"NPC LFinger22"),arm=bodyRelative(root,"NPC LUpArm1");
            const float render=brakeNow.powerPhase>=0?brakeNow.powerPhase:playback.phase+brakeNow.powerOffset-std::floor(playback.phase+brakeNow.powerOffset);
            SKSE::log::debug("Brake handoff trace: t={:.3f} running={} speed={:.2f} cmdZ={:.2f} w={:.2f} bodyHold={:.2f} bodyHover={:.2f} bodyBrake={:.2f} clip={:.2f} render={:.3f} live={:.3f} offset={:.3f} hub=({:.1f},{:.1f},{:.1f}) arm=({:.1f},{:.1f},{:.1f}) tip=({:.1f},{:.1f},{:.1f}) tipStep={:.2f}",
                brakeNow.time,sprintBrake.running(),brakeNow.speed,flight.velocity().z,brakeNow.weight,brakeNow.body.hold,brakeNow.body.hover,brakeNow.body.brake,brakeNow.body.clip,render,playback.phase,brakeNow.powerOffset,
                hub.x,hub.y,hub.z,arm.x,arm.y,arm.z,tip.x,tip.y,tip.z,tip.GetDistance(brakeTraceTip));
            brakeTraceTip=tip;
        }
    }
    if(brakeNow.sound)wings.playBrakeBeat(match);
    wings.updatePowerSound(match,playback,powerSound,actionPose.weight>.38f||brakeNow.weight>.5f||(brakeNow.owns&&brakeNow.time<brake::entrySeconds));
    const bool blendWritten=wings.setBlend(match,wingBlend.value(),wingEntry.value(),fastBlend.value()*(1-sprintWings.glide));
    if (!blendWritten && !blendMissingReported) {
        SKSE::log::warn("Runtime wing command unavailable; inspect original provider/model binding");
        blendMissingReported=true;
    }
    if (config.logSamples && blendTrace>0) {
        blendTrace-=dt; blendSample-=dt;
        if (blendSample<=0) {
            blendSample=0.05f;
            SKSE::log::debug("Wing blend trace: modeFlap={:.4f} entry={:.4f} observedGraph={:.4f} NiFlap={:.4f} NiFast={:.4f} NiSpread={:.4f} otherWeight={:.4f} active={}/{} phase={:.3f} rate={:.3f} written={} sequences={}",
                wingBlend.value(),wingEntry.value(),playback.graphWeight,playback.flapWeight,playback.glideWeight,playback.spreadWeight,playback.otherWeight,
                playback.active,playback.gliding,playback.phase,playback.frequency,blendWritten,playback.activeSequence);
            SKSE::log::debug("Wing fast-flap phase={:.4f} configuredEntry={:.4f} rate={:.4f} hover={}",playback.glidePhase,match.profile->timing.glideEntryPhase,playback.glideFrequency,continuous);
            if(match.profile->nativeVampire)SKSE::log::debug("Native Vampire Lord animation: largeSprintLoop={} flutterPhase={:.3f} flutterRate={:.3f} flutterWeight={:.3f}",nativeLargeSprint,playback.spreadPhase,playback.spreadFrequency,playback.spreadWeight);
        }
    }
    const auto& event = continuous ? match.profile->hover : wingMotion.wantsFlap() ? match.profile->flap : match.profile->glide;
    const bool actuallyPlaying=wantsFlap?playback.active:playback.gliding;
    wingRetry = std::max(0.0f, wingRetry - dt);
    // Acceptance is not playback. Reassert a request if its real sequence never
    // activates or is displaced. Private wildcards cannot restart their own state.
    if ((event != lastEvent || !actuallyPlaying) && wingRetry <= 0) {
        if (wings.send(match, event)) { lastEvent = event; lastProfile = match.profile->id; }
        wingRetry = 0.25f;
    }
    } // Provider-owned loops retain native playback, sound and wing-root transforms.
    if (!publish(player, flight.flying())) {
        graphMissing+=dt;
        if(graphMissing>visualFailureGrace){
            diagnostic::report("flight.graph-write-failed","finish flight",player,"Wingflight_IsFlying");
            finish(player, match, "animation graph unavailable"); return; }
    } else graphMissing=0;
    bodyRetry = std::max(0.0f, bodyRetry - dt);
    bool inJump{};
    player->GetGraphVariableBool("bInJumpState", inJump);
    if (flight.flying() && inJump && bodyRetry <= 0 && !player->IsAttacking()) {
        const bool accepted = player->NotifyAnimationGraph(RE::BSFixedString(usesVampireLordBehavior(player)?"JumpStandingEnd":"JumpLandEnd"));
        SKSE::log::debug("Recovered native jump pose during flight: accepted={}", accepted);
        bodyRetry = 0.5f;
    }
    auto target = flight.velocity();
    if(flight.glideOnly()){
        target=flight.limitGlideVelocity(observedVelocity);
    }
    const bool armed=player->AsActorState()->IsWeaponDrawn();
    const float requestedForward=controls.forward*(flight.highSpeed()&&!flight.sprintGliding()?std::cos(controls.pitch):1.0f);
    const float requestedHorizontal=std::hypot(controls.right,requestedForward)*config.tuning.speed*
        flight.horizontalMultiplier(controls.sprint,config.tuning);
    const bool canFace=wantsFlightFacing(flight.flying(),armed,player->IsAttacking(),player->IsBlocking());
    const bool forwardFlight=canFace && controls.forward>0.05f && requestedHorizontal>0.1f;
    flightBankTurn=forwardFlight && (armed || bodyMotion.forward()) && !flightFacing.targetLocked()?bodyTurn:0;
    auto facing=flightFacingRequest(config.faceFlight && canFace,config.controlFlightFacing,forwardFlight,
        controls.right,controls.forward,requestedForward,controls.yaw);
    if(flight.stunts().ownsPath()||flight.stunts().brakeTurn()){
        flightBankTurn=0;
        if(config.faceFlight&&canFace)facing={FlightFacingMode::follow,flight.stunts().yaw()};
    }
    flightFacing.update(player,facing,dt,config.tuning.turnResponse);
    clearFall(controller);
    if(flight.flying())controller->context.currentState = RE::hkpCharacterStateTypes::kInAir;
    if(flight.flying())ownedGravity.apply(controller);else ownedGravity.release();
    controller->SetLinearVelocityImpl(RE::hkVector4(target.x, target.y, target.z, 0));
    if(flight.flying()&&config.collision.enabled&&config.collision.multiplier>0&&delta<=.1f)
        flightCollision.commit(controller,target.x,target.y,target.z);
    else flightCollision.reset();
    lastCell = player->GetParentCell(); lastPosition = position;
    lastWorld = player->GetWorldspace(); lastInterior = lastCell && lastCell->IsInteriorCell();
    sampleTimer += dt;
    if (config.logSamples && sampleTimer >= 2.0f) {
        sampleTimer = 0;
        SKSE::log::debug("Flight motion: sprintHeld={} sprintActive={} flapMultiplier={:.3f} horizontalMultiplier={:.3f} hover={} hoverBaseZ={:.2f} hoverOffsetZ={:.2f} forwardPose={} glideRate={:.3f} facingOwned={} actorYaw={:.3f} cameraYaw={:.3f} armedLeanCOM={:.2f} flightBank={:.2f} pathPitch={:.2f} pitchOverlay={:.2f}",
            sprintHeld,controls.sprint,flight.speedMultiplier(),flight.horizontalMultiplier(controls.sprint,config.tuning),continuous,flight.hoverTarget()*RE::bhkWorld::GetWorldScaleInverse(),
            flight.hoverExcursion()*RE::bhkWorld::GetWorldScaleInverse(),bodyMotion.forward(),bodyMotion.glideSpeed(),flightFacing.active(),player->GetAngleZ(),controls.yaw,armedSprintLeanAngle(),flightBankAngle(),
            legs::flightPathPitch(target.x,target.y,target.z),flightPitchAngle());
        SKSE::log::debug("Sample profile={} mode={} cmd=({:.2f},{:.2f},{:.2f}) measured=({:.2f},{:.2f},{:.2f}) supported={} flags={:08X} input=({:.2f},{:.2f}) fallStart={:.2f} playerZ={:.2f} health={:.1f} rawSupported={} supportHandoff={}",
            lastProfile, static_cast<int>(flight.mode()), target.x, target.y, target.z,
            observedVelocity.x, observedVelocity.y, observedVelocity.z, supported(controller),
            static_cast<unsigned>(controller->flags.underlying()), controls.right, controls.forward,
            controller->fallStartHeight, position.z, player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kHealth),physicalSupported(controller),controllerSupport.pending());
        bool graphFly{}, graphPose{};
        player->GetGraphVariableBool("Wingflight_IsFlying", graphFly);
        player->GetGraphVariableBool("Wingflight_UsePose", graphPose);
        SKSE::log::debug("Animation sample: flying={} pose={} inJump={} armed={} attacking={} wingFound={} wingActive={} gliding={} phase={:.3f} rate={:.3f} requestedRate={:.3f} pendingStrokes={} stage={} sequences={}",
            graphFly, graphPose, inJump, player->AsActorState()->IsWeaponDrawn(), player->IsAttacking(),
            playback.found, playback.active, playback.gliding, playback.phase, playback.frequency, wingMotion.rate(),
            wingMotion.pending(), static_cast<int>(wingMotion.stroke()), playback.activeSequence);
        if(continuous)SKSE::log::debug("Hover recovery: altitudeRequestIn={:.3f} phase={:.4f} rate={:.4f} pending={}",
            flight.automaticRecoverySeconds(timing.upstrokeSeconds,timing.downstrokeSeconds,config.tuning),playback.phase,wingMotion.rate(),wingMotion.pending());
    }
}
struct PlayerUpdate {
    static void thunk(RE::PlayerCharacter* actor, float delta) {
        if(yieldToFreeClimb(actor,0)){
            original(actor,delta);
            yieldToFreeClimb(actor,delta);
            updateActorFlightLeader(actor,delta,false,menuOpen()||!ready||!loaded,
                std::numeric_limits<float>::quiet_NaN(),false);
            return;
        }
        if(ready&&loaded&&actorGraphSafe(actor)){
            refreshVampireContext(actor);
            updateWingAppearance(actor,wings.find(actor,true,true),config.wingAppearance,flight.active(),worldPaused()?0:delta);
        }else resetWingAppearance();
        if(ready&&loaded&&sceneFlightHandoff(actor,delta)){
            original(actor,delta);
            updateActorFlightLeader(actor,delta,true,true,std::numeric_limits<float>::quiet_NaN(),false);
            return;
        }
        nativeBatTravel.beginFrame(delta,ready&&loaded&&flight.flying()&&usesVampireLordBehavior(actor),nativeBatAnimationDriven(actor));
        if(nativeBatTravel.timedOut())SKSE::log::warn("Native Vampire Lord bat travel: no stop event within {:.1f}s; returning control to flight",vampire::BatTravel::limit);
        pauseVampireWingOverlay(nativeBatTravel.yielding());
        updateMenuPause(delta);
        // Rebind before any pose/audio gate can observe an initial support flag.
        if(ready&&loaded&&flight.active()&&actorGraphSafe(actor))
            if(const auto live=actor->GetCharController();live&&live!=flightController)adoptFlightController(live);
        // Reuse only the normal pre-update lookup. Appearance has different eligibility,
        // and the native update can replace effects or rebuild the actor.
        WingMatch beforeNative{};
        if(ready&&loaded&&actorGraphSafe(actor)&&actor->GetCharController()
            &&(flight.active()||currentExternalFlight(actor)==ExternalFlightOwner::none)){
            beforeNative=wings.find(actor,flight.active());
            const auto controller=actor->GetCharController();
            updateHeldWings(beforeNative,delta,jumpHeld(),!supported(controller),flight.flying(),flight.glideOnly(),menuOpen(),config.glideHoldSeconds,
                config.controlJumpWingAnimations,groundJumpRequested.load()||jumpWingPreview.pending(),config.foldWingsWhileSneaking);
        }else resetHeldWings();
        if(ready&&loaded&&actorGraphSafe(actor))
            updateFlightBreath(actor,flight.flying()&&actor->GetCharController()==flightController
                &&flightController&&!presentationSupported(flightController));
        // Cancel immediately on physical support/replacement, before graph events.
        airborneExitEvents.update(actor,delta);
        // Disable native character acceleration before its update and retain a
        // reference for guaranteed restoration when a controller is replaced.
        if(ready&&loaded&&flight.flying()&&actorGraphSafe(actor)
            &&actor->GetCharController()==flightController)ownedGravity.apply(actor->GetCharController());
        else ownedGravity.release();
        setGlideClipGuard(actor,ready && loaded && flight.glideOnly() && jumpHeld()
            && actorGraphSafe(actor) && actor->GetCharController()==flightController
            && flightController && !supported(flightController));
        // Clear accumulated fall time before a landing is processed, but only while
        // this controller still owns a valid flight. No permanent perk or global setting.
        if (ready && loaded && flight.active()) {
            if (!actorGraphSafe(actor) || !actor->GetCharController() || actor->GetCharController() != flightController) {
                finish(actor, {}, (unsafeActorReason(actor)+" before native update").c_str());
            } else if (usable(actor) && actor->GetRace() && actor->GetRace()->GetFormID() == flightRace) {
                const auto& match = beforeNative;
                if (match.profile) {
                    const auto controller = actor->GetCharController();
                    clearFall(controller);
                    // Check damaging ground impacts before either retaining full
                    // flight or handing the controller back to native landing.
                    if (physicalSupported(controller) && flight.readyToLand() && !nativeBatTravel.yielding()) {
                        const auto cell=actor->GetParentCell();
                        const bool continuousWorld=actor->GetWorldspace()==lastWorld
                            && !(lastCell!=cell&&(lastInterior||(cell&&cell->IsInteriorCell())))
                            && actor->GetPosition().GetDistance(lastPosition)<=4096.f;
                        const bool collided=flight.flying()&&!menuOpen()&&continuousWorld
                            &&flightCollision.update(actor,controller,delta,config.collision);
                        if(collided||(supported(controller)&&!flight.retainGroundContact(true,config.tuning))){
                            airInput.cancel(jumpHeld());
                            if(flight.flying()&&actorGraphSafe(actor)&&actor->GetCharController()==controller)
                                controller->SetLinearVelocityImpl(RE::hkVector4(0, 0, 0, 0));
                            finish(actor, match, collided?"damaging ground collision":"supporting ground before native update");
                        }else if(supported(controller))flight.groundContact(actor->GetPosition().z/RE::bhkWorld::GetWorldScaleInverse(),config.tuning);
                    }
                }
            }
        }
        prepareArmedSprintIdle(actor,ready&&loaded&&flight.flying()&&!usesVampireLordBehavior(actor),config.armedFlightIdle);
        const auto controllerBeforeNative=actorGraphSafe(actor)?actor->GetCharController():nullptr;
        const bool directionTravel=config.controlFlightFacing&&flight.flying()&&controllerBeforeNative&&controllerBeforeNative==flightController;
        const auto travel=directionTravel?velocity(controllerBeforeNative):Vec3{};
        setStuntBody(ready&&loaded&&flight.flying()?flight.stunts().pose(actor->GetAngleZ()):stunt::Pose{});
        prepareFlightPose(actor,ready&&loaded&&config.bodyTiming.enabled&&flight.flying()&&!usesVampireLordBehavior(actor),
            delta,travel.x,travel.y,flight.highSpeed(),directionTravel,bodyAction,
            flight.movementEnabled()&&config.wingbeatPropulsion?travelInput:pose::TravelInput{});
        const auto flightVelocity=flight.velocity();
        // The sprint brake starts from the sprint posture: keep its path pitch and armed lean
        // for the same moment the body pose is held for either character model.
        const bool sprintPitch=bodyAction.sprintPitch&&actorGraphSafe(actor)&&
            (actor->AsActorState()->IsWeaponDrawn()||actor->GetActorBase());
        prepareLowerBody(actor,ready&&loaded&&flight.flying(),delta,flight.highSpeed()||sprintPitch,flightBankTurn,
            legs::flightPathPitch(flightVelocity.x,flightVelocity.y,flightVelocity.z),
            {{flightVelocity.x,flightVelocity.y,flightVelocity.z},config.tuning.gravity});
        flightFootIK.update(actor,ready&&loaded&&flight.flying()&&actorGraphSafe(actor)
            &&controllerBeforeNative&&controllerBeforeNative==flightController);
        original(actor, delta);
        if(yieldToFreeClimb(actor,delta)){
            updateActorFlightLeader(actor,delta,false,menuOpen()||!ready||!loaded,
                std::numeric_limits<float>::quiet_NaN(),false);
            return;
        }
        const bool driven=nativeBatAnimationDriven(actor);
        const bool yielding=nativeBatTravel.afterNative(driven);
        pauseVampireWingOverlay(yielding);
        // Original graph/control updates prepared velocityMod from the actual
        // Bat clip. The native Air state then accelerates toward it too slowly.
        // Preserve the native request's direction/curve with the existing proxy
        // velocity setter; never move position, disable collisions or fake support.
        const auto controller=actorGraphSafe(actor)?actor->GetCharController():nullptr;
        if(ready&&loaded&&flight.flying()&&controller){
            if(controller!=flightController)adoptFlightController(controller);
            // If native code replaced the proxy, its initial support value is
            // not a completed observation. Wait until this same proxy has run.
            if(controller==controllerBeforeNative&&!menuOpen()&&!yielding){
                const bool pending=controllerSupport.pending();
                controllerSupport.afterNative(physicalSupported(controller),delta);
                if(pending&&!controllerSupport.pending())SKSE::log::debug("Flight controller support handoff settled: controller={:X} supported={}",
                    reinterpret_cast<std::uintptr_t>(controller),supported(controller));
            }
        }
        const bool owned=ready&&loaded&&flight.flying()&&usesVampireLordBehavior(actor)&&controller&&controller==flightController;
        if(owned&&yielding&&driven&&std::isfinite(delta)&&delta>0&&!menuOpen()){
            const auto observed=velocity(controller);
            const auto& f=controller->forwardVec.quad.m128_f32;
            const auto& r=controller->velocityMod.quad.m128_f32;
            const auto target=vampire::batVelocity(owned,yielding,driven,physicalSupported(controller),
                {f[0],f[1],f[2]},{r[0],r[1],r[2]},{observed.x,observed.y,observed.z});
            if(target){
                controller->SetLinearVelocityImpl(RE::hkVector4((*target)[0],(*target)[1],(*target)[2],0));
                if(nativeBatVelocitySamples++<3)SKSE::log::debug("Native Vampire Lord bat velocity: nativeRequest=({:.3f},{:.3f}) filtered=({:.3f},{:.3f}) applied=({:.3f},{:.3f}); native vertical/collision retained",
                    r[0],r[1],observed.x,observed.y,(*target)[0],(*target)[1]);
            }else if(!supported(controller))diagnostic::report("vampire.bat-velocity-invalid","retain native filtered velocity",controller,"forward/request/observed vectors");
        }else if(!yielding)nativeBatVelocitySamples=0;
        // Native update may enter/leave the Tween camera during this frame.
        updateMenuPause(0);
        update(actor, delta);
        updateActorFlightLeader(actor,delta,ready&&loaded&&flight.flying(),menuOpen()||!ready||!loaded,
            flight.automaticHover()?flight.hoverTarget():std::numeric_limits<float>::quiet_NaN(),flight.highSpeed());
    }
    static inline REL::Relocation<decltype(thunk)> original;
};
struct PlayerGraphFilter {
    static bool thunk(RE::IAnimationGraphManagerHolder* holder, const RE::BSFixedString& event) {
        const auto owner=RE::PlayerCharacter::GetSingleton();
        const bool nativeTravelRequest=event=="BatSprintStart"&&owner&&holder==static_cast<RE::IAnimationGraphManagerHolder*>(owner)
            &&managedAirAnimation&&usesVampireLordBehavior(owner);
        if(nativeTravelRequest){nativeBatTravel.event("BatSprintStart");pauseVampireWingOverlay(true);}
        if(event.c_str()&&event=="SprintStart"){
            const auto player=RE::PlayerCharacter::GetSingleton();
            if(player&&holder==static_cast<RE::IAnimationGraphManagerHolder*>(player)
                &&suppressArmedSprintStart(armedSprintForbidden(player),event.c_str())){
                if(blockedSprintEvents.fetch_add(1)<16)SKSE::log::debug("Armed sprint restriction consumed SprintStart; nativeSprint={}",player->AsActorState()->IsSprinting());
                return true;
            }
        }
        if (managedAirAnimation && (nativeJumpEvent(event.c_str())
            ||(usesVampireLordBehavior(RE::PlayerCharacter::GetSingleton())&&nativeVampireJumpEvent(event.c_str())))) {
            const auto player = RE::PlayerCharacter::GetSingleton();
            if (player && holder == static_cast<RE::IAnimationGraphManagerHolder*>(player)
                && actorGraphSafe(player) && player->GetCharController() && !presentationSupported(player->GetCharController())) {
                if (blockedBodyEvents.fetch_add(1) < 30) {
                    SKSE::log::debug("Suppressed native airborne jump/landing request: {}", event.c_str());
                }
                return true;
            }
        }
        const bool accepted=original(holder, event);
        if(nativeTravelRequest&&!accepted)nativeBatTravel.event("batSprintStop");
        return accepted;
    }
    static inline REL::Relocation<decltype(thunk)> original;
    static void install() {
        const auto player = RE::PlayerCharacter::GetSingleton();
        if (!player) { SKSE::log::error("Player graph guard unavailable: no player"); return; }
        const auto holder = static_cast<RE::IAnimationGraphManagerHolder*>(player);
        REL::Relocation<std::uintptr_t> table{*reinterpret_cast<std::uintptr_t*>(holder)};
        if(!runtime::checkedSlot(table.address(),1,thunk)){
            SKSE::log::error("Player graph events unavailable: invalid or recursive callback");return;
        }
        original = table.write_vfunc(1, thunk);
    }
};
struct ArmedIdleChannels {
    static void thunk(RE::IPostAnimationChannelUpdateFunctor* functor){
        original(functor);
        if(!ready)return;
        const auto player=RE::PlayerCharacter::GetSingleton();
        if(!player||functor!=player->AsIPostAnimationChannelUpdateFunctor())return;
        const auto controller=actorGraphSafe(player)?player->GetCharController():nullptr;
        const bool safe=controller&&!player->IsInKillMove();
        const bool wanted=armedIdleEligible(player),forbidden=armedSprintForbidden(player),nativeSprint=player->AsActorState()->IsSprinting();
        const auto change=armedSprintLatch.update(forbidden,nativeSprint,safe&&(managedAirAnimation||supported(controller)));
        if(change.exit&&safe){
            player->SetGraphVariableInt("iSyncSprintState",nativeSprint?1:0);
            // Resume the native animation only for continued full flight (sheathing)
            // or supported ground. C/freefall must keep its falling graph state.
            if(change.resumeSprint)player->NotifyAnimationGraph("SprintStart");
            SKSE::log::debug("Armed sprint restriction released: nativeSprint={} animationResumed={}",nativeSprint,change.resumeSprint);
        }
        // The 0.2.10 graph exit also stopped native sprint on later frames.
        // Keep that behavior ONLY for the explicit gameplay restriction.
        // Normal cosmetic idle routing leaves the sprint state machine intact.
        if(forbidden)player->SetGraphVariableInt("iSyncSprintState",0);
        if(forbidden&&change.enter){
            const bool sent=player->NotifyAnimationGraph("SprintStop");
            SKSE::log::debug("Armed sprint restriction stop requested: accepted={} nativeSprintBefore={} nativeSprintAfter={}",sent,nativeSprint,player->AsActorState()->IsSprinting());
        }
        if(unarmedPoseEligible(player)){
            float nativeSpeed{};
            if(player->GetGraphVariableFloat("Speed",nativeSpeed))
                player->SetGraphVariableInt("Wingflight_BodyPose",pose::graphMode(nativeSpeed,nativeSprint));
            // Keep the native idle/movement/sprint graph and its transition
            // weights. Only armed flight needs cosmetic locomotion suppression.
            return;
        }
        if(!wanted)return;
        float speed{},sampled{};
        const bool report=config.logSamples&&samples.load()<12;
        if(report){player->GetGraphVariableFloat("Speed",speed);player->GetGraphVariableFloat("SpeedSampled",sampled);}
        // Verified on 1.6.1170: native channels are copied into graph variables
        // BEFORE this callback, every update, and graph evaluation follows it.
        // Override only locomotion weights; retain native velocity, sprint flag,
        // direction, weapon state and attack events. The next native copy restores
        // normal values automatically when this gate no longer applies.
        const bool a=player->SetGraphVariableFloat("Speed",0.0f);
        const bool b=player->SetGraphVariableFloat("SpeedSampled",0.0f);
        if(report&&samples.fetch_add(1)<12)
            SKSE::log::debug("Armed idle channels: Speed={:.3f}->0 written={} SpeedSampled={:.3f}->0 written={} nativeSprint={}",
                speed,a,sampled,b,player->AsActorState()->IsSprinting());
    }
    static inline std::atomic_uint samples{};
    static inline REL::Relocation<decltype(thunk)> original;
    static void install(){
        // DisableSprintWhenArmed can be switched on after startup.
        const auto player=RE::PlayerCharacter::GetSingleton();if(!player)return;
        const auto functor=player->AsIPostAnimationChannelUpdateFunctor();
        if(!functor)return;
        REL::Relocation<std::uintptr_t> table{*reinterpret_cast<std::uintptr_t*>(functor)};
        if(!runtime::checkedSlot(table.address(),1,thunk)){
            SKSE::log::error("Player animation channels unavailable: invalid or recursive callback");return;
        }
        original=table.write_vfunc(1,thunk);
        SKSE::log::info("Armed flight idle installed at post-channel/pre-evaluation callback; native movement and sprint remain authoritative");
    }
};
struct PlayerFootstepFilter {
    using Sink=RE::BSTEventSink<RE::BSAnimationGraphEvent>;
    using Source=RE::BSTEventSource<RE::BSAnimationGraphEvent>;
    static RE::BSEventNotifyControl thunk(Sink* sink,const RE::BSAnimationGraphEvent* event,Source* source){
        if(event){
            const auto player=RE::PlayerCharacter::GetSingleton();
            const bool ours=player&&event->holder==player&&sink==static_cast<Sink*>(player);
            if(ours&&managedAirAnimation&&usesVampireLordBehavior(player)&&event->tag.c_str()
                &&nativeBatTravel.event(event->tag.c_str()))pauseVampireWingOverlay(true);
            if(ours&&(muteAirFootEvent(event)||muteNativeWingEvent(event))){
                if(samples.fetch_add(1)<16)SKSE::log::debug("Suppressed airborne footstep consumer: tag={} payload={}",event->tag.c_str(),event->payload.c_str()?event->payload.c_str():"");
                // Skip only this player's native footstep consumer. Continue event
                // dispatch for other sinks; never block attack or real landing tags.
                return RE::BSEventNotifyControl::kContinue;
            }
        }
        return original(sink,event,source);
    }
    static inline std::atomic_uint samples{};
    static inline REL::Relocation<decltype(thunk)> original;
    static void install(){
        const auto player=RE::PlayerCharacter::GetSingleton();if(!player)return;
        const auto sink=static_cast<Sink*>(player);
        REL::Relocation<std::uintptr_t> table{*reinterpret_cast<std::uintptr_t*>(sink)};
        if(!runtime::checkedSlot(table.address(),1,thunk)){
            SKSE::log::error("Player footstep events unavailable: invalid or recursive callback");return;
        }
        original=table.write_vfunc(1,thunk);
        SKSE::log::info("Player footstep event filter installed; flight foot tags/direct foot sounds, including retained ground contact; normal ground movement bypasses");
    }
};
struct JumpFilter {
    static bool thunk(RE::JumpHandler* handler, RE::InputEvent* event) {
        if(freeClimbAttached())return original(handler,event);
        if (ready && loaded && !worldPaused() && event) {
            const auto button = event->AsButtonEvent();
            if (button && std::string_view(button->QUserEvent().c_str()) == "Jump") {
                // Preserve the active provider's handler chain, including key-up.
                if(!flight.active()&&currentExternalFlight(RE::PlayerCharacter::GetSingleton())!=ExternalFlightOwner::none)
                    return original(handler,event);
                if (flight.flying()) { return false; }
                const auto player = RE::PlayerCharacter::GetSingleton();
                const auto controller = player ? player->GetCharController() : nullptr;
                const bool airborne = controller && player->IsInMidair() && !supported(controller);
                // Claim the initiating air press BEFORE the native jump handler
                // can pass it to Better Jumping's jump/coyote hooks. Ground input
                // and an ineligible actor always keep the original handler chain.
                if (button->IsDown() && airborne && usable(player) && controlsAvailable()
                    &&flightLoadAllowed(config.tuning,player->IsOverEncumbered())) {
                    bool graph{};
                    const auto match = wings.find(player);
                    if (claimJumpForFlight(false, true, airborne, match.profile != nullptr, true,
                        player->GetGraphVariableBool("Wingflight_IsFlying", graph),
                        (match.profile&&match.profile->continuousFlight) || player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kStamina) >= config.tuning.flapCost)) {
                        std::lock_guard lock(inputMutex);
                        input.takeoff = true; input.flap = true;
                        SKSE::log::debug("Claimed airborne Jump for flight before the native jump handler");
                        return false;
                    }
                }
            }
        }
        const bool accepted=original(handler,event);
        if(accepted&&ready&&loaded&&event&&!worldPaused()){
            const auto b=event->AsButtonEvent();const auto p=RE::PlayerCharacter::GetSingleton();
            if(b&&b->IsDown()&&std::string_view(b->QUserEvent().c_str())=="Jump"&&usable(p)&&controlsAvailable()
                &&supported(p->GetCharController())){
                const auto match=wings.find(p);
                if(match.profile){
                    groundJumpRequested=true;
                    // CanProcess has accepted this ground press, but the native
                    // jump action/graph event has not run yet. Prime the wing
                    // gate here so preview never blends over AWU's full opening.
                    updateHeldWings(match,0,false,false,false,false,false,config.glideHoldSeconds,
                        config.controlJumpWingAnimations,true);
                }
            }
        }
        return accepted;
    }
    static inline REL::Relocation<decltype(thunk)> original;
};
struct SneakFilter {
    static bool thunk(RE::SneakHandler* handler, RE::InputEvent* event) {
        if(freeClimbAttached())return original(handler,event);
        if (flight.active() && !worldPaused() && event) {
            if (const auto button = event->AsButtonEvent()) {
                const auto binding = flightButton(button->GetDevice(), button->GetIDCode());
                if (binding.matches(config.descendKey, config.padDescend) || binding.matches(config.landKey, config.padLand) ||
                    (flight.flying()&&binding.matches(config.stuntKey,config.padStunt))) return false;
            }
        }
        const bool accepted=original(handler,event);
        if(accepted&&ready&&loaded&&config.foldWingsWhileSneaking&&!flight.active()&&event&&!worldPaused()){
            const auto button=event->AsButtonEvent();
            const auto player=RE::PlayerCharacter::GetSingleton();
            if(button&&button->IsDown()&&button->QUserEvent()=="Sneak"&&usable(player)&&controlsAvailable()
                &&!player->AsActorState()->IsSneaking()&&supported(player->GetCharController())
                &&currentExternalFlight(player)==ExternalFlightOwner::none){
                // CanProcess accepted the press; native ProcessButton has not
                // sent SneakStart yet. Register the wing-only gate first.
                updateHeldWings(wings.find(player),0,false,false,false,false,false,config.glideHoldSeconds,
                    config.controlJumpWingAnimations,groundJumpRequested.load(),true,true);
            }
        }
        return accepted;
    }
    static inline REL::Relocation<decltype(thunk)> original;
};
void save(SKSE::SerializationInterface* serialization) {
    if(!writeFlightSave(*serialization,flight,preferredFlightMode))SKSE::log::warn("Unable to save Wingflight flight state/mode preference");
}
void load(SKSE::SerializationInterface* serialization) {
    const auto state=readFlightSave(*serialization);
    resumeMode=state.resumeMode;resumeWait=resumeRetry=0;preferredFlightMode=state.preferredMode;
}
void resetSession() {
    clearManeuvers();
    freeClimbOwnsPlayer=false;gravityBeforeFreeClimb.reset();freeClimbController.reset();
    resetWingAppearance();
    sceneLoadRequested=false;sceneLoading=false;sceneFlightPending=false;sceneFlightWait=0;
    resetWingModelCache();
    flightExitWings.reset();wings.resetGroundRecovery();
    resetActorFlight();
    jumpWingPreview.reset();jumpPreviewOwned=false;jumpPreviewEffect=nullptr;
    resetHeldWings();
    flightCollision.reset();
    resetDiagnosticLog();
    menuFlightPause.reset();tweenHandoffPending=false;flightMenuSuspended=false;
    nativeBatTravel.reset();nativeTravelWasPaused=false;pauseVampireWingOverlay(false);
    if(const auto player=RE::PlayerCharacter::GetSingleton();actorGraphSafe(player))updateFlightBreath(player,false);
    airborneExitEvents.reset();
    ownedGravity.release();
    resetAWUCompatibility();
    armedSprintLatch.reset();
    resetLowerBody();
    setGlideClipGuard(nullptr,false);
    prepareArmedSprintIdle(nullptr,false,false);
    prepareFlightPose(nullptr,false);
    flightFootIK.release();
    managedAirAnimation = false; wings.clearVisual(); bodyRetry = 0;
    airInput.reset();jumpBoost.reset();groundJumpRequested=false;
    flightFacing.release();bodyMotion.reset(); flight.reset();controllerSupport.reset(); clearInput(); resetGraphs = true; resumeMode = -1; resumeWait = 0;
    preferredFlightMode=Mode::free;
    flightBankTurn=0;
    flightRace = 0; lastCell = nullptr; lastWorld = nullptr; lastInterior = false; lastEvent.clear(); lastProfile.clear();
    sampleTimer = wingRetry = ceilingTimer = 0; wingMotion.reset(); flightController = nullptr; visualEffect = nullptr;
}
void message(SKSE::MessagingInterface::Message* message) {
    switch (message->type) {
    case SKSE::MessagingInterface::kPostPostLoad:
        installFlightPoseLoader();break;
    case SKSE::MessagingInterface::kPreLoadGame:
        loaded = false; resetSession(); break;
    case SKSE::MessagingInterface::kNewGame:
        resetSession(); loaded = true; break;
    case SKSE::MessagingInterface::kPostLoadGame:
        loaded = message->data != nullptr; resetGraphs = true; break;
    case SKSE::MessagingInterface::kDataLoaded: {
        const auto sceneData=RE::TESDataHandler::GetSingleton();
        if(sceneData&&sceneData->LookupLoadedModByName("Worldspace Transition Tweaks - Skyrim To Solstheim.esp"))
            worldTransitionInProgress=sceneData->LookupForm<RE::TESGlobal>(0x032C2F,"Worldspace Transition Tweaks - Skyrim To Solstheim.esp");
        registerSettingsMenu(config,[](const Configuration& candidate)->std::string {
            if(const auto error=validateLiveSettings(candidate);!error.empty())return error;
            const auto controls=RE::ControlMap::GetSingleton();
            const auto events=RE::UserEvents::GetSingleton();
            if(controls&&events) {
                for (const auto device : {RE::INPUT_DEVICE::kKeyboard, RE::INPUT_DEVICE::kMouse}) {
                    const auto jump = keyboardMouseCode(device, controls->GetMappedKey(events->jump, device));
                    const auto sprint = keyboardMouseCode(device, controls->GetMappedKey(events->sprint, device));
                    for (const auto key : {candidate.modeKey, candidate.landKey, candidate.descendKey, candidate.stuntKey})
                        if (key != 0 && (key == jump || key == sprint || key == 1))
                            return "Flight bindings cannot use Jump, Sprint or Escape.";
                    for(const auto& event:{events->forward,events->back,events->strafeLeft,events->strafeRight}){
                        const auto mapped=controls->GetMappedKey(event,device);
                        if(mapped!=0xFF&&candidate.stuntKey&&candidate.stuntKey==keyboardMouseCode(device,mapped))
                            return "The Stunt modifier cannot use a movement key.";
                    }
                }
                for(const auto& event:{events->jump,events->sprint,events->pause,events->tweenMenu}) {
                    const auto mapped=controls->GetMappedKey(event,RE::INPUT_DEVICE::kGamepad);
                    if(mapped==0xFF||mapped==0xFFFFFFFF)continue;
                    const auto button=canonicalGamepadButton(mapped);
                    for(const auto code:{candidate.padMode,candidate.padLand,candidate.padDescend,candidate.padStunt})
                        if(code!=0&&code==button)return "Gamepad flight bindings cannot use Jump, Sprint, Pause or Tween Menu.";
                }
            }
            const auto inverseScale=RE::bhkWorld::GetWorldScaleInverse();
            if(!std::isfinite(inverseScale)||inverseScale<=0)return "Physics world scale is not ready.";
            // The menu only submits a snapshot. Persistence and the complete
            // configuration commit run together on the SKSE game task thread.
            saveUserSettings(candidate);
            if(config.stuntKey!=candidate.stuntKey||config.padStunt!=candidate.padStunt){
                std::lock_guard lock(inputMutex);
                input.look={};flight.clearGestures();
            }
            if(config.wingbeatPropulsion!=candidate.wingbeatPropulsion || config.tuning.speed!=candidate.tuning.speed ||
               config.tuning.lift!=candidate.tuning.lift || config.tuning.autoFlapImpulse!=candidate.tuning.autoFlapImpulse ||
               config.tuning.gravity!=candidate.tuning.gravity)flight.resetPropulsion();
            applyLiveSettings(config,candidate,inverseScale);
            SKSE::log::info("Wingbeat propulsion applied: enabled={}",config.wingbeatPropulsion);
            logging::configure(config.logSamples);
            if(!config.controlJumpWingAnimations){
                jumpWingPreview.reset();
                if(jumpPreviewOwned&&!flight.active())wings.clearVisual(false);
                jumpPreviewOwned=false;jumpPreviewEffect=nullptr;
            }
            SKSE::log::debug("NPC flight settings applied: Enabled={} FollowDistance={:.2f}; airborne actors land safely when disabled",config.actors.enabled,config.actors.followDistance);
            flightCollision.reset();
            applyLowerBodySettings(config);
            if(const auto player=RE::PlayerCharacter::GetSingleton();ready&&loaded&&actorGraphSafe(player))
                updateWingAppearance(player,wings.find(player,true,true),config.wingAppearance,flight.active(),0);
            else resetWingAppearance();
            clearInput();
            airInput.cancel(false);groundJumpRequested=false;
            return {};
        },[](const std::string& key,appearance::ProfileSettings values)->std::string {
            const auto player=RE::PlayerCharacter::GetSingleton();
            if(!ready||!loaded||!actorGraphSafe(player))return "The player is not ready. Equip your wings after loading a game.";
            refreshVampireContext(player);
            const auto match=wings.find(player,true,true);
            const auto error=saveCurrentWingAppearance(player,match,key,values);
            updateWingAppearance(player,match,config.wingAppearance,flight.active(),0);
            return error;
        });
        if (!config.enabled) { SKSE::log::info("Disabled by configuration"); break; }
        externalFrameworkPresent=GetModuleHandleW(L"FlightFramework.dll")!=nullptr;
        externalFlyingToggle=RE::TESDataHandler::GetSingleton()->LookupForm<RE::TESGlobal>(0x285A,"P1FlyingRing.esp");
        SKSE::log::info("External flight input guard revision=external-flight-input-1: FlightFramework present={} (FlightFramework_IsFlying); Flying Mod state available={} (P1FlyingRing.esp:00285A); installed but inactive providers do not block Wingflight",
            externalFrameworkPresent,externalFlyingToggle!=nullptr);
        flightFacing.initialize();
        if(const auto freeClimb=GetModuleHandleW(L"FreeClimb.dll")){
            freeClimbState=RE::TESDataHandler::GetSingleton()->LookupForm<RE::TESGlobal>(0x800,"FreeClimb.esp");
            SKSE::log::info("FreeClimb wall handoff: {}",freeClimbState?"ready (FC_AnimationState)":"FC_AnimationState unavailable");
            if(freeClimbState)flightFacing.enableFreeClimbHandoff(freeClimb);
        }
        REL::Relocation<std::uintptr_t> table{RE::VTABLE_PlayerCharacter[0]};
        REL::Relocation<std::uintptr_t> jump{RE::VTABLE_JumpHandler[0]};
        REL::Relocation<std::uintptr_t> sneak{RE::VTABLE_SneakHandler[0]};
        if(!runtime::checkedSlot(table.address(),0xAD,PlayerUpdate::thunk)||
           !runtime::checkedSlot(jump.address(),1,JumpFilter::thunk)||
           !runtime::checkedSlot(sneak.address(),1,SneakFilter::thunk)){
            SKSE::log::error("Player flight unavailable: invalid or recursive update/jump/sneak callback");break;
        }
        installSprintFallGuard(ownedSprintFallCheck);
        initializeAWUCompatibility(config.awuCompatibility);
        wings.resolve(config);
        initializeFlightAudio(config.muteFlightSprintBreath);
        RE::BSInputDeviceManager::GetSingleton()->AddEventSink(&inputEvents);
        RE::UI::GetSingleton()->AddEventSink(&flightMenuEvents);
        PlayerUpdate::original = table.write_vfunc(0xAD, PlayerUpdate::thunk);
        JumpFilter::original = jump.write_vfunc(1, JumpFilter::thunk);
        SneakFilter::original = sneak.write_vfunc(1, SneakFilter::thunk);
        PlayerGraphFilter::install();
        PlayerFootstepFilter::install();
        ArmedIdleChannels::install();
        initializeArmedSprintIdle(armedIdleEligible,firstPersonSprintIdleEligible);
        initializeFlightPose(unarmedPoseEligible,[](RE::PlayerCharacter*){return bodyMotion.pose();});
        configureFlightPoseTransitions({config.movementBlendSeconds,config.sprintBlendInSeconds,config.sprintBlendOutSeconds});
        installGlideClipGuard();
        installLowerBody(config);
        if(!wings.initialize(config.spreadAmplitudeMultiplier)) {
            SKSE::log::error("Wing-art driver unavailable; AWU/MDDA flight disabled; native Vampire Lord backend readiness is independent");
            if(!vampireSceneReady())break;
        }
        SKSE::log::info("Integrated providers revision=vlrn-auto-7-se1597; Wingflight 1.0; vanilla/VLrn/AWU and custom wing support; SE 1.5.97 runtime dispatch");
        installHeldWingEvents();
        SKSE::log::info("Better Jumping detected={}; ground/ineligible jumps preserve original handler; eligible air presses belong to Wingflight",
            GetModuleHandleW(L"BetterJumpingSE.dll") != nullptr);
        initializeActorFlight(config,wings);
        ready = true;
        SKSE::log::info("Ready. Armed idle={} DisableSprintWhenArmed={}. BFCO-independent. No attack, stamina-drain, collision-filter or gravity hooks.",config.armedFlightIdle,config.disableSprintWhenArmed);
        break;
    }
    default: break;
    }
}
}

extern "C" __declspec(dllexport) constinit SKSE::PluginVersionData SKSEPlugin_Version = [] {
    SKSE::PluginVersionData version;
    version.PluginVersion({1, 0, 0, 0}); version.PluginName("Wingflight"); version.AuthorName("ROSVER");
    // The generic-struct flag covers CommonLib's version-selected accessors;
    // the post-629-only bit is rejected by older SKSE loaders.
    version.UsesAddressLibrary(); version.UsesNoStructs();
    static_assert(wingflight::runtime::supportedVersions.size()<std::size(version.compatibleVersions));
    for(std::size_t i=0;i<wingflight::runtime::supportedVersions.size();++i){const auto& v=wingflight::runtime::supportedVersions[i];
        version.compatibleVersions[i]=REL::Version(v.major,v.minor,v.build,runtime::skseStoreType(v.backend)).pack();}
    return version;
}();
extern "C" __declspec(dllexport) bool SKSEPlugin_Query(const SKSE::QueryInterface* skse,SKSE::PluginInfo* info) {
    if(!skse||!info)return false;
    info->infoVersion=SKSE::PluginInfo::kVersion;
    info->name="Wingflight";
    info->version=REL::Version(1,0,0,0).pack();
    const auto version=skse->RuntimeVersion();
    return !skse->IsEditor()&&runtime::supported(runtime::selectSKSE(version[0],version[1],version[2],version[3]));
}
extern "C" __declspec(dllexport) bool SKSEPlugin_Load(const SKSE::LoadInterface* skse) {
    const auto host=skse->RuntimeVersion();
    if(!runtime::supported(runtime::selectSKSE(host[0],host[1],host[2],host[3]))){
        // If SKSE calls Load, retain the same rejection but leave its exact cause.
        // SKSE may reject declared CompatibleVersions before reaching this code.
        try {
            if(auto directory=SKSE::log::log_directory()){
                auto sink=std::make_shared<spdlog::sinks::basic_file_sink_mt>((*directory/"Wingflight.log").string(),true);
                spdlog::set_default_logger(std::make_shared<spdlog::logger>("Wingflight",sink));spdlog::flush_on(spdlog::level::err);
            }
            SKSE::log::error("Wingflight rejected SKSE runtime={}.{}.{}.{} (last component is store type); explicit Steam/GOG list only; Epic/Windows Store/VR excluded",host[0],host[1],host[2],host[3]);
        }catch(...){}
        return false;
    }
    SKSE::Init(skse);
    if (auto directory = SKSE::log::log_directory()) {
        auto sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>((*directory / "Wingflight.log").string(), true);
        spdlog::set_default_logger(std::make_shared<spdlog::logger>("Wingflight", sink));
        spdlog::set_level(spdlog::level::info); spdlog::flush_on(spdlog::level::info);
    }
    installDiagnosticLog();
    SKSE::log::info("SKSE runtime identity: {}.{}.{} storeType={} (0=Bethesda/Steam, 1=GOG); executable file version selects Address Library",host[0],host[1],host[2],host[3]);
    SKSE::log::info("Flight poses revision=dynamic-leg-poses-1: configurable native flight transitions; BodyPose=1/2/3; INI schema migration; male and female OAR poses with WingFlight or FAR loops");
    SKSE::log::info("Flight leg handoff revision=weapon-transition-1: draw/sheath and pose recovery retain continuous lower-body coverage");
    SKSE::log::info("Runtime compatibility: runtime={} store={} structs={} bodyHook={}",
        runtimeName(),runtime::gog(runtimeBackend())?"GOG":"Steam",runtime::before629(runtimeBackend())?"pre-629":"post-629",
        runtime::bodyCallsite(runtimeBackend())?"verified call-site chain":"resolved scene-entry chain");
    SKSE::log::info("Wingflight failure diagnostics revision=failure-details-1; existing guard decisions unchanged; repeated causes limited by context");
    try { config = wingflight::loadAndMigrateConfiguration(); }
    catch(const std::exception& error){
        SKSE::log::error("Configuration startup failed: {}; using built-in defaults for this session; DLL loading continues",error.what());
        config=Configuration{};
    }
    logging::configure(config.logSamples);
    SKSE::log::info("Logging initialized: DetailedLogging={}; initialization, compatibility, warnings and errors always retained; revision=logging-9",config.logSamples);
    SKSE::log::info("Flight steering: TDMFlightFacing={} ControlFlightFacing={} WingbeatPropulsion={}",config.faceFlight,config.controlFlightFacing,config.wingbeatPropulsion);
    SKSE::log::info("Sprint wings revision=configurable-recovery-1: HighSpeedFlapHoldSeconds={:.2f}; entry reuses downswing only above estimated 70 percent raised height",config.highSpeedFlapHoldSeconds);
    SKSE::log::info("Flight collision revision=unarmed-pain-3: damaging impact ends flight, unarmed flesh impact plus native player Hit topic; Enabled={} Multiplier={:.2f} DamageActors={} MinImpactSpeed={:.2f}",config.collision.enabled,config.collision.multiplier,config.collision.damageActors,config.collision.minSpeed);
    SKSE::log::info("AWU jump preview revision=absolute-over-open-5: open={:.2f}% initialOpen={:.2f}% opening={:.2f}s settle={:.2f}s flutterPeriod={:.2f}s flutterAmplitude={:.2f} (independent of SpreadAmplitudeMultiplier)",config.jumpWingOpenPercent,config.jumpWingOverOpenPercent,config.jumpWingOpenSeconds,config.jumpWingSettleSeconds,config.jumpWingFlutterPeriod,config.jumpWingFlutterAmplitude);
    const auto serialization = SKSE::GetSerializationInterface();
    serialization->SetUniqueID(flightStateRecord); serialization->SetSaveCallback(save); serialization->SetLoadCallback(load);
    serialization->SetRevertCallback([](SKSE::SerializationInterface*) { resetSession(); });
    SKSE::GetPapyrusInterface()->Register([](RE::BSScript::IVirtualMachine* vm) {
        vm->RegisterFunction("IsEnabled", "WingflightNative", +[](RE::StaticFunctionTag*) -> bool { return ready.load(); });
        return true;
    });
    SKSE::log::info("Wingflight 1.0 for Skyrim {}. {} adapters. WingFlight or FAR poses; integrated and custom wing providers; optional Mod Control Panel.",runtimeName(),config.profiles.size());
    const bool listening=SKSE::GetMessagingInterface()->RegisterListener(message);
    if(!listening)SKSE::log::critical("Wingflight cannot load: SKSE lifecycle listener registration failed");
    return listening;
}
