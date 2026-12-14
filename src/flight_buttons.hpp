#pragma once
#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

namespace wingflight {
// Keyboard and mouse share the SKSE macro-code range in [Keyboard]. The
// wheel produces pulses, not held buttons. Zero is the existing unbound value.
constexpr std::uint32_t keyboardMouseCode(RE::INPUT_DEVICE device, std::uint32_t raw) {
    using namespace SKSE::InputMap;
    if (device == RE::INPUT_DEVICE::kKeyboard && raw < kMacro_NumKeyboardKeys) return raw;
    if (device == RE::INPUT_DEVICE::kMouse && raw < kMacro_NumMouseButtons) return kMacro_MouseButtonOffset + raw;
    return 0;
}

inline std::uint32_t canonicalGamepadButton(std::uint32_t code) {
    const auto controls=RE::ControlMap::GetSingleton();
    if(controls&&controls->GetGamePadType()==RE::PC_GAMEPAD_TYPE::kOrbis)
        return SKSE::InputMap::ScePadOffsetToXInput(code);
    return code;
}

struct FlightButton {
    std::uint32_t key{}, gamepad{};

    constexpr bool matches(std::uint32_t keyBinding, std::uint32_t padBinding) const {
        return (key != 0 && key == keyBinding) || (gamepad != 0 && gamepad == padBinding);
    }
};

inline FlightButton flightButton(RE::INPUT_DEVICE device, std::uint32_t raw) {
    if (device == RE::INPUT_DEVICE::kGamepad) return {0, canonicalGamepadButton(raw)};
    return {keyboardMouseCode(device, raw), 0};
}
}
