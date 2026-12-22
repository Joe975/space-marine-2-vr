#pragma once
#include "GameBuild.h"

namespace vr_frame_generation {

// The renderer and its settings-change check both read Video.UseFrameGeneration
// through this getter. Verify the whole function, including the settings slot.
inline constexpr auto GETTER = game_build::hashed(0x208d790, 205,
    "97f6f79b39f69655db271cf875f985b106c23559ff7ca87b91fc17bb8b2f5815");

inline bool requested(std::string_view headset, std::string_view xr, std::string_view vr)
{
    return headset == "1" && ((xr == "1") != (vr == "1"));
}

inline bool verified(uint32_t stamp, std::span<const uint8_t> code)
{
    return game_build::code(stamp, GETTER.reference, code, GETTER);
}

// No write to a config object or to the saved preference. This applies to
// every renderer query, including a later reconfiguration from the menu.
inline bool disabled(const void*) noexcept { return false; }

void install();

} // namespace vr_frame_generation
