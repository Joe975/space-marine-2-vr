#pragma once
#include "EngineArmProbe.h"
#include "PoseEditBreadcrumbs.h"
#include <fstream>
#include "NativeArmPoseInvalidation.h"
#include "VrPoseEditor.h"
#include "NativePhotoAttachments.h"

// The render thread owns native writes. Input never calls into the engine while
// holding VrSession's lock, and render preparation never calls back into VrSession.
class EnginePoseEditor {
public:
    static EnginePoseEditor& get();
    void configure_native();
    bool enabled()const{return m_enabled;}
    vr_pose::Routing input(const vr_pose::Input&);
    std::vector<vr_pose::Marker> draw(uint64_t dispatch);
    vr_pose::Settings settings();
    void settings(const vr_pose::Settings&);
    bool save(bool preset=false);
    void observe(const EngineArmProbe::Pose&);
    void tick(uint64_t dispatch);
private:
    bool apply(std::span<const vr_pose::Matrix> desired,bool synchronize=false,bool restore=false);
    void attachments(vr_pose::Model&,const EngineArmProbe::Pose&);
    void state_file();
    void reload();
    void waiting(std::string reason);
    std::mutex m_mutex;
    std::ofstream m_breadcrumb_file;
    PoseEditBreadcrumbs m_breadcrumbs;
    bool m_enabled{},m_failed{};
    std::optional<EngineArmProbe::Pose> m_latest,m_seed;
    vr_pose::Editor m_editor;
    vr_pose::Input m_input;
    std::vector<vr_pose::Matrix> m_entry,m_applied;
    std::vector<bool> m_driven; // bones the engine drives itself at this entry (mid-animation)
    std::vector<vr_photo_attachment::Binding> m_attachments;
    std::function<vr_arm_cache::Receipt(uintptr_t)> m_evaluate;
    struct Frame{uint64_t dispatch{};std::vector<vr_pose::Marker> markers;};
    std::deque<Frame> m_frames;
    std::filesystem::path m_config,m_state;
    EngineArmProbe::Clock::time_point m_received{},m_next_reload{},m_next_state{},m_next_wait_log{};
    std::string m_wait_reason;
    uint64_t m_commits{};
};
