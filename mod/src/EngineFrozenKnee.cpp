#include "EngineFrozenKnee.h"
#include "EngineCinematicState.h"
#include "NativeRenderProbe.h"
#include "VrViewer.h"
#include <spdlog/spdlog.h>

namespace {
using Matrix=vr_arm::Matrix;
template<class T> bool read(uintptr_t address,T& value) {
    SIZE_T count{};return address && ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),&value,sizeof(value),&count)&&count==sizeof(value);
}
bool write(uintptr_t address,const Matrix& value) {
    SIZE_T count{};return WriteProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),value.data(),sizeof(value),&count)&&count==sizeof(value);
}
bool photo(uint32_t flags) {return VrViewerSequencer::photo(flags) && !(flags&(0x4000|VrViewerSequencer::CINEMATIC));}
}
EngineFrozenKnee& EngineFrozenKnee::get(){static auto* instance=new EngineFrozenKnee;return *instance;}
void EngineFrozenKnee::configure_native() {
    char value[8]{};
    if(GetEnvironmentVariableA("SM2VR_DIAG_FROZEN_KNEE",value,sizeof(value))!=1||value[0]!='1')return;
    m_evaluate=vr_arm_cache::bind(GetModuleHandleW(nullptr),true);
    m_enabled=bool(m_evaluate)&&NativeRenderProbe::get().attach_pre_dispatch([]{get().tick();});
    if(m_enabled) {
        EngineArmProbe::get().set_post_pose_observer([](const auto& pose){get().observe(pose);});
        EngineArmProbe::get().set_retained_publication_gate([]{
            const auto state=EngineCinematicState::get().sample();const uint32_t flags=state.published|state.requested;
            return state.available && !(flags&(0x4000|VrViewerSequencer::CINEMATIC)) &&
                (VrViewerSequencer::photo(flags)||VrViewerSequencer::pause(flags));
        });
    }
    spdlog::info("FrozenKnee: enabled={} evaluator={} (diagnostic only; left knee local Z +35deg at 4s, reset at 10s; no simulation ticks)",m_enabled,bool(m_evaluate));
}
void EngineFrozenKnee::observe(const EngineArmProbe::Pose& pose) {
    if(!m_enabled)return;
    std::lock_guard lock{m_mutex};m_latest=pose;++m_publications;
}
bool EngineFrozenKnee::change(bool restore,uint32_t flags,bool synchronize) {
    if(!m_seed||!m_edit||m_failed||(!restore&&!photo(flags)))return false;
    const auto seed=*m_seed;const auto edit=*m_edit;
    // Resolve all live owner links before touching the native lock, and again under it.
    if(!EngineArmProbe::get().retained_pose(seed)) {spdlog::warn("FrozenKnee: refused=owner_changed restore={}",restore);m_failed=true;return false;}
    EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(seed.owner.instance+0x288));
    struct Leave{uintptr_t instance;~Leave(){LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(instance+0x288));}} leave{seed.owner.instance};
    auto current=EngineArmProbe::get().retained_pose(seed);
    if(!current){m_failed=true;return false;}
    const auto state=EngineCinematicState::get().sample();
    if(!state.available||(!restore&&!photo(state.published|state.requested)))return false;
    auto locals=current->layout->bind_locals;std::vector<int16_t> mapping(locals.size(),-1);
    for(const auto& b:current->bones){locals[b.rig_index]=b.local;mapping[b.rig_index]=b.skin_index;}
    const auto expected=restore?edit.after:edit.before,desired=synchronize?expected:(restore?edit.before:edit.after);
    if(locals[edit.index]!=expected){m_failed=true;return false;}
    const auto slot=mapping[edit.index];if(slot<0)return false;
    const uintptr_t address=seed.buffer+size_t(slot)*sizeof(Matrix);
    std::vector<Matrix> before_world,after_world;
    if(!vr_arm::hierarchy(locals,current->layout->parents,current->world,before_world))return false;
    locals[edit.index]=desired;
    if(!vr_arm::hierarchy(locals,current->layout->parents,current->world,after_world))return false;
    vr_arm_cache::Receipt receipt;float world_error{};
    const auto evaluate=[&]() {
        receipt=m_evaluate(seed.owner.instance);
        if(!receipt.valid||!receipt.resolved)return false;
        Matrix actual_local{};if(!read(address,actual_local))return false;
        const auto& expected_world=actual_local==desired?after_world:before_world;
        uintptr_t evaluated{};int slots{};
        if(!read(seed.owner.instance+0xc0,evaluated)||!read(seed.owner.instance+0xa8,slots)||slots<=0||slots>4096)return false;
        world_error=0;
        for(const char* name:std::array{"LEG1L","LEG2L","FOOT1L","FOOT2L"}) {
            const auto found=std::find(current->layout->names.begin(),current->layout->names.end(),name);
            if(found==current->layout->names.end())return false;
            const size_t i=found-current->layout->names.begin();const int index=mapping[i];Matrix actual{};
            if(index<0||index>=slots||!read(evaluated+size_t(index)*sizeof(Matrix),actual))return false;
            for(size_t k=0;k<16;++k){if(!std::isfinite(actual[k]))return false;world_error=std::max(world_error,std::abs(actual[k]-expected_world[i][k]));}
        }
        return world_error<=.005f;
    };
    const auto transaction=vr_frozen_knee::commit(expected,desired,
        [&]{return EngineArmProbe::get().retained_pose(seed).has_value();},
        [&](Matrix& value){return read(address,value);},[&](const Matrix& value){return write(address,value);},evaluate);
    const auto foot=std::find(current->layout->names.begin(),current->layout->names.end(),"FOOT1L")-current->layout->names.begin();
    const auto before=vr_arm::position(before_world[foot]),after=vr_arm::position(after_world[foot]);
    spdlog::info("FrozenKnee: action={} committed={} rolled_back={} poisoned={} flags={:#x} status={} evaluated_error={} foot_delta={} foot_before=[{},{},{}] foot_after=[{},{},{}] actor={:#x} instance={:#x} buffer={:#x} rig={:#x} knee_slot={} publications_since_freeze={}",
        synchronize?"sync":restore?"restore":"rotate",transaction.committed,transaction.rolled_back,transaction.poisoned,flags,receipt.status,world_error,vr_arm::length(vr_arm::sub(after,before)),
        before[0],before[1],before[2],after[0],after[1],after[2],seed.owner.actor,seed.owner.instance,seed.buffer,seed.rig,slot,m_publications-m_start_publications);
    if(!transaction.committed)m_failed=true;
    return transaction.committed;
}
void EngineFrozenKnee::tick() {
    if(!m_enabled)return;
    std::lock_guard lock{m_mutex};
    const auto state=EngineCinematicState::get().sample();
    const uint32_t flags=state.published|state.requested;const auto now=EngineArmProbe::Clock::now();
    if(!state.available||!photo(flags)) {
        if(m_seed) {
            if(m_changed&&!m_restored&&!m_failed)m_restored=change(true,flags);
            spdlog::info("FrozenKnee: end session={} changed={} restored={} failed={} publications_since_freeze={}",m_sessions,m_changed,m_restored,m_failed,m_publications-m_start_publications);
        }
        m_seed.reset();m_edit.reset();m_changed=m_restored=m_failed=false;return;
    }
    if(!m_seed) {
        static auto next_log=EngineArmProbe::Clock::time_point{};
        if(!m_latest){if(now>=next_log){spdlog::warn("FrozenKnee: waiting=no_publication flags={:#x}",flags);next_log=now+std::chrono::seconds(2);}return;}
        const char* refusal{};auto current=EngineArmProbe::get().retained_pose(*m_latest,&refusal);
        if(!current){if(now>=next_log){spdlog::warn("FrozenKnee: waiting={} flags={:#x} publication_age_ms={}",refusal,flags,std::chrono::duration<double,std::milli>(now-m_latest->received).count());next_log=now+std::chrono::seconds(2);}return;}
        auto locals=current->layout->bind_locals;std::vector<int16_t> mapping(locals.size(),-1);
        for(const auto& b:current->bones){locals[b.rig_index]=b.local;mapping[b.rig_index]=b.skin_index;}
        auto edit=vr_frozen_knee::select(locals,current->layout->parents,current->layout->names,mapping);
        if(!edit){if(now>=next_log){spdlog::warn("FrozenKnee: waiting=knee_topology flags={:#x}",flags);next_log=now+std::chrono::seconds(2);}return;}
        m_seed=*current;m_edit=*edit;m_started=now;m_start_publications=m_publications;++m_sessions;
        // Existing tracked-arm D0 writes can outlive their evaluated worlds at the pause.
        // Establish one coherent rendered baseline before comparing a downstream-only edit.
        if(!change(false,flags,true)){m_failed=true;return;}
        m_started=EngineArmProbe::Clock::now();
        spdlog::info("FrozenKnee: baseline session={} flags={:#x} publication_age_ms={} knee_index={} knee_slot={}",m_sessions,flags,
            std::chrono::duration<double,std::milli>(now-current->received).count(),edit->index,mapping[edit->index]);
    }
    if(m_failed)return;
    const auto action=vr_frozen_knee::action(std::chrono::duration<double>(now-m_started).count(),m_changed,m_restored);
    if(action==vr_frozen_knee::Action::rotate)m_changed=change(false,flags);
    else if(action==vr_frozen_knee::Action::restore)m_restored=change(true,flags);
}
