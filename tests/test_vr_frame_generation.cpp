#include "VrFrameGeneration.h"
#include <stdexcept>

using namespace vr_frame_generation;

int main()
{
    if (!requested("1", "1", "") || !requested("1", "", "1") ||
        requested("", "1", "") || requested("0", "", "1") ||
        requested("1", "", "") || requested("1", "1", "1"))
        throw std::runtime_error("override must require a headset and a single VR backend");

    for (bool saved : {true, false}) {
        bool setting = saved;
        if (disabled(&setting) || setting != saved)
            throw std::runtime_error("query must return off without changing the saved choice");
    }
    for (auto stamp : {game_build::REFERENCE_EXE, 0x6ad10fcbu, 0x6afcca92u, 0x6b0f432cu}) {
        auto bytes = stamp == game_build::REFERENCE_EXE ? game_build::testing::bytes(GETTER)
            : game_build::testing::ported(stamp, GETTER.reference);
        if (!verified(stamp, bytes) || verified(0, bytes))
            throw std::runtime_error("getter must match a supported game build");
        bytes.at(GETTER.size() - 1) ^= 1;
        if (verified(stamp, bytes) || verified(stamp, std::span(bytes).first(GETTER.size() - 1)))
            throw std::runtime_error("refuse modified or truncated getters");
    }
}
