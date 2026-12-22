#pragma once
#include "GameBuild.h"
#include "NativeHzbCulling.h"
#include "NativeOrdinarySceneScope.h"
#include <MinHook.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

// Test a light for the right eye every eighth frame, not every frame, while the left eye knows it is hidden.
// The engine's visibility table has one bit per view. With shared HZB culling the left eye's bit is
// occlusion-culled and the right eye's is only frustum-culled, so in Avarax the light job queued about
// 1,015 GPU light tests for the right eye against 125 for the left, and every extra one came back
// hidden (docs/PERF_WORKER_HOOKS_2026-12-22.md). NativeHzbControl filters the same bits for objects at
// submission; nothing did for lights.
//
// The left eye's bit alone can't drop a light: in about half of launches it is clear for some 100 lights
// the right eye really sees. So every skipped light is still tested in turn, and one that comes back
// visible is tested every frame again, like any other.
//
// 0x1efae60(lm, light, cam) queues one light's test for one view; its only caller is the light job,
// which reads the light's query result straight after. No test means no result (-1) and the job drops
// the light, which is what happened to it anyway a draw call later.
namespace stereo_light_cull {
constexpr size_t LIGHT_DESC=0x18,LIGHT_PROXY=0x70,LIGHT_INDEX=0x84,LIGHT_GROUP=0x8c,LIGHT_LISTED=0x8e;
constexpr size_t DESC_POSITION=0x30,DESC_RANGE_A=0x58,DESC_RANGE_B=0x5c,DESC_TYPE=0x6c,DESC_PARENT=0x204;
constexpr uint8_t POINT_LIGHT=0,SPOT_LIGHT=1;
// Part of a point light's range trusted when asking whether it reaches into the left eye's view: the
// engine may have tested smaller bounds than the full range.
constexpr float RANGE_SHARE=.5f;

// True only when a point inside both the sphere and the frustum was found, so a clear left-eye bit
// can't just mean "off the left eye's screen". False is always safe: the light keeps its test.
inline bool reaches_view(const uint8_t* frustum,const std::array<float,3>& centre,float radius){
    using namespace native_hzb_culling;
    int32_t count{};std::memcpy(&count,frustum,sizeof(count));
    if(count<4 || count>int32_t(MAX_PLANES) || !(radius>=0) || !std::isfinite(radius))return false;
    std::array<std::array<float,4>,MAX_PLANES> planes{};
    for(int32_t i=0;i<count;++i)std::memcpy(planes[size_t(i)].data(),frustum+sizeof(count)+size_t(i)*PLANE_SIZE,16);
    auto point=centre;
    for(int pass=0;pass<6;++pass){
        bool inside=true;
        for(int32_t i=0;i<count;++i){
            const auto& p=planes[size_t(i)];const float length2=p[0]*p[0]+p[1]*p[1]+p[2]*p[2];
            const float distance=p[0]*point[0]+p[1]*point[1]+p[2]*point[2]-p[3];
            if(!(length2>1e-12f) || !std::isfinite(distance))return false;
            if(distance>=0)continue;
            if(radius==0)return false;
            inside=false;
            // Just past the plane, so rounding can't leave the point outside it.
            const float step=(-distance+radius*.01f*std::sqrt(length2))/length2;
            for(size_t axis=0;axis<3;++axis)point[axis]+=p[axis]*step;
        }
        float moved{};for(size_t axis=0;axis<3;++axis){const float d=point[axis]-centre[axis];moved+=d*d;}
        if(!(moved<=radius*radius))return false;
        if(inside)return true;
    }
    return false;
}
// Which lights to test this frame, from what earlier tests found. One light job at a time.
class Recheck {
public:
    static constexpr uint64_t EVERY=8;    // frames between tests of a hidden light
    static constexpr uint64_t KEEP=30;    // frames a light stays on every-frame tests after its last visible result
    static constexpr uint64_t BRIDGE=8;   // frames a visible result stands in while the every-frame ones arrive
    static constexpr int32_t VISIBLE=2;   // the job's lowest passing result
    void next(){++m_job;if(m_seen.size()>1024)std::erase_if(m_seen,[&](const auto& s){return m_job-s.second.job>KEEP;});}
    bool test(uintptr_t light,uint32_t index)const{
        const auto at=m_seen.find(light);
        return (at!=m_seen.end() && m_job-at->second.job<=KEEP) || (m_job+index)%EVERY==0;
    }
    // The result the job should see for a light this class decides on.
    int32_t result(uintptr_t light,int32_t native){
        if(native>=VISIBLE){m_seen[light]={m_job,native};return native;}
        if(native>=0)return native;
        const auto at=m_seen.find(light);
        return at!=m_seen.end() && m_job-at->second.job<=BRIDGE?at->second.result:native;
    }
private:
    struct Seen {uint64_t job{};int32_t result{};};
    std::unordered_map<uintptr_t,Seen> m_seen;uint64_t m_job{};
};
// mask: the light's bits in the visibility table, one per view.
inline bool hidden_from_left(uint64_t mask,const uint8_t* left_frustum,uint8_t type,const std::array<float,3>& centre,float range){
    if(!native_hzb_culling::inherit_candidate(mask) || (type!=POINT_LIGHT && type!=SPOT_LIGHT))return false;
    return reaches_view(left_frustum,centre,type==POINT_LIGHT?range*RANGE_SHARE:0);
}
}

