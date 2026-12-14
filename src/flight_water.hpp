#pragma once

#include <algorithm>
#include <cmath>
#include <optional>

namespace RE { class Actor; class NiPoint3; }

namespace wingflight {
// Main thread, loaded scene only. All coordinates, including the result, are
// Skyrim world units. The caller owns the effect's much shorter reach.
std::optional<float> flightWaterHeight(RE::Actor* player,const RE::NiPoint3& world);

namespace waterProbe {
struct Column {
    float top,bottom;
};

// A cell's water plane often continues under the shore. Reject it before
// spending a physics query. A dipping wing may already be below the surface.
inline bool withinReach(float z,float water){
    const float gap=z-water;
    return std::isfinite(gap)&&gap>=-96.f&&gap<=512.f;
}
inline std::optional<Column> column(float z,float feet,float water,std::optional<float> terrain){
    if(!withinReach(z,water)||!std::isfinite(feet))return std::nullopt;
    constexpr float depth=1.f;
    if(terrain&&(!std::isfinite(*terrain)||*terrain>=water-depth))return std::nullopt;
    // Start above the deck even when a downstroke clips through it. End
    // just under the surface so a coplanar solid also suppresses the spray.
    return Column{std::max({z,feet,water})+4.f,water-depth};
}
}
}
