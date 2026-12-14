#pragma once
#include "flight_direction.hpp"
#include "lower_body_policy.hpp"
#include <algorithm>
#include <cmath>

namespace wingflight::pose {
// Measured horizontal travel drives the unarmed pose. Keep vertical hover
// velocity and the animation clock out of the limb response.
class TravelPose {
    struct Plane {
        float x{},y{};
        float length() const {return std::hypot(x,y);}
        Plane scale(float f)const{return {x*f,y*f};}
        Plane operator+(Plane b)const{return {x+b.x,y+b.y};}
        Plane operator-(Plane b)const{return {x-b.x,y-b.y};}
        Plane bounded()const{return scale(1.f/std::max(1.f,length()));}
        void follow(Plane target,float dt,float seconds){
            *this=*this+(target-*this).scale(-std::expm1(-dt/seconds));
        }
    };
public:
    void reset(){*this={};}
    bool active()const{return active_;}
    float weight()const{return std::min(1.f,lean_.length());}
    DirectionPair direction()const{return flightDirection(lean_.x,lean_.y);}

    void update(float dt,float right,float forward,float yaw,TravelInput input){
        if(!(input.cruiseSpeed>0)||!std::isfinite(input.cruiseSpeed)||!std::isfinite(right)||
           !std::isfinite(forward)||!std::isfinite(yaw)||!std::isfinite(input.right)||
           !std::isfinite(input.forward)||!std::isfinite(dt)||dt<0||dt>.1f){reset();return;}
        if(dt==0)return;
        const Plane stick=Plane{input.right,input.forward}.bounded();
        const Plane travel=Plane{right/input.cruiseSpeed,forward/input.cruiseSpeed}.bounded();
        const float v=travel.length();
        // The input leads by at most 14%. Fade toward the authored cruise
        // near full speed, gently flattening the small ripple between beats.
        const float amount=v*v*(3.f-2.f*v);
        const Plane target=stick.scale(.14f)+travel.scale(.86f*amount/std::max(v,.0001f));
        lean_.follow(target,dt,.085f);

        // Two low-pass velocity samples in world space measure a recent
        // change in velocity without differentiating individual noisy frames.
        // A stationary camera orbit or a yaw change alone adds no impulse.
        const float s=std::sin(yaw),c=std::cos(yaw);
        const Plane world{right*c+forward*s,forward*c-right*s};
        if(!active_){fast_=slow_=world;active_=true;}
        fast_.follow(world,dt,.055f);
        slow_.follow(world,dt,.245f);
        const Plane drive=(fast_-slow_).scale(1.f/2.6f).bounded();
        arms_.follow(drive,dt,.06f);
        legs_.follow(drive,dt,.10f);
        armSwing_=rotation(arms_,s,c,4.2f);
        legSwing_=rotation(legs_,s,c,3.2f);
    }
    enum class Limb { none, arm, leg };
    static Limb limb(std::string_view name){
        if(name=="NPC L UpperArm [LUar]"||name=="NPC R UpperArm [RUar]")return Limb::arm;
        if(name=="NPC L Thigh [LThg]"||name=="NPC R Thigh [RThg]")return Limb::leg;
        return Limb::none;
    }
    legs::Quaternion swing(Limb limb,legs::Quaternion parent,legs::Quaternion local)const{
        if(!active_||limb==Limb::none)return local;
        const auto offset=limb==Limb::arm?armSwing_:legSwing_;
        const legs::Quaternion inverse{-parent.x,-parent.y,-parent.z,parent.w};
        // Apply the same actor-space rotation on both sides, even when the
        // authored left and right limb axes are mirrored.
        return legs::multiply(legs::multiply(inverse,offset),legs::multiply(parent,local));
    }
private:
    static legs::Quaternion rotation(Plane drive,float s,float c,float degrees){
        const float right=drive.x*c-drive.y*s,forward=drive.x*s+drive.y*c;
        const float n=drive.length();
        if(n<.0001f)return {};
        const float half=degrees*.00872664626f*n;
        const float k=std::sin(half)/n;
        // A hanging limb trails acceleration and swings ahead as speed falls.
        return {-forward*k,right*k,0,std::cos(half)};
    }
    Plane lean_,fast_,slow_,arms_,legs_;
    legs::Quaternion armSwing_,legSwing_;
    bool active_{};
};
}
