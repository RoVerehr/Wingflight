#include "settings_menu.hpp"
#include "live_settings.hpp"
#include "flight_buttons.hpp"
#include "diagnostics.hpp"
#include "registered_wings.hpp"
#include "wing_appearance.hpp"
#include "actor_flight.hpp"
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <format>
#include "menu_panel.hpp"

namespace wingflight {
namespace {
std::mutex menuMutex;
Configuration draft;
// The menu draft can start from a saved INI. Use the same fresh defaults
// as the startup loader for hints, independent of edits and saves.
const Configuration factorySettings;
const auto factoryNumbers=[]{
    Configuration values;
    std::array<float,liveFloatSettings.size()> result{};
    for(std::size_t i=0;i<result.size();++i)result[i]=liveFloatSettings[i].value(values);
    return result;
}();
ApplyMenuSettings applySettings;
ApplyWingAppearanceSettings applyAppearanceSettings;
appearance::ProfileSettings appearanceDraft;
std::string appearanceKey,appearanceStatus;
std::uint64_t appearanceRevision{};
bool appearancePending{},appearanceEdited{},appearanceSaved{};
std::string status;
bool pending{},edited{},savedSettings{};
int flightTab{},steeringTab{};
bool sidebarChinese{};
void modified() {edited=true;savedSettings=false;status.clear();}
using BindingField = std::uint32_t Configuration::*;
struct FlightControl { const char* label; BindingField key,pad; };
constexpr FlightControl flightControls[]={
    {"Cycle Mode",&Configuration::modeKey,&Configuration::padMode},
    {"Exit Flight",&Configuration::landKey,&Configuration::padLand},
    {"Descend",&Configuration::descendKey,&Configuration::padDescend},
    {"Stunt",&Configuration::stuntKey,&Configuration::padStunt}
};
BindingField capture{}; // Guarded by menuMutex.
bool capturingPad{};
bool hotkeyWasEnabled{};
std::atomic_bool registered{};
std::unique_ptr<SKSEMenuFramework::Model::InputEvent> captureInput;
using MainWindow=SKSEMenuFramework::Model::WindowInterface* (*)();
MainWindow mainWindow{};

std::string keyName(std::uint32_t code) {
    if(code==0)return "Unbound";
    if(code>=SKSE::InputMap::kMacro_MouseButtonOffset && code<SKSE::InputMap::kMacro_MouseWheelOffset)
        return SKSE::InputMap::GetMouseButtonName(code);
    static constexpr std::pair<unsigned,const char*> names[]={
        {1,"Escape"},{2,"1"},{3,"2"},{4,"3"},{5,"4"},{6,"5"},{7,"6"},{8,"7"},{9,"8"},{10,"9"},{11,"0"},
        {12,"Minus"},{13,"Equals"},{14,"Backspace"},{15,"Tab"},{16,"Q"},{17,"W"},{18,"E"},{19,"R"},{20,"T"},
        {21,"Y"},{22,"U"},{23,"I"},{24,"O"},{25,"P"},{26,"Left Bracket"},{27,"Right Bracket"},{28,"Enter"},
        {29,"Left Ctrl"},{30,"A"},{31,"S"},{32,"D"},{33,"F"},{34,"G"},{35,"H"},{36,"J"},{37,"K"},{38,"L"},
        {39,"Semicolon"},{40,"Apostrophe"},{41,"Grave"},{42,"Left Shift"},{43,"Backslash"},{44,"Z"},{45,"X"},
        {46,"C"},{47,"V"},{48,"B"},{49,"N"},{50,"M"},{51,"Comma"},{52,"Period"},{53,"Slash"},{54,"Right Shift"},
        {56,"Left Alt"},{57,"Space"},{58,"Caps Lock"},{87,"F11"},{88,"F12"},{156,"Numpad Enter"},
        {157,"Right Ctrl"},{184,"Right Alt"},{199,"Home"},{200,"Up"},{201,"Page Up"},{203,"Left"},
        {205,"Right"},{207,"End"},{208,"Down"},{209,"Page Down"},{210,"Insert"},{211,"Delete"}};
    for(const auto& [scan,name]:names)if(code==scan)return name;
    if(code>=59&&code<=68)return std::format("F{}",code-58);
    return std::format("Scan code {}",code);
}
void endCapture() {
    capture=nullptr;capturingPad=false;
    SKSEMenuFramework::SetHotkeyEnabled(hotkeyWasEnabled);
}
bool __stdcall onInput(RE::InputEvent* event) {
    std::lock_guard lock(menuMutex);
    if(!capture)return false;
    if(!settingsMenuOpen()){endCapture();status.clear();return false;}
    // Mouse clicks still operate Cancel Binding while waiting for a gamepad.
    if(capturingPad && event && event->GetDevice()==RE::INPUT_DEVICE::kMouse)return false;
    if(const auto button=event?event->AsButtonEvent():nullptr;button&&button->IsDown()) {
        const auto device = button->GetDevice();
        const auto binding = flightButton(device, button->GetIDCode());
        if(binding.key==1){endCapture();status="Binding cancelled.";return true;}
        if(!capturingPad) {
            if(!binding.key)return true;
            draft.*capture=binding.key;
        } else {
            if(device!=RE::INPUT_DEVICE::kGamepad)return true;
            const auto id=binding.gamepad;
            if(!validGamepadButton(id)||id==0){status="Unsupported gamepad button. Choose another button or cancel.";
                diagnostic::report("settings.gamepad-capture-unsupported","keep waiting for supported button",nullptr,
                    std::to_string(id),id);return true;}
            draft.*capture=id;
        }
        endCapture();modified();
    }
    return true;
}
void actions(const menu::Panel& panel) {
    if(panel.save(pending?"Saving...":savedSettings?"Saved":edited?"Apply and Save *":"Apply and Save",
        status.empty()?"Save all shared settings and controls for every character. Wing Appearance and Custom Wings save separately.":nullptr,edited)) {
        const auto error=validateLiveSettings(draft);
        if(!error.empty()){
            status=error;diagnostic::report("settings.validation-failed","do not apply draft settings",nullptr,error);}
        else {
            roundLiveSettings(draft);
            pending=true;savedSettings=false;status.clear();
            const auto candidate=draft;
            SKSE::GetTaskInterface()->AddTask([candidate] {
                std::string error;
                try {error=applySettings(candidate);}
                catch(const std::exception& exception){error=exception.what();}
                std::lock_guard lock(menuMutex);
                pending=false;
                if(error.empty()) {
                    status.clear();edited=false;savedSettings=true;
                    SKSE::log::debug("Mod Control Panel: live settings applied and saved");
                } else {status="Settings were not applied: "+error;SKSE::log::warn("Mod Control Panel: {}",error);}
            });
        }
    }
    if(!status.empty())panel.note(menu::statusText(status,menu::chinese).c_str(),true);
}

struct SettingsPage : menu::Panel {
    explicit SettingsPage(const char* title):Panel(title) {
        ImGuiMCP::BeginDisabled(pending||capture!=nullptr);
        actions(*this);
    }
    ~SettingsPage(){ImGuiMCP::EndDisabled();}
    void toggle(const char* label,bool& setting,bool initial,const char* tip) const {
        if(check(label,setting,initial,tip))modified();
    }
    void fields(MenuGroup section,const char* heading=nullptr) const {
        if(heading)group(heading);
        for(std::size_t i=0;i<liveFloatSettings.size();++i){
            const auto& f=liveFloatSettings[i];
            if(f.group!=section)continue;
            const int precision=f.group==MenuGroup::idle?0:2;
            const auto text=menu::fieldText(f.key,f.label,f.help,menu::chinese);
            if(slider(text.label,f.value(draft),factoryNumbers[i],f.minimum,f.maximum,f.unit,text.tip,f.key,precision))modified();
        }
    }
};
void __stdcall renderFlight(){
    std::lock_guard lock(menuMutex);
    SettingsPage page("Flight");
    page.tabs({"Motion","Wingbeats","Sprint","Ground"},flightTab);
    constexpr const char* ids[]={"motion","wingbeats","sprint","ground"};
    menu::Body body(ids[flightTab]);
    if(!body.visible)return;
    switch(flightTab){
    case 0:
        page.group("Movement");
        page.toggle("Wingbeat propulsion (experimental)",draft.wingbeatPropulsion,factorySettings.wingbeatPropulsion,
            "In Free Flight, the wings angle into starts and turns, returning a little faster between downstrokes. In unarmed directional flight, posture follows speed and limbs sway with acceleration. Descend uses shallower beats and adjusts lift to control the sink rate. Manual Flight still needs a flap to accelerate. Applies to AWU dragon and feather wings in ordinary flight. Speed and Drag still apply. Turn off and save to restore the original controls.");
        page.fields(MenuGroup::movement);
        page.toggle("Control flight facing",draft.controlFlightFacing,factorySettings.controlFlightFacing,"Third-person flight with TDM. Move relative to the camera without turning toward A, D or S. Release horizontal movement to orbit the character. Off restores the original forward/diagonal assist and lets TDM handle sideways and backward facing.");
        page.fields(MenuGroup::vertical,"Vertical flight");
        page.fields(MenuGroup::glide,"Gliding");
        page.note("Hover for details. Ctrl-click a slider to type a value.");
        break;
    case 1:
        page.fields(MenuGroup::manual,"Manual wingbeats");
        page.fields(MenuGroup::automatic,"Automatic wingbeats");
        page.fields(MenuGroup::boost,"Sprint speed bonus");
        page.note("Fairy and Chaurus wings fly continuously. Hover for details.");
        menu::help("They hover at rest. Hold Jump to rise or Descend to sink. Cycle Mode, wingbeat impulse and beat costs do not apply. Descent speed controls flight, while glide fall speed controls held-Jump gliding. Set RiseSpeed in AWU Fairy.ini and restart to change it.");
        break;
    case 2:
        page.fields(MenuGroup::angles,"Climb and dive");
        if(status.empty() && !sprint::foldAnglesOrdered(draft.tuning.sprint))
            page.note("Set full fold at least 1 degree beyond the dive angle.",true);
        page.fields(MenuGroup::dive,"Dive speed");
        page.fields(MenuGroup::fold,"Wing motion");
        page.toggle("Disable sprint when armed",draft.disableSprintWhenArmed,factorySettings.disableSprintWhenArmed,"Disable armed sprint flight. Drawing a weapon also ends high-speed flight. Ground sprint is unchanged.");
        break;
    case 3: {
        page.group("Takeoff and landing");
        page.toggle("Allow flight while overencumbered",draft.tuning.allowOverencumberedFlight,factorySettings.tuning.allowOverencumberedFlight,"Skyrim's native overencumbrance check blocks player takeoff and held-Jump glide. Becoming overencumbered during either ends it normally. On permits flight regardless of carried weight. Does not change ordinary jumping, wing animations or NPC flight. Apply and Save takes effect immediately.");
        page.toggle("End flight on ground",draft.tuning.endFlightOnGround,factorySettings.tuning.endFlightOnGround,"On: supporting ground ends full flight. Off: retain flight and use Ground Contact Behavior below. Held-Jump glide, damaging collisions and other flight interruptions keep their normal exit rules.");
        page.group("Ground contact");
        ImGuiMCP::BeginDisabled(draft.tuning.endFlightOnGround);
        int mode=draft.tuning.groundWingIdle?1:0;
        const char* choices[]={menu::tr("Normal flight (automatic lift)"),menu::tr("Ground wing idle (Jump to take off)") };
        if(page.combo("When flight stays active",mode,choices,2,choices[factorySettings.tuning.groundWingIdle?1:0],
            "Normal flight keeps low automatic beats near the floor. Ground wing idle animates the wings without lift or stamina cost. Press Jump to lift off in either mode.")){
            draft.tuning.groundWingIdle=mode==1;
            modified();
        }
        page.fields(draft.tuning.groundWingIdle?MenuGroup::idle:MenuGroup::ground);
        ImGuiMCP::EndDisabled();
        if(draft.tuning.endFlightOnGround)page.note("Turn off End flight on ground to adjust ground contact.");
        break;
    }
    }
}
void __stdcall renderWingSteering(){
    std::lock_guard lock(menuMutex);
    SettingsPage page("Wing Steering");
    page.tabs({"Direction","Braking"},steeringTab);
    constexpr const char* ids[]={"direction","braking"};
    menu::Body body(ids[steeringTab]);
    if(!body.visible)return;
    switch(steeringTab){
    case 0:
        page.fields(MenuGroup::direction,"Directional poses");
        page.fields(MenuGroup::response,"Response");
        page.fields(MenuGroup::turn,"Inside and outside wings");
        break;
    case 1:
        page.fields(MenuGroup::brake,"High-speed braking");
        page.fields(MenuGroup::settle,"Final wingbeat");
        page.note("Braking affects speed and rebound, including when climbing or diving.");
        break;
    }
}
void __stdcall renderJump(){
    std::lock_guard lock(menuMutex);
    SettingsPage page("Jump");
    menu::Body body("jump");
    if(!body.visible)return;
    page.fields(MenuGroup::jump,"Ground jump");
    page.toggle("Control jump wing animations",draft.controlJumpWingAnimations,factorySettings.controlJumpWingAnimations,"Control partial jump opening and require held Jump for AWU dragon/feather airborne flutter, including falling after flight exit or stepping off a ledge. While swimming, block only wing jump-opening events; normal ascent and swimming animations stay native. Sneaking, weapon draw and casting stay native. Off restores native jump/fall wing behavior. Full flight and the separate Glide/Enabled setting are unchanged. Apply and Save takes effect immediately.");
    page.toggle("Disable AWU Sneaking Wing Animation",draft.foldWingsWhileSneaking,factorySettings.foldWingsWhileSneaking,"Disable the player's special AWU sneaking wing animation and keep the normal resting wing pose while sneaking on the ground. Applies to AWU dragon/feather wings in first or third person. Independent of Control Jump Wing Animations. Jumping, gliding, full flight and swimming take priority. Apply and Save takes effect immediately.");
    page.fields(MenuGroup::opening,"Wing opening");
    page.fields(MenuGroup::flutter,"Flutter");
}
void __stdcall renderLogging(){
    std::lock_guard lock(menuMutex);
    SettingsPage page("Logging");
    menu::Body body("logging");
    if(!body.visible)return;
    page.group("Diagnostics");
    page.toggle("Detailed logging",draft.logSamples,factorySettings.logSamples,"Off keeps initialization, compatibility checks, warnings and errors. On also records flight, wing, animation, NPC and combat details in Wingflight.log. Apply and Save takes effect immediately.");
    page.note("Enable before reproducing a problem, then turn it off after collecting Wingflight.log. Warnings and errors are always recorded.");
}
void __stdcall renderNPCFlight(){
    std::lock_guard lock(menuMutex);
    SettingsPage page("NPC Flight");
    menu::Body body("followers");
    if(!body.visible)return;
    page.group("Followers");
    page.toggle("Allow NPC flight",draft.actors.enabled,factorySettings.actors.enabled,"Allow winged NPCs following the player to take off. Off prevents new takeoffs and safely lands airborne NPCs. Does not change player flight.");
    page.toggle("Allow air combat",draft.actors.airCombat,factorySettings.actors.airCombat,"Allow already-flying followers to fight in air. Native AI chooses enemies, equipment and attacks; Wingflight moves melee fighters into reach and keeps ranged fighters at weapon range. Off safely lands them for combat. Fleeing or unavailable combat data falls back to ground combat.");
    page.fields(MenuGroup::followers);
    page.group("Temporary wings");
    page.toggle("Give wings to wingless followers",draft.actors.autoWings,factorySettings.actors.autoWings,"While you are in full flight, temporarily give following NPCs the selected AWU wings if they have no supported wings. Requires Animated Wings Ultimate and its wing providers. Existing wings take priority. No equipment or permanent abilities are added. When you stop flying or disable this option, followers land before the temporary wings are removed.");
    const auto options=followerWingOptions();
    if(options.empty()){
        page.note("Temporary wings require Animated Wings Ultimate and its wing providers.");
        return;
    }
    int selected=-1;
    const char* initialStyle=nullptr;
    std::vector<const char*> labels;
    labels.reserve(options.size());
    for(std::size_t i=0;i<options.size();++i){
        labels.push_back(options[i].name.c_str());
        if(options[i].effectID==factorySettings.actors.autoWingsEffect)initialStyle=labels.back();
        if(options[i].effectID==draft.actors.autoWingsEffect)selected=static_cast<int>(i);
    }
    ImGuiMCP::BeginDisabled(!draft.actors.enabled||!draft.actors.autoWings);
    if(page.combo("AWU wing style",selected,labels.data(),static_cast<int>(labels.size()),initialStyle,
        "Choose an installed AWU wing style for new pairs. Airborne followers keep their wings until landing.") && selected>=0){
        draft.actors.autoWingsEffect=options[selected].effectID;
        modified();
    }
    ImGuiMCP::EndDisabled();
    if(selected<0)page.note("The saved wing style is unavailable. Select an installed style.",true);
}
void __stdcall renderLowerBody(){
    std::lock_guard lock(menuMutex);
    SettingsPage page("Lower Body");
    menu::Body body("legs");
    if(!body.visible)return;
    page.group("Armed flight");
    page.toggle("Relax legs while armed",draft.legRelaxation.enabled,factorySettings.legRelaxation.enabled,"Armed full flight only. Off restores the previous fixed-leg overlay; unarmed poses are unchanged.");
    page.fields(MenuGroup::legs);
    page.group("Calves and ankles");
    page.toggle("Secondary motion",draft.legRelaxation.secondaryMotion,factorySettings.legRelaxation.secondaryMotion,"Enable damped calf/ankle inertia. Off keeps the selected thigh animation retention without procedural swing.");
    page.fields(MenuGroup::swing);
    page.note("LowerBody/Enabled is a startup setting in the INI.");
}
void __stdcall renderCollision(){
    std::lock_guard lock(menuMutex);
    SettingsPage page("Collision");
    menu::Body body("collision");
    if(!body.visible)return;
    page.group("Impact damage");
    page.toggle("Enable collision damage",draft.collision.enabled,factorySettings.collision.enabled,"Enable physical collision damage during flight. One contact episode cannot drain health repeatedly. Native falling after exiting flight is unchanged.");
    page.toggle("Damage other actors",draft.collision.damageActors,factorySettings.collision.damageActors,"Also damage directly contacted NPCs/creatures, including allies. The player remains vulnerable when this option is off.");
    page.fields(MenuGroup::impact);
    page.note("Damage depends on closing speed at contact. Menus and bat travel pause detection.");
}
void __stdcall renderAppearance(){
    const auto current=currentWingAppearance();
    std::lock_guard lock(menuMutex);
    if(current.key!=appearanceKey||current.revision!=appearanceRevision){
        if(appearanceKey!=current.key){appearanceSaved=false;appearanceStatus.clear();}
        appearanceKey=current.key;appearanceRevision=current.revision;appearanceDraft=current.values;
        appearanceEdited=false;
    }
    menu::Panel page("Wing Appearance");
    ImGuiMCP::BeginDisabled(current.key.empty()||appearancePending||pending||capture!=nullptr);
    if(page.save(appearancePending?"Saving...":appearanceSaved?"Saved":appearanceEdited?"Apply and Save *":"Apply and Save",
                 "Save only for the wings shown here. Each pair remembers its own settings.",appearanceEdited)){
        appearancePending=true;appearanceSaved=false;appearanceStatus.clear();
        const auto key=appearanceKey;const auto values=appearanceDraft;
        SKSE::GetTaskInterface()->AddTask([key,values]{
            std::string error;try{error=applyAppearanceSettings(key,values);}catch(const std::exception& e){error=e.what();}
            std::lock_guard lock(menuMutex);appearancePending=false;
            if(key==appearanceKey){
                appearanceStatus=error;
                appearanceSaved=error.empty();
                if(appearanceSaved)appearanceEdited=false;
            }
        });
    }
    ImGuiMCP::EndDisabled();
    menu::Body body("appearance");
    if(!body.visible)return;
    page.group("Current wings");
    page.note(current.key.empty()?"Equip or summon supported wings.":current.name.c_str());
    page.note(current.error.c_str(),true);
    page.note(appearanceStatus.c_str(),true);
    ImGuiMCP::BeginDisabled(current.key.empty()||appearancePending||pending||capture!=nullptr);
    page.group("Size and position");
    constexpr appearance::ProfileSettings original{};
    bool changed=page.slider("Normal size",appearanceDraft.normalScale,original.normalScale,10,200,"%",
        "Size outside flight and glide, including ordinary jumps. 100% is the original size.");
    changed|=page.slider("Flying size",appearanceDraft.flightScale,original.flightScale,10,200,"%",
        "Size during flight and held-Jump glide, including retained ground flight. The transition takes about half a second.");
    changed|=page.slider("Vertical offset",appearanceDraft.verticalOffset,original.verticalOffset,-60,60," units",
        "Move both sizes along the torso in Skyrim units. Negative values move toward the waist.");
    if(ImGuiMCP::Button(menu::tr("Restore size and position"))){appearanceDraft={};changed=true;}
    if(changed){appearanceEdited=true;appearanceSaved=false;appearanceStatus.clear();}
    ImGuiMCP::EndDisabled();
    page.note("Each pair keeps its own settings. Equip different wings to edit them here.");
}
void binding(const menu::Panel& page,const FlightControl& control,bool gamepad) {
    ImGuiMCP::PushID(control.label);
    const auto field=gamepad?control.pad:control.key;
    auto& code=draft.*field;
    const auto initial=factorySettings.*field;
    const auto name=gamepad?std::string(gamepadButtonName(code)):keyName(code);
    const auto defaultName=gamepad?std::string(gamepadButtonName(initial)):keyName(initial);
    bool unbind{};
    if(page.binding(control.label,name.c_str(),defaultName.c_str(),unbind)) {
        hotkeyWasEnabled=SKSEMenuFramework::IsHotkeyEnabled();
        SKSEMenuFramework::SetHotkeyEnabled(false);capture=field;capturingPad=gamepad;
        status=gamepad?"Press a gamepad button. Escape or Cancel Binding cancels.":"Press a key or click a mouse button. Escape cancels.";
    }
    if(unbind){code=0;modified();}
    ImGuiMCP::PopID();
}
void __stdcall renderControls() {
    std::lock_guard lock(menuMutex);
    menu::Panel page("Controls");
    ImGuiMCP::BeginDisabled(pending||capture!=nullptr);
    actions(page);
    ImGuiMCP::EndDisabled();
    if(capturingPad && ImGuiMCP::Button(menu::tr("Cancel Binding"))){endCapture();status="Binding cancelled.";}
    menu::Body body("controls");
    if(!body.visible)return;
    ImGuiMCP::BeginDisabled(pending||capture!=nullptr);
    page.group("Language");
    static bool showFontHelp{};
    if(menu::hasChineseFont)showFontHelp=false;
    int language=draft.chineseInterface?1:0;
    const char* options[]={"English",menu::hasChineseFont?menu::translate("Simplified Chinese",true):"Simplified Chinese"};
    if(page.combo("Interface language",language,options,2,options[0],
                  "Apply and Save remembers the language. Sidebar names update after restarting Skyrim.")){
        showFontHelp=language==1 && !menu::hasChineseFont;
        if(!showFontHelp){
            draft.chineseInterface=language==1;
            menu::preferChinese.store(draft.chineseInterface);
            modified();
        }
    }
    if(showFontHelp || (draft.chineseInterface&&!menu::hasChineseFont))
        page.note("Simplified Chinese needs a compatible font. Install a Chinese font pack and enable Chinese in SKSE Menu Framework, then restart Skyrim.",true);
    else if(draft.chineseInterface!=sidebarChinese)
        page.note("Apply and Save remembers the language. Sidebar names update after restarting Skyrim.");
    page.group("Keyboard and mouse");
    for(const auto& control:flightControls)binding(page,control,false);
    if(ImGuiMCP::Button(menu::tr("Default K / C / Ctrl / X"))){
        for(const auto& control:flightControls)draft.*control.key=factorySettings.*control.key;
        modified();
    }
    page.group("Gamepad");
    ImGuiMCP::PushID("pad");
    for(const auto& control:flightControls)binding(page,control,true);
    if(ImGuiMCP::Button(menu::tr("Unbind gamepad controls"))){
        for(const auto& control:flightControls)draft.*control.pad=0;
        modified();
    }
    ImGuiMCP::PopID();
    ImGuiMCP::EndDisabled();
    page.note("Sprint and tap Stunt while turning the view to roll. Turn harder to roll faster.");
    page.note("For a loop, hold Jump to glide, then pull the view past 50 degrees. Release while inverted to roll upright.");
    page.note("Select a binding to change it. Jump and Sprint follow Skyrim's controls. In a wingbeat sprint, hold Descend to dive without moving the camera. Exit Flight releases you into a fall.");
}
}
bool settingsMenuOpen() {
    if(!registered.load(std::memory_order_acquire)||!mainWindow)return false;
    const auto window=mainWindow();return window&&window->IsOpen.load();
}
void registerSettingsMenu(const Configuration& initial,ApplyMenuSettings apply,ApplyWingAppearanceSettings appearance) {
    // No import-library link: without this optional framework the INI still works.
    const auto module=GetModuleHandleW(L"SKSEMenuFramework.dll");
    if(!module){SKSE::log::info("SKSE Menu Framework is not loaded; Wingflight uses INI settings");return;}
    const char* required[]={"AddSectionItem","GetMainWindow","RegisterInpoutEvent","UnregisterInputEvent",
        "SetHotkeyEnabled","IsHotkeyEnabled","igSliderFloat","igCheckbox","igButton","igTextV","igTextWrappedV",
        "igCombo_Str_arr","igSameLine","igSeparator","igBeginDisabled","igEndDisabled","igIsItemHovered","igSetTooltipV","igPushID_Str","igPopID"};
    for(const auto name:required)if(!GetProcAddress(module,name)) {
        SKSE::log::warn("SKSE Menu Framework lacks {}; menu skipped, INI remains available",name);return;
    }
    menu::styled=menu::supportsPanel(module);
    menu::fontLookup=GetProcAddress(module,"igGetFont")&&GetProcAddress(module,"ImFont_FindGlyphNoFallback");
    menu::preferChinese.store(initial.chineseInterface);
    sidebarChinese=initial.chineseInterface && menu::fontLookup;
    if(!menu::styled)SKSE::log::info("Wingflight panel using basic menu controls");
    mainWindow=reinterpret_cast<MainWindow>(GetProcAddress(module,"GetMainWindow"));
    draft=initial;applySettings=std::move(apply);applyAppearanceSettings=std::move(appearance);
    SKSEMenuFramework::SetSection("Wingflight");
    // Menu Framework stores paths at registration and has no rename API.
    const auto add=[](const char* title,SKSEMenuFramework::Model::RenderFunction render){
        SKSEMenuFramework::AddSectionItem(menu::translate(title,sidebarChinese),render);
    };
    add("Flight",renderFlight);
    add("NPC Flight",renderNPCFlight);
    add("Wing Appearance",renderAppearance);
    add("Wing Steering",renderWingSteering);
    const bool customMenu=GetProcAddress(module,"igPushID_Int")!=nullptr;
    if(customMenu)add("Custom Wings",renderWingRegistrationMenu);
    else SKSE::log::warn("Custom Wings panel unavailable: SKSE Menu Framework lacks igPushID_Int. Registration INIs remain available");
    add("Jump",renderJump);
    add("Lower Body",renderLowerBody);
    add("Collision",renderCollision);
    add("Controls",renderControls);
    captureInput=std::make_unique<SKSEMenuFramework::Model::InputEvent>(onInput);
    registered.store(true,std::memory_order_release);
    add("Logging",renderLogging);
    SKSE::log::info("Registered Wingflight Mod Control Panel: Flight (including automatic wingbeats and stamina), NPC Flight, Wing Appearance, Wing Steering, Custom Wings available={}, Jump, Lower Body, Collision, Controls, Logging",customMenu);
}
}
