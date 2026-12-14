#pragma once
#include "yaw_policy.hpp"
#include "diagnostics.hpp"
#include "runtime_callable.hpp"
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <Windows.h>
#include <MinHook.h>
#include <intrin.h>
namespace wingflight {
// Public V2 ABI declarations only; published by ersh for other mods.
// https://github.com/ersh1/TrueDirectionalMovement/blob/57b913ae17fed857c9e281799174898cd66a3e82/src/TrueDirectionalMovementAPI.h
class TdmYawAPI {
public:
    virtual unsigned long GetTDMThreadId() const noexcept=0;
    virtual bool GetDirectionalMovementState() const noexcept=0;
    virtual bool GetTargetLockState() const noexcept=0;
    virtual RE::ActorHandle GetCurrentTarget() const noexcept=0;
    virtual YawResult RequestDisableDirectionalMovement(SKSE::PluginHandle) noexcept=0;
    virtual YawResult RequestDisableHeadtracking(SKSE::PluginHandle) noexcept=0;
    virtual SKSE::PluginHandle GetDisableDirectionalMovementOwner() const noexcept=0;
    virtual SKSE::PluginHandle GetDisableHeadtrackingOwner() const noexcept=0;
    virtual YawResult ReleaseDisableDirectionalMovement(SKSE::PluginHandle) noexcept=0;
    virtual YawResult ReleaseDisableHeadtracking(SKSE::PluginHandle) noexcept=0;
    virtual YawResult RequestYawControl(SKSE::PluginHandle,float) noexcept=0;
    virtual YawResult SetPlayerYaw(SKSE::PluginHandle,float) noexcept=0;
    virtual YawResult ReleaseYawControl(SKSE::PluginHandle) noexcept=0;
};
class FlightFacing {
public:
    void initialize() {
        const auto module=GetModuleHandleW(L"TrueDirectionalMovement.dll");
        if(!module)return;
        using Request=void*(*)(std::uint8_t);
        const auto request=reinterpret_cast<Request>(GetProcAddress(module,"RequestPluginAPI"));
        api_=request?static_cast<TdmYawAPI*>(request(1)):nullptr; // V2 = 1
        SKSE::log::info("Optional TDM yaw interface available={}",api_!=nullptr);
    }
    bool active() const { return lease_.owned; }
    bool targetLocked() const { return api_ && api_->GetTargetLockState(); }
    void release() { hoverHeading_.reset();if(api_)lease_.release(*api_,SKSE::GetPluginHandle()); }
    void enableFreeClimbHandoff(HMODULE module) {
        if(!api_||!module||previousYawRequest_)return;
        // Public V2 ABI: ReleaseDisableHeadtracking precedes RequestYawControl.
        constexpr std::size_t requestYawSlot=10;
        const auto table=*reinterpret_cast<const std::uintptr_t* const*>(api_);
        const auto address=table[requestYawSlot];
        if(!runtime::executableMemory(address))return;
        const auto status=MH_Initialize();
        if(status!=MH_OK&&status!=MH_ERROR_ALREADY_INITIALIZED)return;
        const auto target=reinterpret_cast<void*>(address);
        auto result=MH_CreateHook(target,reinterpret_cast<void*>(&requestYaw),reinterpret_cast<void**>(&previousYawRequest_));
        if(result==MH_OK){
            freeClimbModule_=module;
            facingOwner_=this;
            result=MH_EnableHook(target);
            if(result!=MH_OK){MH_RemoveHook(target);previousYawRequest_=nullptr;}
        }
        SKSE::log::info("FreeClimb TDM yaw handoff: available={} status={}",result==MH_OK,static_cast<int>(result));
    }
    void update(RE::PlayerCharacter* player,FlightFacingRequest request,float dt,float response) {
        if(!api_)return; // Native rotation remains untouched without TDM.
        const auto camera=RE::PlayerCamera::GetSingleton();
        if(request.mode==FlightFacingMode::native || !camera || !camera->IsInThirdPerson() || api_->GetTargetLockState()) {release();return;}
        if(!onGameThread()){
            diagnostic::report("tdm.off-game-thread","skip yaw update",api_,{},GetCurrentThreadId());return;}
        const auto previous=lease_.last;const bool wasOwned=lease_.owned;
        if(lease_.acquire(*api_,SKSE::GetPluginHandle())) {
            const float current=player->GetAngleZ();
            const float target=hoverHeading_.target(request,current);
            if(!lease_.set(*api_,SKSE::GetPluginHandle(),facingYaw(current,target,dt,response)))hoverHeading_.reset();
        }
        if(previous!=lease_.last || wasOwned!=lease_.owned) {
            SKSE::log::debug("TDM flight facing: owned={} result={}",lease_.owned,static_cast<unsigned>(lease_.last));
        }
    }
private:
    // TDM V2 reports the thread that constructed its API singleton. Under SKSE
    // that can be a loader thread that has already exited by the first frame.
    static bool onGameThread() {
        const auto main=RE::Main::GetSingleton();
        return main && GetCurrentThreadId()==main->threadID;
    }
    static YawResult requestYaw(TdmYawAPI* api,SKSE::PluginHandle handle,float yaw) noexcept {
        const auto* caller=_ReturnAddress();
        if(facingOwner_->active()&&handle!=SKSE::GetPluginHandle()&&onGameThread()){
            MEMORY_BASIC_INFORMATION image{};
            if(VirtualQuery(caller,&image,sizeof(image))&&image.AllocationBase==freeClimbModule_){
                facingOwner_->release();
            }
        }
        return previousYawRequest_(api,handle,yaw);
    }
    using YawRequest=YawResult(*)(TdmYawAPI*,SKSE::PluginHandle,float);
    static inline YawRequest previousYawRequest_{};
    static inline HMODULE freeClimbModule_{};
    static inline FlightFacing* facingOwner_{};
    TdmYawAPI* api_{};
    YawLease lease_;
    HoverHeading hoverHeading_;
};
}
