#include "flight_water.hpp"
#include <RE/Skyrim.h>

namespace wingflight {
std::optional<float> flightWaterHeight(RE::Actor* player,const RE::NiPoint3& world){
    if(!player||!std::isfinite(world.x)||!std::isfinite(world.y)||!std::isfinite(world.z))
        return std::nullopt;
    auto* parent=player->GetParentCell();
    auto* tes=RE::TES::GetSingleton();
    if(!parent||!tes)return std::nullopt;

    // A banked wing can cross a cell boundary while the actor is still on
    // shore. Never borrow the actor's cached water level for another point.
    const bool exterior=parent->IsExteriorCell();
    auto* cell=exterior?tes->GetCell(world):parent;
    if(!cell||!cell->IsAttached())return std::nullopt;
    if(exterior&&(cell->IsInteriorCell()||cell->GetRuntimeData().worldSpace!=parent->GetRuntimeData().worldSpace))
        return std::nullopt;
    float water=-RE::NI_INFINITY;
    if(!cell->GetWaterHeight(world,water))water=cell->GetExteriorWaterHeight();
    if(!waterProbe::withinReach(world.z,water))return std::nullopt;

    std::optional<float> terrain;
    float land{};
    if(exterior&&tes->GetLandHeight(world,land))terrain=land;
    const auto column=waterProbe::column(world.z,player->GetPositionZ(),water,terrain);
    if(!column)return std::nullopt;

    // Land height cannot see bridge decks, docks or rocks. Query only the
    // short segment between the flight sample and the actual surface.
    auto* controller=player->GetCharController();
    auto* physics=controller?controller->GetHavokWorld():nullptr;
    if(!physics)return std::nullopt;
    const float scale=RE::bhkWorld::GetWorldScale();
    if(!std::isfinite(scale)||scale<=0.f)return std::nullopt;
    const float x=world.x*scale,y=world.y*scale;
    RE::bhkPickData pick{};
    pick.rayInput.from=RE::hkVector4(x,y,column->top*scale,0);
    pick.rayInput.to=RE::hkVector4(x,y,column->bottom*scale,0);
    pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kLOS);
    pick.rayOutput.Reset();
    {
        RE::BSReadLockGuard guard(physics->worldLock);
        physics->PickObject(pick);
        if(pick.pickFailed)return std::nullopt;
        if(pick.rayOutput.HasHit()&&pick.rayOutput.rootCollidable->GetCollisionLayer()!=RE::COL_LAYER::kWater)
            return std::nullopt;
    }
    return water;
}
}
