#pragma once
#include "EngineArmProbe.h"
#include "VrFrozenKnee.h"
#include "NativeArmPoseInvalidation.h"

class EngineFrozenKnee {
public:
    static EngineFrozenKnee& get();
    void configure_native();
    void observe(const EngineArmProbe::Pose&); // After ordinary arm edits, before native pause.
    void tick(); // Before the entire two-eye native render dispatch.
private:
    bool change(bool restore,uint32_t flags,bool synchronize=false);
    std::mutex m_mutex;
    bool m_enabled{},m_failed{},m_changed{},m_restored{};
    std::optional<EngineArmProbe::Pose> m_latest,m_seed;
    std::optional<vr_frozen_knee::Edit> m_edit;
    EngineArmProbe::Clock::time_point m_started{};
    uint64_t m_publications{},m_start_publications{},m_sessions{};
    std::function<vr_arm_cache::Receipt(uintptr_t)> m_evaluate;
};
