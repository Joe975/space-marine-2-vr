#pragma once
#include <windows.h>
#include <filesystem>
#include <string>

// Live control file of an opt-in feature (docs/DEEP_PERF_PLAN_2026-12-20.md): only the feature's own
// variable, an absolute path, enables it. control_path() in Sm2Probe.cpp also falls back to a file
// beside shading.txt, but the dev launcher and the installer set SM2VR_ORDINARY_SHADING_CONTROL in
// every run, so with that fallback every "opt-in" control was configured in every launch, players'
// included, and ScenePassCuts hooked three SceneRender functions (docs/validation/avarax-cpu-ab-2026-12-20.md).
namespace opt_in_control {
inline std::filesystem::path path(const wchar_t* variable)
{
    std::wstring value(32768,L'\0');
    const auto length=GetEnvironmentVariableW(variable,value.data(),32768);
    if(!length || length>=32768) return {};
    value.resize(length);
    std::filesystem::path result{value};
    return result.is_absolute()?result:std::filesystem::path{};
}
}
