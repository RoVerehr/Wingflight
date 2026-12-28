#pragma once
#include <RE/Skyrim.h>
#include "diagnostics.hpp"
#include "actor_state.hpp"

namespace wingflight {
// expectedOwner must come from an Actor API, never from casting Effect::target.
// MagicTarget is an interior Actor subobject (offset 0xA0 in runtime 1.6.1170).
template <class Actor, class Effect>
Actor* wingEventActor(Actor* expectedOwner, Effect* effect) {
    if (!expectedOwner || !effect || effect->target != expectedOwner->AsMagicTarget()) {
        if(expectedOwner&&effect)diagnostic::report("wing.effect-owner-mismatch","ignore effect for this actor",effect);
        return nullptr; }
    if (expectedOwner->IsDead() || knockedDown(expectedOwner) || !expectedOwner->Is3DLoaded()) { return nullptr; }
    return expectedOwner;
}
// Registered equipment and manual Invisible rules can be bound without a magic
// effect. Effect-backed rules still require the same complete-Actor ownership.
template <class Actor, class Effect>
Actor* wingSoundActor(Actor* expectedOwner,Effect* effect,bool allowsEffectless){
    if(effect)return wingEventActor(expectedOwner,effect);
    if(!allowsEffectless||!expectedOwner||expectedOwner->IsDead()||knockedDown(expectedOwner)||!expectedOwner->Is3DLoaded())return nullptr;
    return expectedOwner;
}
// A constant-effect ability (for example a Spellflight levitation style) sits in
// MagicTarget::GetActiveEffectList() flagged kInactive: the engine never casts
// it, so it has no hit-effect visual and no timer. It is still a real provider
// for a registered Effects= rule. kDispelled always disqualifies it.
inline bool wingProviderEffect(const RE::ActiveEffect* a_effect){
    if(!a_effect||!a_effect->GetBaseObject())return false;
    if(a_effect->flags.any(RE::ActiveEffect::Flag::kDispelled))return false;
    if(!a_effect->flags.any(RE::ActiveEffect::Flag::kInactive))return true;
    if(const auto* spell=a_effect->spell;spell
        &&(spell->GetCastingType()==RE::MagicSystem::CastingType::kConstantEffect
           ||spell->GetSpellType()==RE::MagicSystem::SpellType::kAbility))return true;
    const auto& data=a_effect->GetBaseObject()->data;
    return data.castingType==RE::MagicSystem::CastingType::kConstantEffect
        ||data.flags.any(RE::EffectSetting::EffectSettingData::Flag::kNoDuration);
}
}
