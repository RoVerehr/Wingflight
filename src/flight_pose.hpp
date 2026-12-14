#pragma once
#include <RE/Skyrim.h>
#include "flight_transition_policy.hpp"
#include "flight_direction.hpp"
#include "wing_maneuvers.hpp"
namespace wingflight {
using FlightPoseGate=bool(*)(RE::PlayerCharacter*);
using FlightPoseMode=int(*)(RE::PlayerCharacter*);
void initializeFlightPose(FlightPoseGate,FlightPoseMode);
void configureFlightPoseTransitions(pose::TransitionTiming);
void setFlightPoseMovementInput(bool moving);
void installFlightPoseLoader();
void prepareFlightPose(RE::PlayerCharacter*,bool,float dt=0,float worldX=0,float worldY=0,bool fast=false,bool directional=false,steering::BodyAction action={},pose::TravelInput travel={});
bool usesDirectionalFlightBank();
void beforeFlightPoseActivate(RE::hkbClipGenerator*,const RE::hkbContext&);
void afterFlightPoseActivate(RE::hkbClipGenerator*,const RE::hkbContext&);
void afterFlightPoseDeactivate(RE::hkbClipGenerator*,const RE::hkbContext&);
void updateFlightPose(RE::hkbClipGenerator*,const RE::hkbContext&);
bool flightPoseReady();
}
