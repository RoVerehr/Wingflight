#include "registered_wings.hpp"
#include <SKSE/SKSE.h>
#include <algorithm>
#include <mutex>
#include "menu_panel.hpp"

namespace wingflight {
namespace {
std::mutex channelMenuMutex;
std::vector<WingCandidate> candidates;
std::vector<WingProfile> saved;
WingCandidate selected;
bool selectedValid{},scannerSelection{},busy{};
std::string message="Equip or summon your wings, then scan. Saved rules also apply to NPCs.";
void scan(){
    busy=true;message="Scanning worn equipment and active effect models...";
    SKSE::GetTaskInterface()->AddTask([]{
        auto found=scanWingCandidates(RE::PlayerCharacter::GetSingleton());auto rules=wingRegistrationProfiles();
        std::lock_guard lock(channelMenuMutex);candidates=std::move(found);saved=std::move(rules);busy=false;
        std::erase_if(candidates,[](const auto& c){return !c.compatible;});
        if(scannerSelection){selectedValid=false;scannerSelection=false;}
        message=candidates.empty()?"No compatible wing models found. Invisible wings require a manually written INI.":"Select a model and choose a template, then save the registration.";
    });
}
void saveSelected(){
    auto& p=selected.profile;
    const auto& q=p.wingPose;
    if(!channel::valid(q))message="Animation settings are invalid. The rotation axis must not be zero.";
    else{busy=true;const auto candidate=p;const bool fromScanner=scannerSelection;
        SKSE::GetTaskInterface()->AddTask([candidate,fromScanner]{const auto error=saveWingRegistration(candidate,fromScanner);auto rules=wingRegistrationProfiles();
            std::lock_guard lock(channelMenuMutex);saved=std::move(rules);busy=false;message=error.empty()?"Saved. The same rule now applies to the player and NPCs; unequipping keeps the INI.":error;
            if(error.empty()){scannerSelection=false;for(const auto& rule:saved)if(rule.plugin==candidate.plugin&&rule.effectIDs==candidate.effectIDs&&rule.armorIDs==candidate.armorIDs){selected.profile=rule;break;}}
        });}
}
void editProfile(const menu::Panel& page){
    auto& p=selected.profile;
    auto& q=p.wingPose;
    auto original=channel::defaults(p.wingTemplate);
    auto slider=[&](const char* name,float& value,float initial,float min,float max,const char* unit="",const char* tip=nullptr){
        return page.slider(name,value,initial,min,max,unit,tip,nullptr,3);
    };
    const auto pairs=[&](bool amplitude){
        const auto count=std::min<std::size_t>(std::max<std::size_t>({p.leftRoots.size(),static_cast<std::size_t>(selected.pairs),1}),channel::PoseSettings::maxPairs);
        if(count<2)return;
        page.group("Wing pairs");
        for(unsigned i=0;i<count;++i){
            ImGuiMCP::PushID(static_cast<int>(i)+2000);
            if(i<p.leftRoots.size()&&i<p.rightRoots.size())ImGuiMCP::TextWrapped(menu::tr("Pair %u: %s / %s"),i+1,p.leftRoots[i].c_str(),p.rightRoots[i].c_str());
            else ImGuiMCP::Text(menu::tr("Pair %u"),i+1);
            slider("Delay",q.pairDelaySeconds[i],original.pairDelaySeconds[i],0,.5f," s","Stagger the same wingbeat across pairs.");
            if(amplitude)slider("Amplitude",q.pairScale[i],original.pairScale[i],0,2,"x","Scale the whole motion of this pair.");
            ImGuiMCP::PopID();
        }
    };
    page.group("Selected wings");
    ImGuiMCP::TextWrapped("%s",selected.name.c_str());
    using enum channel::Template;
    if(p.wingTemplate==invisible){
        page.note("Invisible wings use an INI rule without a wing model or bone animation.");
        page.check("Continuous flight",p.continuousFlight,WingProfile{}.continuousFlight,
            "Hold altitude without wingbeats or wingbeat sounds. Hold Jump to climb and Descend to lower. Off uses ordinary wingbeats.");
    }else{
        page.group("Animation template");
        for(auto kind:{authored,awu,fairy,vampireLord}){
            const char* name=channel::templateName(kind);
            if(kind!=authored)page.nextTo(name);
            if(page.choice(name,p.wingTemplate==kind)){
                p.wingTemplate=kind;
                original=channel::defaults(kind);
                p.wingPose=original;
                p.continuousFlight=kind==fairy;
            }
            menu::help("Selecting a template resets its animation parameters to the template defaults.");
        }
        ImGuiMCP::TextWrapped(menu::tr("Current template: %s"),menu::tr(channel::templateName(p.wingTemplate)));
        slider("Whole wing tilt",q.forwardTiltDegrees,original.forwardTiltDegrees,-180,180," deg",
            "Positive tilts both wings forward and negative tilts them back, relative to the pose captured at binding.");
        if(p.wingTemplate==authored){
            page.group("Model sequences");
            ImGuiMCP::TextWrapped(menu::tr("Power: %s | Fast: %s | Spread: %s"),p.flapSequence.c_str(),p.glideSequence.empty()?menu::tr("(power)"):p.glideSequence.c_str(),p.spreadSequence.empty()?menu::tr("(fast)"):p.spreadSequence.c_str());
            menu::help("Set PowerSequence, FastSequence and SpreadSequence under [Model] in the INI. Missing authored motion falls back to procedural AWU wingbeats.");
            if(!selected.authored && scannerSelection)page.note("No matching sequences found. This model will use procedural AWU wingbeats.",true);
            page.group("Sequence shaping");
            slider("Wingbeat amplitude",q.authoredAmplitude,original.authoredAmplitude,0,2,"x","Scale the whole sequence around its average pose. 1 plays it unchanged.");
            slider("Lowered depth",q.authoredDepthDegrees,original.authoredDepthDegrees,-60,60," deg","Turn the wings down at the bottom of the power stroke. The raised pose stays unchanged.");
            slider("Inward curl",q.authoredCurlDegrees,original.authoredCurlDegrees,-90,90," deg","Bend the lowered wing toward the body. Negative values bend away.");
            pairs(false);
        }else{
            page.group("Wingbeat");
            slider("Raised angle",q.upDegrees,original.upDegrees,-180,180," deg");
            slider("Lowered angle",q.downDegrees,original.downDegrees,-180,180," deg");
            slider("Gliding angle",q.spreadDegrees,original.spreadDegrees,-180,180," deg","Used for gliding or descending with spread wings. Fairy uses its continuous cycle.");
            slider("Fast amplitude",q.fastAmplitude,original.fastAmplitude,0,2,"x");
            slider("Flutter angle",q.flutterDegrees,original.flutterDegrees,0,60," deg","Sway to either side of the gliding angle.");
            slider("Flutter period",q.flutterPeriod,original.flutterPeriod,.04f,10," s","One full sway cycle, or a full wingbeat cycle for Fairy. Shorter is faster.");
            page.group("Flexibility");
            slider("Wing flexibility",q.flowStrength,original.flowStrength,0,1,"","Bend from root to tip in time with the wingbeat. Zero uses individual joint settings.");
            slider("Root-to-tip delay",q.tipDelaySeconds,original.tipDelaySeconds,0,.5f," s","Time for the movement to travel along the entire wing.");
            if(q.flowStrength<=0){
                slider("Joint amplitude",q.jointFactor,original.jointFactor,0,1,"x");
                slider("Joint delay",q.jointDelay,original.jointDelay,0,.5f," s");
            }
            if(p.wingTemplate!=fairy){
                page.group("Wingbeat articulation");
                slider("Raised fold",q.foldDegrees,original.foldDegrees,-180,180," deg","Curl the raised wing. Recovery folds it again.");
                slider("Fold position",q.foldCenter,original.foldCenter,.1f,.9f,"","0 is the root and 1 is the wingtip.");
                slider("Lowered bend",q.strokeBendDegrees,original.strokeBendDegrees,-180,180," deg","Bend the middle of the wing on the downstroke. Negative values reverse the bend.");
                slider("Bend position",q.strokeBendCenter,original.strokeBendCenter,.1f,.9f,"","0 is the root and 1 is the wingtip.");
                slider("Feather trail",q.featherDegrees,original.featherDegrees,-90,90," deg","Feathers stay open on the downstroke and trail during recovery.");
                slider("Lowered pause",q.bottomHold,original.bottomHold,0,.45f," cycles","Hold the lowered pose before recovery. Lift and sound timing stay unchanged.");
                pairs(true);
            }
            page.group("Rotation axis");
            if(!q.axisDegrees)q.axisDegrees=channel::axisAngles(q.axis);
            auto& direction=*q.axisDegrees;
            const auto originalDirection=channel::storedAxisAngles(original);
            bool axisChanged=slider("Axis heading",direction[0],originalDirection[0],-180,180," deg","With zero tilt, 0 flaps up and down and 90 uses the sideways axis.");
            axisChanged|=slider("Axis tilt",direction[1],originalDirection[1],-90,90," deg","90 uses the vertical axis. Directions follow the wing attachment and torso.");
            if(axisChanged)channel::setAxisAngles(q,direction[0],direction[1]);
        }
        page.group("Blending");
        if(p.wingTemplate!=authored)slider("Original sway",q.nativeSwayWeight,original.nativeSwayWeight,0,1);
        slider("Pose blend",q.blendSeconds,original.blendSeconds,.02f,3," s","Smooth takeover, release and settings changes without reducing wingbeat amplitude.");
    }
    if(p.continuousFlight)slider("Ascent speed",p.continuousRiseSpeed,WingProfile{}.continuousRiseSpeed,.1f,20," m/s");
}
}
void renderWingRegistrationMenu(){
    std::lock_guard lock(channelMenuMutex);
    menu::Panel page("Custom Wings");
    if(selectedValid){
        ImGuiMCP::BeginDisabled(busy||!selected.compatible);
        if(page.save("Save registration","Apply and save the selected registration for the player and NPCs."))saveSelected();
        ImGuiMCP::EndDisabled();
    }
    page.note(message.c_str());
    menu::Body body("registrations");
    if(!body.visible)return;
    ImGuiMCP::BeginDisabled(busy);
    if(page.choice("Find Current Wings"))scan();
    menu::help("Scanning does not change models or grant flight. Saved INIs remain after unequipping.");
    page.nextTo("Reload Registration INIs");
    if(page.choice("Reload Registration INIs")){
        busy=true;
        SKSE::GetTaskInterface()->AddTask([]{loadWingRegistrations();auto rules=wingRegistrationProfiles();std::lock_guard lock(channelMenuMutex);saved=std::move(rules);busy=false;message="Registration INIs reloaded. Existing bindings are revalidated.";});
    }
    if(!candidates.empty())page.group("Compatible wing models");
    unsigned hidden{};
    for(unsigned i=0;i<candidates.size();++i){auto& c=candidates[i];
        // Models that cannot be registered (clothing physics, static meshes) are not offered.
        if(!c.compatible){++hidden;continue;}
        ImGuiMCP::PushID(static_cast<int>(i));
        const auto label=c.name+" ("+c.profile.plugin+")";
        if(page.choice(label.c_str())){selected=c;selectedValid=true;scannerSelection=true;}
        ImGuiMCP::TextWrapped(menu::tr("%u bones, %u pairs | %s"),c.bones,c.pairs,menu::tr(c.reason.c_str()));ImGuiMCP::PopID();
    }
    if(hidden)ImGuiMCP::TextWrapped(menu::tr("%u other worn or attached models are not registrable wings (clothing physics, static or unskinned meshes) and are not listed."),hidden);
    page.group("Saved registrations");
    if(saved.empty())saved=wingRegistrationProfiles();
    if(saved.empty())page.note("No saved registrations.");
    for(unsigned i=0;i<saved.size();++i){ImGuiMCP::PushID(static_cast<int>(i)+1000);
        const auto label=saved[i].id+" ["+menu::tr(channel::templateName(saved[i].wingTemplate))+"]";
        if(page.choice(label.c_str())){selected={};selected.profile=saved[i];selected.name=saved[i].id;selected.compatible=true;selectedValid=true;scannerSelection=false;}
        ImGuiMCP::PopID();
    }
    if(selectedValid){
        ImGuiMCP::BeginDisabled(!selected.compatible);
        editProfile(page);
        ImGuiMCP::EndDisabled();
    }
    ImGuiMCP::EndDisabled();
}
}
