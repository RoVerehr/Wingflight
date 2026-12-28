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
// Whether one ActiveEffect counts as a wing provider: for a registered
// Effects= rule, or for a legacy effect-driven flight. Rules:
// a kDispelled effect never counts; a non-kInactive effect always counts; a
// kInactive effect still counts as a constant-effect ability (spell casting
// type kConstantEffect, or spell type kAbility, or the base effect's data has
// castingType == kConstantEffect or the kNoDuration flag). Why: the engine
// never casts such an ability, so it has no timer and no hit-effect visual,
// yet it is a real provider (for example Spellflight's levitation styles).
inline bool wingProviderEffect(const RE::ActiveEffect* a_effect){
    if(!a_effect||!a_effect->GetBaseObject())return false;
    // rule 1: a dispelled effect never counts
    if(a_effect->flags.any(RE::ActiveEffect::Flag::kDispelled))return false;
    // rule 2: a non-inactive effect always counts
    if(!a_effect->flags.any(RE::ActiveEffect::Flag::kInactive))return true;
    // rule 3: a kInactive effect still counts as a constant-effect ability
    if(const auto* spell=a_effect->spell;spell
        &&(spell->GetCastingType()==RE::MagicSystem::CastingType::kConstantEffect
           ||spell->GetSpellType()==RE::MagicSystem::SpellType::kAbility))return true;
    // rule 3, base effect data: constant casting type or no duration
    const auto& data=a_effect->GetBaseObject()->data;
    return data.castingType==RE::MagicSystem::CastingType::kConstantEffect
        ||data.flags.any(RE::EffectSetting::EffectSettingData::Flag::kNoDuration);
}
}
