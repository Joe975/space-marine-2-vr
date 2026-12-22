#include "VrFrameGeneration.h"
#include <MinHook.h>
#include <spdlog/spdlog.h>

namespace vr_frame_generation {

void install()
{
    const auto base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    const auto dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    const auto stamp = nt->FileHeader.TimeDateStamp;
    const auto offset = game_build::rva(stamp, GETTER.reference);
    if (!offset || offset + GETTER.size() > nt->OptionalHeader.SizeOfImage ||
        !verified(stamp, {base + offset, GETTER.size()})) {
        spdlog::warn("VrFrameGeneration: unverified getter on build {:#x}. Turn off Frame Generation in the regular game before VR.", stamp);
        return;
    }

    auto status = MH_Initialize();
    if (status == MH_OK || status == MH_ERROR_ALREADY_INITIALIZED) {
        auto target = base + offset;
        status = MH_CreateHook(target, reinterpret_cast<void*>(&disabled), nullptr);
        if (status == MH_OK) {
            status = MH_EnableHook(target);
            if (status != MH_OK) MH_RemoveHook(target);
        }
    }
    if (status != MH_OK) {
        spdlog::warn("VrFrameGeneration: override unavailable ({}). Turn off Frame Generation in the regular game before VR.", MH_StatusToString(status));
        return;
    }
    spdlog::info("VrFrameGeneration: forced off for VR build={:#x}", stamp);
}

} // namespace vr_frame_generation
