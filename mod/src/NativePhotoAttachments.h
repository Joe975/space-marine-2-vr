#pragma once
#include "VrPoseEditor.h"
#include "GameBuild.h"
#include "NativeArmPoseInvalidation.h"
#include "NativeMemory.h"
#include <Windows.h>
#include <MinHook.h>
#include <atomic>
#include <mutex>

// Frozen visual children are separate native instances. Ownership comes from
// their actual parent tracker resolving to this Marine's mapped bone, never a
// weapon name, distance, shared class, or saved renderer descriptor.
namespace vr_photo_attachment {
using Matrix=vr_camera::Matrix;
using Read=std::function<bool(uintptr_t,void*,size_t)>;
struct Owner {uintptr_t actor{},entity{},instance{};bool operator==(const Owner&)const=default;};
struct Link {uintptr_t scene{},tracker{},method{},wrapper{},parent{};uint64_t handle{};bool operator==(const Link&)const=default;};
struct Binding {
    Owner owner;uintptr_t actor{},entity{},instance{},properties{};uint32_t bone{};
    std::vector<Link> links;Matrix entity_world{},entry{},parent_entry{},applied{};
};
inline std::optional<Binding> identify(const Owner& owner,uintptr_t actor,uintptr_t scene_method,uintptr_t bone_method,const Read& read){
    const auto get=[&](uintptr_t p,auto& value){return p>=0x10000&&p<0x800000000000&&read(p,&value,sizeof(value));};
    Binding b;b.owner=owner;b.actor=actor;uintptr_t instance{},entity{},properties{},parent_properties{};
    if(!owner.actor||actor==owner.actor||!get(owner.actor+0xd8,instance)||instance!=owner.instance||!get(owner.actor+0x38,entity)||entity!=owner.entity||
       !get(owner.actor+0x20,properties)||!properties||!get(instance+0x58,parent_properties)||properties!=parent_properties||
       !get(actor+0x38,b.entity)||!b.entity||!get(actor+0xd8,b.instance)||!b.instance||!get(actor+0x20,b.properties)||!b.properties||
       !get(b.instance+0x58,properties)||properties!=b.properties||!get(b.entity+0x98,b.entity_world)||!vr_camera::rigid(b.entity_world)||
       !get(b.instance+0x340,b.entry)||!vr_camera::rigid(b.entry))return {};
    auto scene=b.entity;
    for(size_t depth=0;depth<12;++depth){
        if(scene==owner.entity||std::ranges::any_of(b.links,[&](const Link& l){return l.scene==scene;}))return {};
        Link l;l.scene=scene;uintptr_t table{};
        if(!get(scene+0x20,l.tracker)||!l.tracker||!get(l.tracker,table)||!table||!get(table+0x48,l.method))return {};
        if(l.method==scene_method){
            if(!get(l.tracker+0xd0,l.wrapper)||!l.wrapper||!get(l.wrapper,l.parent)||!l.parent)return {};
            b.links.push_back(l);scene=l.parent;
        }else if(l.method==bone_method){
            if(!get(l.tracker+0xd8,l.handle)||(l.handle&0xffffffffffffULL)!=owner.instance||int16_t(l.handle>>48)<0)return {};
            b.bone=uint32_t(l.handle>>48);int32_t capacity{};uintptr_t worlds{};
            if(b.bone>=4096||!get(owner.instance+0xa8,capacity)||capacity<=int32_t(b.bone)||!get(owner.instance+0xc0,worlds)||!worlds||
               !get(worlds+size_t(b.bone)*sizeof(Matrix),b.parent_entry)||!vr_camera::rigid(b.parent_entry))return {};
            b.links.push_back(l);
            // A snapshot must remain linked throughout the read, including a
            // pooled actor/geometry changing between two individually valid reads.
            uintptr_t check{};Matrix matrix{};
            if(!get(owner.actor+0xd8,check)||check!=owner.instance||!get(owner.actor+0x38,check)||check!=owner.entity||
               !get(actor+0x38,check)||check!=b.entity||!get(actor+0xd8,check)||check!=b.instance||!get(actor+0x20,check)||check!=b.properties||
               !get(b.instance+0x58,check)||check!=b.properties||!get(b.instance+0x340,matrix)||matrix!=b.entry||
               !get(b.entity+0x98,matrix)||matrix!=b.entity_world||!get(worlds+size_t(b.bone)*sizeof(Matrix),matrix)||matrix!=b.parent_entry)return {};
            for(const auto& link:b.links){uintptr_t vtable{},method{};
                if(!get(link.scene+0x20,check)||check!=link.tracker||!get(link.tracker,vtable)||!get(vtable+0x48,method)||method!=link.method)return {};
                if(link.method==scene_method){if(!get(link.tracker+0xd0,check)||check!=link.wrapper||!get(link.wrapper,check)||check!=link.parent)return {};}
                else {uint64_t packed{};if(!get(link.tracker+0xd8,packed)||packed!=link.handle)return {};}
            }
            b.applied=b.entry;return b;
        }else return {};
    }
    return {};
}
// The bone of the owner's instance that an actor's scene parent chain ends at, if it does. No lock and
// no allocation, so the actor-update hook can ask it on every worker.
template<class Reader> std::optional<uint32_t> attached_bone(const Owner& owner,uintptr_t actor,uintptr_t scene_method,uintptr_t bone_method,const Reader& read){
    const auto get=[&](uintptr_t p,auto& value){return p>=0x10000&&p<0x800000000000&&read(p,&value,sizeof(value));};
    uintptr_t scene{};if(!owner.actor||actor==owner.actor||!get(actor+0x38,scene)||!scene)return {};
    for(size_t depth=0;depth<12;++depth){
        uintptr_t tracker{},table{},method{},wrapper{};
        if(scene==owner.entity||!get(scene+0x20,tracker)||!tracker||!get(tracker,table)||!table||!get(table+0x48,method))return {};
        if(method==bone_method){uint64_t handle{};if(!get(tracker+0xd8,handle)||(handle&0xffffffffffffULL)!=owner.instance||int16_t(handle>>48)<0)return {};return uint32_t(handle>>48);}
        if(method!=scene_method||!get(tracker+0xd0,wrapper)||!wrapper||!get(wrapper,scene)||!scene)return {};
    }
    return {};
}
// An actor's object name (replicated_hgun_bolt_pistol_authority_1), up to the first character that
// can't be read or isn't part of a name.
template<class Reader> std::string object_name(uintptr_t actor,const Reader& read){
    const auto get=[&](uintptr_t p,auto& value){return p>=0x10000&&p<0x800000000000&&read(p,&value,sizeof(value));};
    std::string out;uintptr_t properties{},text{};if(!get(actor+0x20,properties)||!get(properties+0x48,text))return out;
    for(std::array<char,16> part{};out.size()<96&&get(text+out.size(),part);)
        for(const char c:part){if(c<0x21||c>=0x7f)return out;out+=c;}
    return out;
}
// The part of identify() that turns away nearly every actor in a level. True for everything identify()
// accepts; a true answer still needs identify().
template<class Reader> bool maybe_attached(const Owner& owner,uintptr_t actor,uintptr_t scene_method,uintptr_t bone_method,const Reader& read){
    return attached_bone(owner,actor,scene_method,bone_method,read).has_value();
}
// Actors seen attached to the owner. The engine updates actors in parallel on every job worker, so
// observe() must not make them queue: only an actor that passes maybe_attached() takes the lock.
// Until 22 Dec 2026 every update ran identify() under it (docs/PERF_WORKER_HOOKS_2026-12-22.md).
class Candidates {
public:
    static constexpr size_t LIMIT=64;
    void owner(const Owner& value){
        std::lock_guard lock{m_mutex};if(value==m_owner)return;
        m_owner=value;m_actors.clear();
        m_actor.store(value.actor,std::memory_order_relaxed);m_entity.store(value.entity,std::memory_order_relaxed);m_instance.store(value.instance,std::memory_order_relaxed);
    }
    template<class Fast> void observe(uintptr_t actor,uintptr_t scene_method,uintptr_t bone_method,const Fast& fast,const Read& exact){
        // A torn owner (replaced between these loads) can only cost this one update; the check under
        // the lock uses the real owner, and the actor is seen again on its next update.
        const Owner now{m_actor.load(std::memory_order_relaxed),m_entity.load(std::memory_order_relaxed),m_instance.load(std::memory_order_relaxed)};
        if(!maybe_attached(now,actor,scene_method,bone_method,fast))return;
        std::lock_guard lock{m_mutex};
        if(std::ranges::find(m_actors,actor)!=m_actors.end())return;
        // Full: drop what has come off since, so a weapon picked up late still gets in.
        if(m_actors.size()>=LIMIT)std::erase_if(m_actors,[&](uintptr_t a){return !maybe_attached(m_owner,a,scene_method,bone_method,fast);});
        if(m_actors.size()>=LIMIT)return;
        if(identify(m_owner,actor,scene_method,bone_method,exact))m_actors.push_back(actor);
    }
    std::vector<uintptr_t> actors(const Owner& value){std::lock_guard lock{m_mutex};return value==m_owner?m_actors:std::vector<uintptr_t>{};}
private:
    std::mutex m_mutex;Owner m_owner;std::vector<uintptr_t> m_actors;
    std::atomic<uintptr_t> m_actor{},m_entity{},m_instance{};
};
inline bool same(const Binding& a,const Binding& b){return a.owner==b.owner&&a.actor==b.actor&&a.entity==b.entity&&a.instance==b.instance&&a.properties==b.properties&&
    a.bone==b.bone&&a.links==b.links&&a.entity_world==b.entity_world;}
struct Result {bool committed{},poisoned{};size_t changed{};};
using Current=std::function<bool(const Binding&,const Matrix&)>;
using Parent=std::function<std::optional<Matrix>(const Binding&)>;
using Write=std::function<bool(const Binding&,const Matrix&,const Matrix&)>;
inline Result apply(std::vector<Binding>& bindings,const Current& current,const Parent& parent,const Write& write){
    Result result;std::vector<Matrix> desired;desired.reserve(bindings.size());
    const auto matches=[&](const auto& b,const auto& world){try{return current(b,world);}catch(...){return false;}};
    const auto attempt=[&](const auto& b,const auto& before,const auto& after){try{return write(b,before,after);}catch(...){return false;}};
    for(const auto& b:bindings){
        if(!matches(b,b.applied))return result;std::optional<Matrix> p;try{p=parent(b);}catch(...){return result;}if(!p||!vr_camera::rigid(*p))return result;
        auto world=*p==b.parent_entry?b.entry:vr_pose::normalized(vr_camera::multiply(vr_camera::multiply(b.entry,vr_camera::inverse(b.parent_entry)),*p));
        if(!vr_camera::rigid(world))return result;desired.push_back(world);
    }
    std::vector<size_t> touched;
    for(size_t i=0;i<bindings.size();++i)if(desired[i]!=bindings[i].applied){
        touched.push_back(i);
        if(!attempt(bindings[i],bindings[i].applied,desired[i])){
            for(auto it=touched.rbegin();it!=touched.rend();++it){const auto index=*it;const auto& b=bindings[index];if(!matches(b,b.applied)&&!attempt(b,desired[index],b.applied))result.poisoned=true;}
            return result;
        }
    }
    for(size_t i=0;i<bindings.size();++i)bindings[i].applied=desired[i];result.committed=true;result.changed=touched.size();return result;
}
}

