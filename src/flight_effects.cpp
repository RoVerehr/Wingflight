#include "flight_effects.hpp"
#include "flight_water.hpp"
#include "wings.hpp"
#include <RE/B/BSModelDB.h>
#include <RE/B/BSEffectShaderProperty.h>
#include <SKSE/SKSE.h>
#include <array>

namespace wingflight {
namespace {
using namespace wake;
using Point=RE::NiPoint3;
using Transform=RE::NiTransform;
bool valid(Point v){return std::isfinite(v.x)&&std::isfinite(v.y)&&std::isfinite(v.z);}
float follow(float dt,float seconds){return -std::expm1(-dt/seconds);}
Point unit(Point p){p.Unitize();return p;}
const Point up{0,0,1};

struct Piece {
    RE::NiAVObject* node{};
    RE::BSShaderProperty* shader{};
    bool visible{};
};
struct Scene {
    RE::NiPointer<RE::NiNode> root;
    std::array<Piece,pieces> parts{};
    bool unavailable{};
    void detach(){
        if(root&&root->parent)root->parent->DetachChild(root.get());
        root.reset();parts={};
    }
    // Clone only our own effect rig. Never change the model database's source.
    bool attach(RE::NiNode* parent){
        if(!parent||unavailable)return false;
        if(root&&root->parent==parent)return true;
        detach();
        RE::NiPointer<RE::NiNode> source;
        RE::BSModelDB::DBTraits::ArgsType args{};
        const auto error=RE::BSModelDB::Demand("Wingflight\\FlightEffects.nif",source,args);
        if(error!=RE::BSResource::ErrorCode::kNone||!source||source->GetChildren().size()!=pieces){
            SKSE::log::warn("Flight effects mesh unavailable: error={} count={}",static_cast<int>(error),
                source?source->GetChildren().size():0);
            unavailable=true;return false;
        }
        RE::NiPointer<RE::NiObject> copy(source->Clone());
        if(copy&&copy.get()!=source.get())root.reset(copy->AsNode());
        if(!root||root->GetChildren().size()!=pieces){
            SKSE::log::warn("Flight effects mesh did not clone");detach();unavailable=true;return false;
        }
        unsigned independent=0;
        for(std::uint16_t i=0;i<pieces;++i){
            auto* child=root->GetChildren()[i].get();
            auto* original=source->GetChildren()[i].get();
            if(!child||!original||child==original||!child->AsGeometry()||!original->AsGeometry()){
                SKSE::log::warn("Flight effects invalid slot {}",i);detach();unavailable=true;return false;
            }
            auto* shader=child->AsGeometry()->GetGeometryRuntimeData().shaderProperty.get();
            auto* base=original->AsGeometry()->GetGeometryRuntimeData().shaderProperty.get();
            // BSModelDB clones can share their shader or the underlying material.
            // Keep the geometry and GPU buffers from Clone, and isolate the small
            // untextured effect properties before animating their alpha.
            if(base&&shader&&shader->material&&shader==base){
                RE::NiPointer<RE::NiObject> property;
                base->CreateDeepCopy(property);
                if(property&&property.get()!=base&&property->GetRTTI()==base->GetRTTI()){
                    auto* local=static_cast<RE::BSShaderProperty*>(property.get());
                    if(local->material){
                        child->AsGeometry()->GetGeometryRuntimeData().shaderProperty.reset(local);
                        shader=local;
                    }
                }
            }
            if(shader&&base&&shader!=base&&base->material&&shader->material==base->material){
                shader->SetMaterial(base->material,true);
            }
            if(i==0&&shader&&base)SKSE::log::info("Flight effects property: shared={} materialShared={} type={}",
                shader==base,shader->material==base->material,shader->material?static_cast<int>(shader->material->GetType()):-1);
            if(!shader||!base||shader==base||!shader->material||shader->material==base->material||
                shader->material->GetType()!=RE::BSShaderMaterial::Type::kEffect)shader=nullptr;
            if(shader){
                shader->SetupGeometry(child->AsGeometry());
                ++independent;
            }
            parts[i]={child,shader,false};
            child->SetAppCulled(true);
        }
        parent->AttachChild(root.get(),true);
        if(root->parent!=parent){detach();return false;}
        SKSE::log::info("Flight effects attached: {} shapes, {} private materials",pieces,independent);
        return true;
    }
    void draw(unsigned slot,Point pos,RE::NiMatrix3 basis,float size,float opacity){
        auto& p=parts[slot];
        if(!valid(pos)||!(size>.005f&&size<550&&opacity>.004f))return;
        p.visible=true;
        p.node->local=Transform{};
        p.node->local.translate=pos;
        p.node->local.rotate=basis;
        p.node->local.scale=size;
        if(p.shader)p.shader->SetMaterialAlpha(std::min(1.f,opacity));
        p.node->SetAppCulled(false);
    }
    void present(Point origin){
        // All child translations are world-space until the final conversion.
        // Keep the bound near the actor, even for culled slots.
        Transform anchor;anchor.translate=origin;
        root->local=root->parent->world.Invert()*anchor;
        for(auto& p:parts){
            if(p.visible)p.node->local.translate-=origin;
            else{p.node->SetAppCulled(true);p.node->local.translate={0,0,0};}
            p.visible=false;
        }
        RE::NiUpdateData update{};
        update.flags.set(RE::NiUpdateData::Flag::kDirty);
        root->Update(update);
    }
};
struct Sample {Point pos{};float intensity{};};
struct Stream {
    std::array<Sample,segments> history{};
    Sample previous{};
    float elapsed{};
    bool primed{};
    void add(Sample now,float dt){
        if(!primed||now.pos.GetSquaredDistance(previous.pos)>240*240){
            history.fill({now.pos,0});elapsed=0;primed=true;previous=now;
        }
        elapsed+=dt;
        while(elapsed>=interval){
            elapsed-=interval;
            std::move_backward(history.begin(),history.end()-1,history.end());
            const float t=std::clamp(elapsed/dt,0.f,1.f);
            history[0]={now.pos+(previous.pos-now.pos)*t,std::lerp(now.intensity,previous.intensity,t)};
        }
        previous=now;
    }
};
struct Impact {
    Point contact{},drift{},outward{};
    float power{},age{},angle{};
    Point edge(float side)const{
        return contact+outward*(side*(5.f+age*(109.f+49.f*power)))+up*(1.72f+.45f*std::sin(angle));
    }
};
struct Water {
    std::array<Impact,rings> drops{};
    float lastHeight{-999},lastPower{};
    void emit(Point surface,float amount,Point direction,Point outward,float angle){
        std::move_backward(drops.begin(),drops.end()-1,drops.end());
        drops[0]={surface,direction,outward,amount,0,angle};
    }
};
struct Effects {
    Scene scene;
    Stream trails[2];
    Water water[3];
    Point previous{},velocity{};
    float idle{};
    float turn{},load{},delay{},report{};
    unsigned seed{};
    bool tracking{};
    void reset(){
        scene.detach();
        trails[0]={};trails[1]={};
        for(auto& w:water)w={};
        tracking=false;turn=load=delay=report=idle=0;
    }
    void trail(unsigned side,Point eye){
        const auto& s=trails[side];
        if(!s.primed)return;
        Sample head=s.previous;
        for(unsigned i=0;i<segments;++i){
            auto tail=s.history[i];
            const float age=(i*interval+s.elapsed)/(interval*segments);
            tail.pos.z+=age*age*9;
            const auto line=tail.pos-head.pos;
            const float length=line.Length();
            const float strength=std::min(head.intensity,tail.intensity)*(1-ramp(age));
            if(strength>.018f&&length>1.f&&length<160.f){
                const auto y=line/length;
                const auto x=unit(y.Cross(eye-head.pos));
                if(x.SqrLength()>.8f){
                    auto basis=RE::NiMatrix3(x,y,x.Cross(y)).Transpose();
                    scene.draw(side*segments+i,head.pos,basis,length,.75f*strength);
                }
            }
            head=tail;
        }
    }
    void surface(unsigned source,Point eye,float dt){
        auto& w=water[source];
        for(auto& d:w.drops)d.age=std::min(1.f,d.age+dt);
        for(unsigned i=0;i<rings;++i){
            const auto& d=w.drops[i];
            if(d.power<.012f||d.age>.82f)continue;
            const float a=d.age;
            // Only join consecutive contacts on the same surface. Old waves
            // widen in world space, independently of the current heading.
            if(i+1<rings){
                const auto& older=w.drops[i+1];
                if(older.power>0&&older.age-a<.165f&&std::abs(older.contact.z-d.contact.z)<4.f){
                    for(unsigned side=0;side<2;++side){
                        const float sign=side?1.f:-1.f;
                        const Point start=d.edge(sign),line=older.edge(sign)-start;
                        const float length=line.Length();
                        if(!(length>5.f&&length<160.f))continue;
                        const auto y=line/length,x=unit(y.Cross(up));
                        const auto basis=RE::NiMatrix3(x,y,x.Cross(y)).Transpose();
                        const float fade=1-ramp(a/.79f);
                        scene.draw(segments*2+2*(source*rings+i)+side,start,basis,length,
                            .67f*std::sqrt(d.power*older.power)*fade);
                    }
                }
            }
            auto pos=d.contact+up*1.55f;
            if(i>=puffs||a>.51f)continue;
            // World-space droplets keep part of the horizontal speed and
            // follow a short ballistic arc. The mist widens as it dissipates.
            const float above=std::max(0.f,(158.f+66.f*d.power)*a-440*a*a);
            pos+=d.drift*a+up*(above*(.28f+.72f*d.power));
            const auto front=unit(eye-pos),right=unit(up.Cross(front));
            if(right.SqrLength()<.8f)continue;
            const auto facing=RE::NiMatrix3(right,front.Cross(right),front).Transpose();
            scene.draw(segments*2+6*rings+source*puffs+i,pos,facing,
                (17.f+89.f*a)*(.59f+.88f*d.power),std::sqrt(d.power)*(1-ramp(a/.51f)));
        }
    }
};
Effects fx;
}
void resetFlightEffects(){fx.reset();}

void updateFlightEffects(RE::PlayerCharacter* player,Wings& wings,float dt,float cruise,
                         float vx,float vy,float vz,float fold,float glide,bool logging){
    auto* body=player?player->Get3D(false):nullptr;
    auto* cam=RE::PlayerCamera::GetSingleton();
    auto* tes=RE::TES::GetSingleton();
    const Point v{vx,vy,vz};
    if(!body||!tes||!tes->objRoot||!cam||!cam->cameraRoot||!cam->IsInThirdPerson()||
       !valid(v)||!(dt>0&&dt<=.1f&&cruise>.1f)){
        fx.reset();wings.updateAirflow(0,0,0,0,0);return;
    }
    const auto origin=player->GetPosition();
    const auto eye=cam->cameraRoot->world.translate;
    if(!valid(origin)||!valid(eye)){fx.reset();return;}
    if(fx.tracking&&origin.GetSquaredDistance(fx.previous)>500*500)fx.reset();
    if(!fx.tracking){fx.velocity=v;fx.tracking=true;}
    const float ratio=v.Length()/cruise;
    const float planar=std::hypot(vx,vy);
    const float lateral=(fx.velocity.y*vx-fx.velocity.x*vy)/std::max(1.f,planar*planar);
    const float turn=planar>2.f?std::clamp(lateral/(1.32f*dt),-1.f,1.f):0;
    const float load=std::clamp((vz-fx.velocity.z)/(10*dt),-1.f,1.f);
    fx.turn+=(turn-fx.turn)*follow(dt,.115f);
    fx.load+=(load-fx.load)*follow(dt,.155f);
    fx.velocity=v;fx.previous=origin;
    wings.updateAirflow(dt,ratio,fx.turn,fx.load,1);

    // No scene work while stationary once the last wake has dispersed.
    fx.idle=(planar>2.8f||glide>.01f)?0.f:std::min(2.f,fx.idle+dt);
    if(fx.idle>1.10f)return;
    if(!fx.scene.attach(body->parent))return;
    Point tips[2]{};
    bool found[2]{};
    // Distal phalanx -> membrane apex in the AWU dragon bind frame.
    for(unsigned i=0;i<2;++i){
        const auto* bone=body->GetObjectByName(i?"NPC RFinger22":"NPC LFinger22");
        if(!bone)continue;
        tips[i]=bone->world*(i?Point{-62.975f,6.741f,-3.151f}:Point{-62.734f,-6.674f,-3.233f});
        found[i]=valid(tips[i])&&tips[i].GetSquaredDistance(origin)<850*850;
    }
    const float span=found[0]&&found[1]?tips[0].GetDistance(tips[1])/70.f:0.f;
    const float airPower=wake::air(ratio,fx.turn,fx.load,fold,span,glide);
    for(unsigned i=0;i<2;++i){
        if(found[i])fx.trails[i].add({tips[i],airPower},dt);
        else fx.trails[i]={};
        fx.trail(i,eye);
    }
    fx.delay-=dt;
    if(fx.delay<=0){
        fx.delay=std::max(0.f,fx.delay+.05f);
        const auto* pelvis=body->GetObjectByName("NPC Pelvis [Pelv]");
        Point center=pelvis?pelvis->world.translate:origin;
        // The collision origin sits below the prone torso. Sample the lower
        // edge of the pressure footprint rather than the spine centre.
        center.z=std::min(center.z,origin.z+18.f);
        const auto forward=unit(Point{vx,vy,0});
        for(unsigned i=0;i<3;++i){
            auto& w=fx.water[i];
            const auto at=i==2?center:tips[i];
            const bool enabled=planar>2.8f&&(i==2||found[i])&&valid(at);
            const auto surface=enabled?flightWaterHeight(player,at):std::nullopt;
            w.lastHeight=surface?(at.z-*surface)/70.f:-999.f;
            w.lastPower=surface?wake::skim(planar,w.lastHeight,i==2):0;
            if(!surface||w.lastPower<.025f||w.drops[0].age<.070f)continue;
            float phase=static_cast<float>(++fx.seed%144)*2.399963f;
            const float side=i==2?std::sin(phase):i?1.f:-1.f;
            Point drift=forward*std::min(210.f,planar*10.f)+Point{forward.y,-forward.x,0}*(side*66.f);
            w.emit({at.x,at.y,*surface},w.lastPower,drift,{forward.y,-forward.x,0},phase);
        }
    }
    for(unsigned i=0;i<3;++i)fx.surface(i,eye,dt);
    fx.scene.present(origin);
    if(logging&&(fx.report-=dt)<=0){
        fx.report=.10f;
        for(unsigned slot:{1U,32U,52U,72U,92U,99U,106U}){
            const auto& p=fx.scene.parts[slot];
            if(p.node->GetAppCulled())continue;
            const auto* shape=p.node->AsGeometry();
            const auto& info=shape->GetGeometryRuntimeData();
            const auto& pos=p.node->world.translate;
            auto* property=info.shaderProperty.get();
            SKSE::log::debug("Flight effects slot={} position=({:.0f},{:.0f},{:.0f}) radius={:.1f} render={} accumulated={} alpha={:.2f}",
                slot,pos.x,pos.y,pos.z,p.node->worldBound.radius,info.rendererData!=nullptr,property?property->lastAccumulatedFrameCount:0,
                property?property->QMaterialAlpha():0.f);
        }
        SKSE::log::debug("Flight effects: z={:.1f} speed={:.2f} span={:.2f} bank={:.2f} load={:.2f} glide={:.2f} air={:.3f} above=({:.2f},{:.2f},{:.2f}) spray=({:.2f},{:.2f},{:.2f})",
            origin.z,planar,span,fx.turn,fx.load,glide,airPower,fx.water[0].lastHeight,fx.water[1].lastHeight,fx.water[2].lastHeight,
            fx.water[0].lastPower,fx.water[1].lastPower,fx.water[2].lastPower);
    }
}
}