class NativeOrdinaryLightCull {
    struct State {const uint8_t* left_frustum{};uintptr_t candidate{};uint32_t seen{},candidates{},skips{},visible{};};
public:
    using Prepare=void(*)(uintptr_t,uintptr_t,uint32_t,uintptr_t);
    using Resolve=uintptr_t(*)(uintptr_t);
    static constexpr uintptr_t VISIBILITY_OFF_RVA=0x4faefb0;
    static NativeOrdinaryLightCull& get(){static auto* p=new NativeOrdinaryLightCull;return *p;}
    static std::optional<bool> parse(std::string_view line){
        if(!line.empty() && line.back()=='\r')line.remove_suffix(1);
        if(line=="shared")return true;if(line=="native")return false;return std::nullopt;
    }
    // shares: the eyes are close and the HZB mode lets the right eye inherit from the left.
    // visibility_off: the engine's own switch that ignores the visibility table.
    bool install(void* prepare,Resolve resolve,bool(*shares)(),const uint8_t* visibility_off,std::filesystem::path control={}){
        if(m_prepare || !prepare || !resolve || !shares || !visibility_off || (!control.empty() && !control.is_absolute()))return false;
        const auto init=MH_Initialize();if(init!=MH_OK && init!=MH_ERROR_ALREADY_INITIALIZED)return false;
        m_resolve=resolve;m_shares=shares;m_visibility_off=visibility_off;m_control=std::move(control);
        if(MH_CreateHook(prepare,reinterpret_cast<void*>(&on_prepare),reinterpret_cast<void**>(&m_prepare))!=MH_OK){m_prepare=nullptr;return false;}
        if(MH_EnableHook(prepare)==MH_OK)return true;
        MH_RemoveHook(prepare);m_prepare=nullptr;return false;
    }
    bool install_in_game(uintptr_t base,bool(*shares)(),std::filesystem::path control={}){
        constexpr auto prepare=game_build::hashed(0x1efae60,16,"3f8510cf75e6358b11eb586b66d90ccf5031e986abc4cf4636db267aaedea0dc");
        constexpr auto resolver=game_build::hashed(0x1edeaa0,16,"81a5b8c39e7e28c231944655e77d37fa660e28f35aa897014508f0bb5e9f72b0");
        const auto a=game_build::rva(0x1efae60),b=game_build::rva(0x1edeaa0),off=game_build::rva(VISIBILITY_OFF_RVA);std::array<uint8_t,16> x{},y{};
        if(!a || !b || !off || !ordinary_scene_scope::read(base+a,x) || !game_build::code(0x1efae60,x,prepare) ||
           !ordinary_scene_scope::read(base+b,y) || !game_build::code(0x1edeaa0,y,resolver))return false;
        return install(reinterpret_cast<void*>(base+a),reinterpret_cast<Resolve>(base+b),shares,reinterpret_cast<const uint8_t*>(base+off),std::move(control));
    }
    bool installed()const{return m_prepare!=nullptr;}
    bool enabled()const{return m_enabled.load(std::memory_order_relaxed);}
    // [right-eye lights seen, hidden from the left eye, tests skipped, hidden from the left eye but visible to the right]
    std::array<uint64_t,4> stats()const{return {m_seen.load(),m_candidates.load(),m_skipped.load(),m_visible.load()};}
    // One authenticated stereo light job on this thread. `list` is the render list both views live in.
    class Job {
    public:
        Job(uintptr_t list,bool authenticated):m_previous(s_state){s_state={};if(list && authenticated)m_lock=get().begin(list);}
        ~Job(){get().end();s_state=m_previous;}
        Job(const Job&)=delete;Job& operator=(const Job&)=delete;
    private:
        State m_previous;std::unique_lock<std::mutex> m_lock;
    };
    // The light job's query straight after on_prepare. Empty unless it is for the light this class just
    // decided on; then the right eye's own result settles it, because the left eye didn't test the light.
    template<class Query> static std::optional<int32_t> answer(uintptr_t light,int8_t eye,Query&& query){
        if(!s_state.candidate)return {};
        const auto candidate=s_state.candidate;s_state.candidate=0;
        if(eye!=1 || light!=(candidate&~uintptr_t(7)))return {};
        const auto result=get().m_recheck.result(candidate,query());
        if(result>=stereo_light_cull::Recheck::VISIBLE)++s_state.visible;
        return result;
    }
private:
    std::unique_lock<std::mutex> begin(uintptr_t list){
        if(!m_prepare)return {};
        std::unique_lock lock{m_mutex,std::try_to_lock};if(!lock)return {};
        if(!m_control.empty()){const auto now=std::chrono::steady_clock::now();if(now>=m_next){m_next=now+std::chrono::seconds(1);
            std::ifstream file{m_control};std::string line;if(std::getline(file,line))if(const auto on=parse(line))m_enabled.store(*on,std::memory_order_relaxed);}}
        if(!enabled() || *m_visibility_off || !m_shares())return {};
        m_recheck.next();
        s_state.left_frustum=reinterpret_cast<const uint8_t*>(list+native_hzb_culling::LIST_ENTRIES+native_hzb_culling::ENTRY_FRUSTUM);
        return lock;
    }
    void end(){
        if(!s_state.seen)return;
        m_seen.fetch_add(s_state.seen,std::memory_order_relaxed);m_candidates.fetch_add(s_state.candidates,std::memory_order_relaxed);
        m_skipped.fetch_add(s_state.skips,std::memory_order_relaxed);m_visible.fetch_add(s_state.visible,std::memory_order_relaxed);
    }
    static void on_prepare(uintptr_t lm,uintptr_t light,uint32_t camera,uintptr_t unused){
        auto& self=get();
        if(camera==1 && s_state.left_frustum && self.skip(light))return;
        self.m_prepare(lm,light,camera,unused);
    }
    template<class T> static T at(uintptr_t address){T value;std::memcpy(&value,reinterpret_cast<const void*>(address),sizeof(value));return value;}
    // Plain loads: the job read every one of these for this light just before the call.
    bool skip(uintptr_t light)const{
        using namespace stereo_light_cull;
        ++s_state.seen;s_state.candidate=0;
        const auto desc=at<uintptr_t>(light+LIGHT_DESC);
        if(!desc || !at<uint8_t>(light+LIGHT_LISTED) || at<int32_t>(desc+DESC_PARENT)!=-1)return false;
        const auto type=at<uint8_t>(desc+DESC_TYPE);if(type!=POINT_LIGHT && type!=SPOT_LIGHT)return false;
        const auto index=at<int32_t>(light+LIGHT_INDEX);const auto group=at<int8_t>(light+LIGHT_GROUP);
        if(index<0 || group<0 || group>31)return false;
        const auto table=m_resolve(light+LIGHT_PROXY);if(!table)return false;
        const auto bank=at<uintptr_t>(table+size_t(group+4)*0x20);if(!bank)return false;
        const auto mask=at<uint64_t>(bank+size_t(index)*0x20);
        if(!hidden_from_left(mask,s_state.left_frustum,type,at<std::array<float,3>>(desc+DESC_POSITION),at<float>(desc+DESC_RANGE_A)*at<float>(desc+DESC_RANGE_B)))return false;
        ++s_state.candidates;s_state.candidate=light;
        if(m_recheck.test(light,uint32_t(index)))return false;
        ++s_state.skips;return true;
    }
    Prepare m_prepare{};Resolve m_resolve{};bool(*m_shares)(){};const uint8_t* m_visibility_off{};
    std::filesystem::path m_control;std::chrono::steady_clock::time_point m_next{};
    std::atomic<bool> m_enabled{true};std::atomic<uint64_t> m_seen{},m_candidates{},m_skipped{},m_visible{};
    std::mutex m_mutex;stereo_light_cull::Recheck m_recheck;
    inline static thread_local State s_state;
};
