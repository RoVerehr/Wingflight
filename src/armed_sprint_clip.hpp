#pragma once
#include <RE/Skyrim.h>
namespace wingflight {
using SprintIdleGate=bool(*)(RE::PlayerCharacter*);
void initializeArmedSprintIdle(SprintIdleGate armed,SprintIdleGate firstPerson);
void prepareArmedSprintIdle(RE::PlayerCharacter* player,bool fullFlight,bool armedIdleEnabled);
void beforeArmedSprintActivate(RE::hkbClipGenerator* clip,const RE::hkbContext& context);
void afterArmedSprintActivate(RE::hkbClipGenerator* clip,const RE::hkbContext& context);
void afterArmedSprintDeactivate(RE::hkbClipGenerator* clip,const RE::hkbContext& context);
void updateArmedSprintIdle(RE::hkbClipGenerator* clip,const RE::hkbContext& context);
}
