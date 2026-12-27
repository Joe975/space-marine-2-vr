#include "EnginePoseEditor.h"
#include "EngineCinematicState.h"
#include "NativeRenderProbe.h"
#include "VrViewer.h"
#include "NativePhotoAttachments.h"
#include "EngineArmDriver.h"
#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>
namespace {
using Matrix=vr_pose::Matrix;
template<class T> bool read(uintptr_t address,T& value){SIZE_T count{};return address&&ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),&value,sizeof(value),&count)&&count==sizeof(value);}
bool write(uintptr_t address,const Matrix& value){SIZE_T count{};return WriteProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(address),value.data(),sizeof(value),&count)&&count==sizeof(value);}
bool photo(uint32_t flags){return VrViewerSequencer::photo(flags)&&!(flags&(0x4000|VrViewerSequencer::CINEMATIC));}
std::filesystem::path path(const wchar_t* name){wchar_t value[2048]{};const auto n=GetEnvironmentVariableW(name,value,2048);return n>0&&n<2048&&std::filesystem::path{value}.is_absolute()?std::filesystem::path{value}:std::filesystem::path{};}
vr_weapon::Held selected_weapon(const EngineArmProbe::Pose&);
bool flag(const char* name){char value[8]{};return GetEnvironmentVariableA(name,value,sizeof(value))==1&&value[0]=='1';}
}
EnginePoseEditor& EnginePoseEditor::get(){static auto* instance=new EnginePoseEditor;return *instance;}
void EnginePoseEditor::configure_native(){
    if(!flag("SM2VR_POSE_EDITOR"))return;
    if(flag("SM2VR_DIAG_FROZEN_KNEE")){spdlog::error("PoseEditor: cannot run alongside the timed knee experiment");return;}
    m_evaluate=vr_arm_cache::bind(GetModuleHandleW(nullptr),true,true);
    spdlog::info("PoseAttachments: native observer={}",NativePhotoAttachments::get().configure(GetModuleHandleW(nullptr)));
    m_config=path(L"SM2VR_POSE_EDITOR_CONFIG");m_state=path(L"SM2VR_POSE_EDITOR_STATE");
    if(const auto file=path(L"SM2VR_POSE_EDITOR_BREADCRUMBS");!file.empty()){
        m_breadcrumb_file.open(file,std::ios::out|std::ios::app);
        if(m_breadcrumb_file){m_breadcrumbs.output(&m_breadcrumb_file);m_breadcrumbs.mark("configured");}
        spdlog::info("PoseEditor: native-boundary breadcrumbs={}",bool(m_breadcrumb_file));
    }
    m_enabled=bool(m_evaluate)&&NativeRenderProbe::get().attach_pair_preparation([](uint64_t dispatch){get().tick(dispatch);});
    if(m_enabled){
        EngineArmProbe::get().set_post_pose_observer([](const auto& pose){get().observe(pose);});
        EngineArmDriver::get().set_weapon_slots(&selected_weapon);
        EngineArmProbe::get().set_retained_publication_gate([]{const auto state=EngineCinematicState::get().sample();const auto flags=state.published|state.requested;
            return state.available&&!(flags&(0x4000|VrViewerSequencer::CINEMATIC))&&(VrViewerSequencer::photo(flags)||VrViewerSequencer::pause(flags));});
        reload();
    }
    spdlog::info("PoseEditor: enabled={} orphan_requeue={} (opt-in; trigger nodes, B undo/hold reset, downstream only)",m_enabled,bool(vr_bounds_requeue::bind(GetModuleHandleW(nullptr))));
}
namespace {
struct Slot {uint32_t bone{};std::string_view name;std::string object;};
// What hangs on the Marine's bones now, by bone and object name. The bone names belong to the pose's layout.
std::vector<Slot> slots(const EngineArmProbe::Pose& pose){
    std::vector<Slot> result;if(!pose.layout)return result;
    for(const auto& a:NativePhotoAttachments::get().attached({pose.owner.actor,pose.owner.entity,pose.owner.instance})){
        const auto bone=std::ranges::find(pose.bones,int16_t(a.bone),[](const auto& b){return b.skin_index;});
        if(bone==pose.bones.end()||bone->rig_index>=pose.layout->names.size())continue;
        result.push_back({a.bone,pose.layout->names[bone->rig_index],vr_photo_attachment::object_name(a.actor,&NativePhotoAttachments::fast_read)});
    }
    return result;
}
vr_weapon::Held selected_weapon(const EngineArmProbe::Pose& pose){
    const auto now=slots(pose);std::vector<vr_weapon::Hung> hung;
    for(const auto& s:now)hung.push_back({s.name,vr_weapon::item(s.object)});
    return vr_weapon::held(hung);
}
void log_slots(const EngineArmProbe::Pose& pose){
    static std::string last;std::string line;
    for(const auto& s:slots(pose))line+=spdlog::fmt_lib::format(" {}={}",s.name,s.object.empty()?"?":s.object);
    if(line!=last)spdlog::info("WeaponSlots:{}",last=line);
}
}
void EnginePoseEditor::observe(const EngineArmProbe::Pose& pose){if(!m_enabled)return;NativePhotoAttachments::get().owner({pose.owner.actor,pose.owner.entity,pose.owner.instance});log_slots(pose);std::lock_guard lock{m_mutex};m_latest=pose;}
vr_pose::Routing EnginePoseEditor::input(const vr_pose::Input& in){
    if(!m_enabled)return {};std::lock_guard lock{m_mutex};
    const auto old=m_editor.selected();const auto revision=m_editor.revision();m_input=in;m_received=EngineArmProbe::Clock::now();const auto route=m_editor.input(in);
    const auto selected=m_editor.selected();
    if(selected!=old)spdlog::info("PoseEditor: {} node={} revision={}",selected?"grab":"release",selected?m_editor.model().names[*selected]:old&&m_editor.active()?m_editor.model().names[*old]:"",m_editor.revision());
    if(!selected&&!old&&revision!=m_editor.revision())spdlog::info("PoseEditor: history revision={}",m_editor.revision());
    return route;
}
vr_pose::Settings EnginePoseEditor::settings(){std::lock_guard lock{m_mutex};return m_editor.settings();}
void EnginePoseEditor::settings(const vr_pose::Settings& s){std::lock_guard lock{m_mutex};if(m_editor.settings(s))spdlog::info("PoseEditor: live settings radius={} finger_radius={} pick={} finger_pick={} reveal={} opacity={} overlay_reveal={} face_offset={}",s.values.values[0],s.values.values[1],s.values.values[2],s.values.values[3],s.values.values[4],s.values.values[5],s.values.values[6],s.values.values[7]);}
bool EnginePoseEditor::save(bool preset){std::lock_guard lock{m_mutex};if(m_config.empty())return false;auto file=m_config;if(preset)file+=L".preset";std::ofstream out{file};return m_editor.settings().values.write(out,vr_pose::Settings::PARAMETERS);}
void EnginePoseEditor::reload(){if(m_config.empty())return;if(auto s=vr_pose::Settings::load(m_config);s&&*s!=m_editor.settings()){m_editor.settings(*s);spdlog::info("PoseEditor: config reloaded radius={} finger_radius={} pick={} finger_pick={} reveal={} opacity={} overlay_reveal={} face_offset={}",s->values.values[0],s->values.values[1],s->values.values[2],s->values.values[3],s->values.values[4],s->values.values[5],s->values.values[6],s->values.values[7]);}}
bool EnginePoseEditor::apply(std::span<const Matrix> desired,bool synchronize,bool restore){
    if(!m_seed||!m_editor.active()||m_failed)return false;
    m_breadcrumbs.begin(m_seed->owner.actor,m_seed->publication_generation,synchronize?"baseline_begin":restore?"restore_begin":"edit_begin");
    struct End {PoseEditBreadcrumbs& log;~End(){log.mark("transaction_return");}}end{m_breadcrumbs};
    m_breadcrumbs.mark("before_owner_check");
    if(!EngineArmProbe::get().retained_pose(*m_seed))return false;
    const auto& seed=*m_seed;const auto& model=m_editor.model();
    m_breadcrumbs.mark("before_instance_lock");
    EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(seed.owner.instance+0x288));
    struct Leave{uintptr_t instance;PoseEditBreadcrumbs& log;~Leave(){log.mark("before_instance_unlock");LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(instance+0x288));log.mark("after_instance_unlock");}}leave{seed.owner.instance,m_breadcrumbs};
    m_breadcrumbs.mark("after_instance_lock");
    const auto current=EngineArmProbe::get().retained_pose(seed);if(!current)return false;
    const auto state=EngineCinematicState::get().sample();if(!state.available||(!restore&&!photo(state.published|state.requested)))return false;
    const auto address=[&](size_t i){return seed.buffer+size_t(model.mapping[i])*sizeof(Matrix);};
    vr_pose::Evaluation verification;vr_arm_cache::Receipt receipt;
    const auto evaluate=[&](std::span<const Matrix> locals){
        m_breadcrumbs.mark("before_native_evaluate");
        receipt=m_evaluate(seed.owner.instance);
        m_breadcrumbs.mark("after_native_evaluate");
        if(receipt.requeued)spdlog::warn("PoseEditor: requeued orphaned bounds instance={:#x} (scene drain had lost it; culling bounds were stale) status={}",seed.owner.instance,receipt.status);
        if(!receipt.valid||!receipt.resolved)return false;
        uintptr_t evaluated{};int slots{};
        if(!read(seed.owner.instance+0xc0,evaluated)||evaluated<0x10000||evaluated>=0x800000000000||!read(seed.owner.instance+0xa8,slots)){verification.refusal="evaluated_buffer";return false;}
        const auto evaluated_bone=[&](uint32_t slot,Matrix& value){return read(evaluated+size_t(slot)*sizeof(Matrix),value);};
        verification=vr_pose::verify_evaluated(model,locals,slots,evaluated_bone,m_driven.empty()?nullptr:&m_driven);
        // Entering mid-animation: some bones are driven in the native world pass, not by their
        // locals. Accept that once, at entry, when no body node depends on them.
        if(!verification.valid&&synchronize&&!restore&&m_driven.empty()&&verification.refusal.starts_with("evaluated_mismatch:")){
            auto driven=vr_pose::native_driven(model,locals,slots,evaluated_bone);
            if(driven.refusal.empty()&&driven.count){
                auto relaxed=vr_pose::verify_evaluated(model,locals,slots,evaluated_bone,&driven.driven);
                spdlog::info("PoseEditor: entry found {} native-driven bones (first={} error={}); strict worst={} error={}; per-bone check valid={} worst={}",
                    driven.count,driven.first,driven.error,verification.worst,verification.error,relaxed.valid,relaxed.worst);
                if(relaxed.valid){m_driven=std::move(driven.driven);verification=std::move(relaxed);}
            }else spdlog::info("PoseEditor: entry refused native-driven bones count={} refusal={} strict worst={}",driven.count,driven.refusal,verification.worst);
        }
        if(!verification.valid)return false;
        m_breadcrumbs.mark("before_attachment_apply");
        const auto attachments=NativePhotoAttachments::get().apply(m_attachments);
        m_breadcrumbs.mark("after_attachment_apply");
        if(!attachments.committed)spdlog::warn("PoseAttachments: commit refused poisoned={} status={}",attachments.poisoned,NativePhotoAttachments::get().status());
        return attachments.committed;
    };
    m_breadcrumbs.mark("before_local_commit");
    const auto result=vr_pose::commit(model,m_applied,desired,[&]{return EngineArmProbe::get().retained_pose(seed).has_value();},
        [&](size_t i,Matrix& value){return read(address(i),value);},[&](size_t i,const Matrix& value){return write(address(i),value);},evaluate,synchronize);
    m_breadcrumbs.mark(result.committed?"commit_passed":result.poisoned?"commit_poisoned":"commit_refused");
    if(result.committed){m_applied.assign(desired.begin(),desired.end());if(result.changed||synchronize)++m_commits;}
    if(!result.committed||synchronize||restore)spdlog::info("PoseEditor: {} committed={} changed={} rollback={} poisoned={} status={} world_error={} worst={} refusal={} actor={:#x} generation={}",synchronize?"baseline":restore?"restore":"edit",result.committed,result.changed,result.rolled_back,result.poisoned,receipt.status,verification.error,verification.worst,verification.refusal,seed.owner.actor,seed.publication_generation);
    // A refused baseline wrote nothing; it ends this entry without poisoning the editor.
    if(result.poisoned&&!(synchronize&&result.changed==0))m_failed=true;
    return result.committed;
}
void EnginePoseEditor::attachments(vr_pose::Model& model,const EngineArmProbe::Pose& pose){
    m_attachments.clear();const auto driver=EngineArmDriver::get().snapshot();
    for(auto& b:NativePhotoAttachments::get().capture({pose.owner.actor,pose.owner.entity,pose.owner.instance})){
        const auto found=std::ranges::find(model.mapping,int16_t(b.bone));if(found==model.mapping.end())continue;
        const auto bone=size_t(found-model.mapping.begin());if(!model.descendant(bone,model.centre))continue;
        const auto& name=model.names[bone];
        // Only actual weapon and shield locators, authenticated above.
        if(!vr_pose::attachment_locator(name)){spdlog::info("PoseAttachments: skipped bone={} actor={:#x} instance={:#x} (not a weapon or shield locator)",name,b.actor,b.instance);continue;}
        vr_arm::Vector offset{};std::array<float,6> box{};
        if(read(b.instance+0x408,box)&&std::ranges::all_of(box,[](float v){return std::isfinite(v)&&std::abs(v)<1e7;})&&
           box[0]<=box[3]&&box[1]<=box[4]&&box[2]<=box[5]){
            const vr_arm::Vector centre{(box[0]+box[3])*.5f,(box[1]+box[4])*.5f,(box[2]+box[5])*.5f};
            offset=vr_arm::rotate(vr_arm::sub(centre,vr_arm::position(b.parent_entry)),vr_camera::inverse(b.parent_entry));
        }
        std::optional<size_t> wrist;
        if(name=="Gun_pose"&&driver.weapon_grip){const auto physical=vr_weapon::hand_of(*driver.weapon_grip)^(driver.left_handed?1u:0u);wrist=model.wrists[physical?1:0];}
        model.attach_weapon(bone,wrist,offset);m_attachments.push_back(std::move(b));
        spdlog::info("PoseAttachments: retained bone={} actor={:#x} instance={:#x} hand={}",name,m_attachments.back().actor,m_attachments.back().instance,wrist?model.names[*wrist]:"native_parent");
    }
}
void EnginePoseEditor::tick(uint64_t dispatch){
    if(!m_enabled)return;std::lock_guard lock{m_mutex};const auto now=EngineArmProbe::Clock::now();
    if(now>=m_next_reload){reload();m_next_reload=now+std::chrono::seconds(1);}
    const auto state=EngineCinematicState::get().sample();const auto flags=state.published|state.requested;
    if(!state.available||!photo(flags)){
        if(m_seed){if(m_applied!=m_entry&&!m_failed)apply(m_entry,false,true);spdlog::info("PoseEditor: end commits={} failed={}",m_commits,m_failed);}
        m_seed.reset();m_editor.end();m_applied.clear();m_entry.clear();m_attachments.clear();m_driven.clear();m_failed=false;m_wait_reason.clear();
    }else if(!m_seed&&!m_failed){
        const char* refusal{};
        if(!m_latest)waiting("no_publication");
        else if(auto pose=EngineArmProbe::get().capture_frozen_pose(*m_latest,&refusal)){
            auto locals=pose->layout->bind_locals;std::vector<int16_t> mapping(locals.size(),-1);
            for(const auto& bone:pose->bones){locals[bone.rig_index]=bone.local;mapping[bone.rig_index]=bone.skin_index;}
            std::string reason;
            auto model=vr_pose::Model::make(pose->layout->names,pose->layout->parents,mapping,locals,pose->world,&reason);
            if(model)attachments(*model,*pose);
            if(model&&m_editor.begin(std::move(*model),locals)){
                float rebase{};if(pose->frozen_entity_world)for(size_t i=0;i<16;++i)rebase=std::max(rebase,std::abs((*pose->frozen_entity_world)[i]-pose->world[i]));
                if(rebase>.00001f)spdlog::info("PoseEditor: captured entry entity guard delta={} (evaluation root captured from native instance) generation={}",rebase,pose->publication_generation);
                m_seed=*pose;m_entry=m_applied=locals;m_commits=0;m_driven.clear();
                if(!apply(locals,true))m_failed=true;
                else {
                    if(!m_driven.empty()){
                        // Hide nodes whose markers would sit off the rendered mesh.
                        auto kept=vr_pose::without_native_driven(m_editor.model(),m_driven);const auto hidden=m_editor.model().handles.size()-kept.handles.size();
                        m_editor.end();
                        if(m_editor.begin(std::move(kept),locals))spdlog::info("PoseEditor: hid {} nodes on native-driven bones",hidden);else m_failed=true;
                    }
                    m_wait_reason.clear();spdlog::info("PoseEditor: ready handles={} bones={} generation={}",m_editor.model().handles.size(),locals.size(),pose->publication_generation);}
            }else waiting("model:"+reason);
        }else waiting(refusal?refusal:"retained_pose");
    }
    if(m_seed&&!m_failed){
        if(now-m_received>std::chrono::milliseconds(100)){auto lost=m_input;lost.active=false;m_editor.input(lost);}
        if(m_editor.locals()!=m_applied&&!apply(m_editor.locals())){m_failed=true;spdlog::warn("PoseEditor: edit refused; native owner/locals no longer match");}
    }
    auto markers=m_seed&&!m_failed?m_editor.markers(m_applied):std::vector<vr_pose::Marker>{};
    m_frames.push_back({dispatch,std::move(markers)});while(m_frames.size()>32)m_frames.pop_front();
    if(!m_state.empty()&&now>=m_next_state){state_file();m_next_state=now+std::chrono::milliseconds(100);}
}
void EnginePoseEditor::waiting(std::string reason){const auto now=EngineArmProbe::Clock::now();if(reason!=m_wait_reason||now>=m_next_wait_log){spdlog::warn("PoseEditor: waiting={} actor={:#x} generation={}",reason,m_latest?m_latest->owner.actor:0,m_latest?m_latest->publication_generation:0);m_next_wait_log=now+std::chrono::seconds(2);}m_wait_reason=std::move(reason);}
std::vector<vr_pose::Marker> EnginePoseEditor::draw(uint64_t dispatch){if(!m_enabled)return {};std::lock_guard lock{m_mutex};for(const auto& frame:m_frames)if(frame.dispatch==dispatch)return frame.markers;return {};}
void EnginePoseEditor::state_file(){
    try{
        nlohmann::json j{{"ready",bool(m_seed)&&!m_failed},{"failed",m_failed},{"revision",m_editor.revision()},{"commits",m_commits},{"input_active",m_input.active},{"units",m_input.units},{"triggers",m_input.triggers}};
        j["waiting"]=m_wait_reason;
        j["overlay_reveal_metres"]=m_editor.settings().values.values[vr_pose::Settings::OVERLAY_REVEAL];
        j["node_face_offset_metres"]=m_editor.settings().values.values[vr_pose::Settings::FACE_OFFSET];j["head"]=m_input.head?nlohmann::json(*m_input.head):nlohmann::json(nullptr);
        if(!m_wait_reason.empty()&&m_latest&&m_latest->layout){
            auto locals=m_latest->layout->bind_locals;std::vector<int16_t> mapping(locals.size(),-1);
            for(const auto& bone:m_latest->bones){locals[bone.rig_index]=bone.local;mapping[bone.rig_index]=bone.skin_index;}
            Matrix live_world{};read(m_latest->owner.entity+0x98,live_world);
            j["candidate"]={{"names",m_latest->layout->names},{"parents",m_latest->layout->parents},{"mapping",mapping},{"locals",locals},{"world",m_latest->world},{"live_entity_world",live_world}};
        }
        j["tracking_reference"]=m_input.tracking_reference;j["room_rig"]=m_input.room_rig;j["viewer_anchor"]=m_input.viewer_anchor;
        j["hands"]=nlohmann::json::array();for(const auto& hand:m_input.hands)j["hands"].push_back(hand?nlohmann::json(*hand):nlohmann::json(nullptr));
        if(m_seed&&m_editor.active()){
            j["evaluation_root"]=m_editor.model().root;j["entity_world_at_entry"]=m_seed->frozen_entity_world?nlohmann::json(*m_seed->frozen_entity_world):nlohmann::json(m_seed->world);
            j["actor"]=m_seed->owner.actor;j["generation"]=m_seed->publication_generation;j["selected"]=m_editor.selected()?nlohmann::json(m_editor.model().names[*m_editor.selected()]):nlohmann::json(nullptr);
            j["attachments"]=nlohmann::json::array();
            for(const auto& b:NativePhotoAttachments::get().capture({m_seed->owner.actor,m_seed->owner.entity,m_seed->owner.instance})){
                const auto bone=std::ranges::find(m_editor.model().mapping,int16_t(b.bone));
                j["attachments"].push_back({{"actor",b.actor},{"entity",b.entity},{"instance",b.instance},{"bone",bone==m_editor.model().mapping.end()?"":m_editor.model().names[size_t(bone-m_editor.model().mapping.begin())]},{"world",b.entry},{"links",b.links.size()}});
            }
            j["attachment_status"]=NativePhotoAttachments::get().status();j["attachment_guards"]=nlohmann::json::array();
            if(const auto f=NativePhotoAttachments::get().failure())j["attachment_failure"]={{"actor",f->actor},{"desired",f->desired},{"copied",f->copied},{"evaluated",f->evaluated},{"entity",f->entity},{"entity_guard",f->entity_guard},{"status",f->status}};
            for(const auto& b:m_attachments){Matrix actual{},entity{};read(b.instance+0x340,actual);read(b.entity+0x98,entity);
                j["attachment_guards"].push_back({{"actor",b.actor},{"entry",b.entry},{"applied",b.applied},{"entity_guard",b.entity_world},{"actual",actual},{"entity_actual",entity}});}
            std::vector<Matrix> world;if(vr_arm::hierarchy(m_applied,m_editor.model().parents,m_editor.model().root,world)){
                if(auto hand=m_editor.grab_hand();hand&&m_input.hands[*hand]){
                    const auto handle=std::ranges::find_if(m_editor.model().handles,[&](const auto& h){return h.bone==*m_editor.selected();});
                    if(handle!=m_editor.model().handles.end()){j["grab_hand"]=*hand;j["grab_distance_metres"]=vr_arm::length(vr_arm::sub(m_editor.node_point(*handle,world),vr_arm::position(*m_input.hands[*hand])))/m_input.units;}
                }
                j["handles"]=nlohmann::json::array();for(const auto& h:m_editor.model().handles)j["handles"].push_back({{"name",m_editor.model().names[h.bone]},{"point",m_editor.node_point(h,world)},{"unshifted_point",h.point(world)},{"matrix",world[h.bone]},{"finger",h.finger},{"weapon",h.weapon},{"anchored",m_editor.model().anchored(h)}});
                j["locals"]=m_applied;j["names"]=m_editor.model().names;j["parents"]=m_editor.model().parents;
                j["weapon_parents"]=nlohmann::json::object();for(const auto& weapon:m_editor.model().weapons)if(weapon.wrist)j["weapon_parents"][m_editor.model().names[weapon.bone]]=m_editor.model().names[*weapon.wrist];
            }
        }
        if(!m_frames.empty()){j["dispatch"]=m_frames.back().dispatch;j["markers"]=m_frames.back().markers.size();j["overlay_visible"]=!m_frames.back().markers.empty();}
        std::ofstream out{m_state};out<<j.dump();
    }catch(...){/* Optional diagnostic receipt never affects the eye or edit. */}
}