class NativePhotoAttachments {
public:
    using Binding=vr_photo_attachment::Binding;using Owner=vr_photo_attachment::Owner;
    struct Failure {uintptr_t actor{};vr_camera::Matrix desired{},copied{},evaluated{},entity{},entity_guard{};std::string status;};
    static NativePhotoAttachments& get(){static auto* value=new NativePhotoAttachments;return *value;}
    static bool read(uintptr_t p,void* out,size_t size){SIZE_T n{};return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(p),out,size,&n)&&n==size;}
    // No system call once a page is known readable; a fault answers false.
    static bool fast_read(uintptr_t p,void* out,size_t size){return native_memory::detail::ensure_readable(p,size)&&native_memory::detail::seh_memcpy(p,out,size);}
    void owner(const Owner& owner){m_candidates.owner(owner);}
    bool configure(HMODULE game){
        auto* base=reinterpret_cast<uint8_t*>(game);if(!base)return false;
        const auto* dos=reinterpret_cast<IMAGE_DOS_HEADER*>(base);const auto* nt=reinterpret_cast<IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);const auto stamp=nt->FileHeader.TimeDateStamp;
        constexpr game_build::Code update=game_build::hashed(0x134a7b0,16,"925ffbdd6772f3d9849624857e040f66bc73373866b7eef652dfb998a2388902");
        constexpr game_build::Code setter=game_build::hashed(0x1d92350,16,"fc65c25030149c1c535a802db8e2c93c9ce78afad90deb7f67f55c762476023e");
        const auto site=game_build::rva(stamp,update.reference);
        const auto set_site=game_build::rva(stamp,setter.reference);
        if(!site||!set_site||nt->OptionalHeader.SizeOfImage<std::max(site+update.size(),set_site+setter.size())||!game_build::code(stamp,update.reference,{base+site,update.size()},update)||
           !game_build::code(stamp,setter.reference,{base+set_site,setter.size()},setter))return false;
        // A separately owned child can service its own pending animation. Never
        // enable this for the Marine instance whose publication we are editing.
        m_set_world=reinterpret_cast<SetWorld>(base+set_site);m_evaluate=vr_arm_cache::bind(game,true,true,true);if(!m_evaluate)return false;
        m_scene_method=reinterpret_cast<uintptr_t>(base)+game_build::rva(stamp,0x18e4e60);m_bone_method=reinterpret_cast<uintptr_t>(base)+game_build::rva(stamp,0x134c2e0);
        const auto status=MH_Initialize();if(status!=MH_OK&&status!=MH_ERROR_ALREADY_INITIALIZED)return false;
        if(MH_CreateHook(base+site,reinterpret_cast<void*>(&hook),reinterpret_cast<void**>(&m_update))!=MH_OK)return false;
        if(MH_EnableHook(base+site)==MH_OK)return true;MH_RemoveHook(base+site);m_update=nullptr;return false;
    }
    std::vector<Binding> capture(const Owner& owner){
        std::vector<Binding> result;
        for(const auto actor:m_candidates.actors(owner))if(auto b=vr_photo_attachment::identify(owner,actor,m_scene_method,m_bone_method,read))result.push_back(*b);
        return result;
    }
    // Which bone each known attachment hangs from right now, without system calls.
    struct Attached {uintptr_t actor{};uint32_t bone{};bool operator==(const Attached&)const=default;};
    std::vector<Attached> attached(const Owner& owner){
        std::vector<Attached> result;
        for(const auto actor:m_candidates.actors(owner))if(const auto bone=vr_photo_attachment::attached_bone(owner,actor,m_scene_method,m_bone_method,&fast_read))result.push_back({actor,*bone});
        return result;
    }
    bool current(const Binding& binding,const vr_camera::Matrix& expected){
        const auto live=vr_photo_attachment::identify(binding.owner,binding.actor,m_scene_method,m_bone_method,read);
        if(live&&vr_photo_attachment::same(binding,*live)&&live->entry==expected)return true;
        std::lock_guard lock{m_mutex};m_status=!live?"identity_unavailable":live->entity_world!=binding.entity_world?"entity_changed":
            !vr_photo_attachment::same(binding,*live)?"links_changed":"root_changed";return false;
    }
    std::optional<vr_camera::Matrix> parent(const Binding& b)const{
        uintptr_t worlds{};vr_camera::Matrix matrix{};
        if(!read(b.owner.instance+0xc0,&worlds,sizeof(worlds))||!worlds||!read(worlds+size_t(b.bone)*sizeof(matrix),matrix.data(),sizeof(matrix)))return {};
        return matrix;
    }
    bool write(const Binding& b,const vr_camera::Matrix& expected,const vr_camera::Matrix& desired){
        if(!m_set_world||!m_evaluate)return false;
        EnterCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(b.instance+0x288));
        struct Leave{uintptr_t instance;~Leave(){LeaveCriticalSection(reinterpret_cast<CRITICAL_SECTION*>(instance+0x288));}}leave{b.instance};
        if(!current(b,expected))return false;
        vr_camera::Matrix copied{},root{},entity{};m_set_world(b.instance,desired.data(),0);read(b.instance+0x340,copied.data(),sizeof(copied));
        const auto evaluated=m_evaluate(b.instance);read(b.instance+0x340,root.data(),sizeof(root));read(b.entity+0x98,entity.data(),sizeof(entity));
        {std::lock_guard lock{m_mutex};m_status=evaluated.status;}
        const bool good=evaluated.valid&&evaluated.resolved&&current(b,desired);
        if(!good){std::lock_guard lock{m_mutex};if(!m_failure)m_failure=Failure{b.actor,desired,copied,root,entity,b.entity_world,m_status};}
        return good;
    }
    std::string status(){std::lock_guard lock{m_mutex};return m_status;}
    std::optional<Failure> failure(){std::lock_guard lock{m_mutex};return m_failure;}
    vr_photo_attachment::Result apply(std::vector<Binding>& bindings){
        return vr_photo_attachment::apply(bindings,[&](const auto& b,const auto& expected){return current(b,expected);},[&](const auto& b){return parent(b);},
            [&](const auto& b,const auto& expected,const auto& desired){return write(b,expected,desired);});
    }
private:
    void observe(uintptr_t actor){
        static const vr_photo_attachment::Read exact=&read;
        m_candidates.observe(actor,m_scene_method,m_bone_method,&fast_read,exact);
    }
    static void hook(void* actor,void* arguments){auto& self=get();self.m_update(actor,arguments);const auto error=GetLastError();try{self.observe(reinterpret_cast<uintptr_t>(actor));}catch(...){}SetLastError(error);}
    using Update=void(*)(void*,void*);Update m_update{};
    using SetWorld=void(*)(uintptr_t,const float*,uint32_t);SetWorld m_set_world{};
    std::function<vr_arm_cache::Receipt(uintptr_t)> m_evaluate;
    vr_photo_attachment::Candidates m_candidates;
    std::mutex m_mutex;uintptr_t m_scene_method{},m_bone_method{};
    std::string m_status;
    std::optional<Failure> m_failure;
};
