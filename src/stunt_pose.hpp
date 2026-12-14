#pragma once
namespace wingflight::stunt {
enum class Clip { none, roll, loop, halfRoll };
// phase is normalised authored progress. Angles are in degrees. A roll
// adds to the live turn bank, loops and half rolls set an absolute bank.
// Positive bank drops the right wing.
struct Pose {
    Clip clip{};
    float phase{}, weight{}, pitch{}, bank{}, direction{}, yawOffset{};
    float crest{-1.f}; // phase on the loop when we switched to a half roll
    float crestWeight()const{
        if(clip!=Clip::halfRoll||!(crest>=0)||!(phase<.2f))return 0;
        const float x=phase*5;
        return 1-x*x*(3-2*x);
    }
};
}
