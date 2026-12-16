#pragma once
#include "NativeOrdinaryLightVisibility.h"
#include "GameBuild.h"
#include "PerformanceTrace.h"
#include "SharedShadowView.h"
#include <string_view>

// Diagnostic native refresh branch: never patch cached resources or view state.
// Preparation precedes Scene, so authenticate against registered producer eyes.
class NativeOrdinaryShadowCache {
public:
    using Native=void(*)(uintptr_t,uintptr_t,uintptr_t,int32_t,uint8_t,uint8_t);
    using Pair=NativeCameraEntries::OrdinaryPair;
    using Provider=std::function<std::optional<Pair>(uintptr_t)>;
    enum class Refresh : uint8_t { native=0, left=1, right=2, both=3, guarded=4, shared=8 };
    struct SharedStats {
        uint64_t calls{},fallback{},seeds{},refits{},reused{},matched{},different{};
    };
    enum class GuardResult : uint8_t { reuse, native_request, unreadable, static_cache, no_reference, changed, count };
    struct GuardInput {
        // Compare the native split/fit inputs, including the camera world basis and clip planes.
        std::array<uint8_t,0x12c> camera{};
        std::array<uint8_t,0x100> light{};
        struct Cascade {
            uint32_t generation{};
            std::array<uint8_t,0x194> fit{};
            bool operator==(const Cascade&) const = default;
        };
        std::array<Cascade,8> cascades{};
        uintptr_t owner{},view{},record{};
        uint8_t count{};
        bool operator==(const GuardInput&) const = default;
    };
    struct GuardReference { GuardInput input; uint64_t pair{},render_id{}; };
    struct GuardStats {
        std::array<uint64_t,size_t(GuardResult::count)> decisions{};
        uint64_t reused_cascades{}, refit_cascades{};
    };
    static NativeOrdinaryShadowCache& get(){static auto* p=new NativeOrdinaryShadowCache;return *p;}
    // shading.txt modes that force the native cascade refit for both ordinary eyes.
    static bool refreshes(const std::string& mode){
        return mode=="light_union_shadow_refresh" || mode=="stereo_cubemaps" || mode=="native_reflections" ||
            mode=="light_union_shadow_refresh_ssr" || mode=="light_union_shadow_refresh_ssao" ||
            mode=="light_union_shadow_refresh_screen_shadows" || mode=="light_union_shadow_refresh_all" || mode=="light_union_shadow_refresh_native_volumetrics" ||
            mode=="light_union_shadow_refresh_native_shadow_lights" ||
            mode=="light_union_shadow_refresh_shared_spot_shadows";
    }
    static Refresh select_refresh(Refresh shading,std::string_view override_mode){
        if(override_mode=="native")return Refresh::native;
        if(override_mode=="left")return Refresh::left;
        if(override_mode=="right")return Refresh::right;
        if(override_mode=="both")return Refresh::both;
        if(override_mode=="guarded")return Refresh::guarded;
        if(override_mode=="shared")return Refresh::shared;
        return shading;
    }
    static GuardResult guard_decision(uint8_t native_refresh, const std::optional<GuardInput>& current,
                                      const GuardReference& previous, uint64_t pair,uint64_t render_id) {
        if(native_refresh)return GuardResult::native_request;
        if(!current)return GuardResult::unreadable;
        // A static-cache cascade can skip adding its primary depth camera. This
        // diagnostic still needs to validate the auxiliary cache-render camera
        // and the atlas contents the two eyes read.
        if(current->light[0xe0])return GuardResult::static_cache;
        if(!previous.pair || previous.pair+1!=pair || previous.render_id+1!=render_id)
            return GuardResult::no_reference;
        return *current==previous.input?GuardResult::reuse:GuardResult::changed;
    }
    static std::optional<GuardInput> guard_input(uintptr_t owner,uintptr_t view,uintptr_t light) {
        native_memory::Block<0xfb0> bytes;
        GuardInput input{};
        if(!bytes.read_from(light) || view>UINTPTR_MAX-0x160 ||
           !ordinary_scene_scope::read(view+0x34,input.camera))return {};
        const auto count=bytes.get<int32_t>(0xd4);
        // The builder defaults -1 to two cascades. Reject unknown layouts and bound the view's
        // user-clip list to the bytes covered by the camera comparison.
        uint32_t clips{};
        std::memcpy(&clips,input.camera.data()+0x88,sizeof(clips));
        if((count!=-1 && (count<1 || count>8)) || clips>20)return {};
        input.owner=owner;input.view=view;input.record=light;input.count=count==-1?2:uint8_t(count);
        std::copy_n(bytes.bytes.begin(),input.light.size(),input.light.begin());
        for(size_t i=0;i<input.count;++i){
            const size_t sub=0x100+i*0x1c0;
            input.cascades[i].generation=bytes.get<uint32_t>(sub+0xc);
            bytes.get(sub+0x10,input.cascades[i].fit);
        }
        return input;
    }
    static std::optional<Pair> pair_for_view(uintptr_t view){
        using E=NativeCameraEntries;using ordinary_scene_scope::read;
        for(const auto& state:E::get().status()){
            if(!state.valid || state.inflight || state.entries!=2 || state.list<0x160 || state.list>UINTPTR_MAX-0x2980c ||
               (view!=state.list+8 && view!=state.list+8+0xa60))continue;
            int32_t count{};if(!read(state.list+0x29808,count) || count<2 || count>64)continue;
            std::array<E::Entry,2> entries{};bool valid=true;
            for(size_t i=0;i<2;++i){auto& e=entries[i];e.address=state.list+8+i*0xa60;e.slot=int32_t(i);e.role=E::Role::main;uint64_t flags{};uint8_t id{};
                if(!read(e.address,flags) || (flags&0x50000044) || !read(e.address+0x33,id) || id!=i || !read(e.address+0x34,e.world)){valid=false;break;}
            }
            if(valid)if(auto pair=E::get().ordinary_pair(state.list-0x160,entries,state.revision);pair && E::get().current(*pair))return pair;
        }return {};
    }
    static std::optional<unsigned> identify(const Pair& pair,uintptr_t owner,uintptr_t light,uintptr_t view,uint8_t special){
        using ordinary_scene_scope::read;
        if(special || !owner || owner>UINTPTR_MAX-0x21000 || !NativeCameraEntries::get().current(pair))return {};
        unsigned eye{};if(view==pair.left.entry)eye=0;else if(view==pair.right.entry)eye=1;else return {};
        if(pair.left.slot!=0 || pair.right.slot!=1)return {};
        const auto block=owner+0x90+eye*0x3ed0;int32_t count{},kind{};
        if(!read(block,count) || count<1 || count>4 || light<block+0x10 ||
           (light-block-0x10)%0xfb0 || (light-block-0x10)/0xfb0>=size_t(count) ||
           !read(light+0xa4,kind) || kind!=1)return {};
        return eye;
    }
    bool install(void* target,Provider provider,std::function<uintptr_t()> owner,std::function<Refresh()> mode,uintptr_t caller=0){
        if(m_native || !target || !provider || !owner || !mode)return false;
        const auto init=MH_Initialize();if(init!=MH_OK && init!=MH_ERROR_ALREADY_INITIALIZED)return false;
        if(MH_CreateHook(target,reinterpret_cast<void*>(&on_call),reinterpret_cast<void**>(&m_native))!=MH_OK)return false;
        m_provider=std::move(provider);m_owner=std::move(owner);m_mode=std::move(mode);m_caller=caller;
        if(MH_EnableHook(target)==MH_OK)return true;MH_RemoveHook(target);m_native=nullptr;return false;
    }
    bool install_in_game(uintptr_t base,const std::filesystem::path& path,const std::filesystem::path& refresh_override={}){
        constexpr game_build::Code expected=game_build::hashed(0x1f7fb90,16,"0e28832ef3f04bc2dfa2a9d5859d0134a6340e62d1cba64d5ace5f1c8f753a07");
        std::array<uint8_t,16> bytes{};std::array<uint8_t,5> call{};
        if(!path.is_absolute() || !ordinary_scene_scope::read(base+game_build::rva(0x1f7fb90),bytes) || !game_build::code(0x1f7fb90,bytes,expected) ||
           !ordinary_scene_scope::read(base+game_build::rva(0x1f7d934),call) || !game_build::code(0x1f7d934,call,game_build::hashed(0x1f7d934,5,"886673f3c531af04ed6aa5fb4338496b05956606c29b8ad128bdb25806b92819")))return false;
        return install(reinterpret_cast<void*>(base+game_build::rva(0x1f7fb90)),pair_for_view,[base]{uintptr_t owner{};ordinary_scene_scope::read(base+game_build::rva(0x4faef88),owner);return owner;},
        [path,refresh_override,next=std::chrono::steady_clock::time_point{},shading=Refresh::native,choice=Refresh::native]()mutable{
            const auto now=std::chrono::steady_clock::now();if(now<next)return choice;next=now+std::chrono::seconds(1);
            std::ifstream file{path};std::string line;if(std::getline(file,line)){if(!line.empty() && line.back()=='\r')line.pop_back();shading=refreshes(line)?Refresh::both:Refresh::native;}
            choice=shading;
            if(refresh_override.is_absolute()){
                std::ifstream control{refresh_override};
                if(std::getline(control,line)){
                    if(!line.empty() && line.back()=='\r')line.pop_back();
                    choice=select_refresh(shading,line);
                }
            }
            return choice;
        },base+game_build::rva(0x1f7d939));
    }
    std::array<uint64_t,6> stats()const{std::lock_guard lock{m_mutex};return m_counts;}
    GuardStats guard_stats()const{std::lock_guard lock{m_mutex};return m_guard_stats;}
    SharedStats shared_stats()const{std::lock_guard lock{m_mutex};return m_shared_stats;}
private:
    struct SharedPair {
        std::optional<shared_shadow::View> view;
        std::array<shared_shadow::Camera,2> cameras;
        uintptr_t owner{};
        uint64_t render{};
        unsigned eligible_slots{},matched_slots{};
    };
    void prepare_shared(const Pair& pair,uintptr_t owner){
        const bool continuous=m_shared.owner==owner && m_shared.render+1==pair.left.render_id && m_shared.view;
        // A second sun can appear or disappear independently. Only carry over
        // slots with two matching native results from the preceding pair.
        m_shared.eligible_slots=continuous?m_shared.matched_slots:0;
        m_shared.matched_slots=0;
        m_shared.render=pair.left.render_id;
        m_shared.owner=owner;
        m_shared.view.reset();
        auto& cameras=m_shared.cameras;
        if(cameras[0].read_from(pair.left.entry) && cameras[1].read_from(pair.right.entry))
            m_shared.view=shared_shadow::envelope(cameras[0],cameras[1]);
    }
    struct Fit {
        std::array<vr_camera::Matrix,8> matrices{};
        int32_t count{};
        bool operator==(const Fit&)const=default;
    };
    struct FitPair {uint64_t pair{};unsigned eyes{};Fit first{};};
    void check_fit(uintptr_t light,unsigned eye,uint64_t pair,size_t slot){
        native_memory::Block<0xfb0> data;
        Fit fit{};
        const bool ok=data.read_from(light);
        if(ok)fit.count=data.get<int32_t>(0xf00);
        std::lock_guard lock{m_mutex};
        if(pair!=m_pair)return;
        if(fit.count<1 || fit.count>8)return;
        for(int i=0;i<fit.count;++i){
            const size_t sub=0x100+size_t(i)*0x1c0;
            data.get(sub+0xd0,fit.matrices[i]);
            for(float v:fit.matrices[i])if(!std::isfinite(v))return;
            if(data.get<uint8_t>(sub+9))++m_shared_stats.refits;
            else ++m_shared_stats.reused;
        }
        auto& record=m_fits[slot];
        if(record.pair!=pair)record={pair,1u<<eye,fit};
        else if(!(record.eyes&(1u<<eye))){
            record.eyes|=1u<<eye;
            if(record.first==fit){
                ++m_shared_stats.matched;
                m_shared.matched_slots|=1u<<slot;
            }else ++m_shared_stats.different;
        }
    }
    static void on_call(uintptr_t light,uintptr_t view,uintptr_t count,int32_t quality,uint8_t special,uint8_t refresh){
        auto& self=get();const auto caller=reinterpret_cast<uintptr_t>(_ReturnAddress());std::optional<unsigned> timed_eye;
        const uint8_t native_refresh=refresh;
        std::optional<GuardInput> guard;
        uint64_t guard_pair{},guard_render{};
        size_t guard_slot{};
        bool guarded_left=false;
        std::optional<shared_shadow::Camera> shared_camera;
        uint64_t shared_pair{};
        size_t shared_slot{};
        {std::lock_guard lock{self.m_mutex};++self.m_counts[0];}
        try{if(!self.m_caller || caller==self.m_caller){
            {std::lock_guard lock{self.m_mutex};++self.m_counts[1];}
            const auto pair=self.m_provider(view);const auto owner=self.m_owner();
            if(pair){
                {std::lock_guard lock{self.m_mutex};++self.m_counts[2];}
                const auto eye=identify(*pair,owner,light,view,special);
                if(eye && count==light+0xf00){
                    timed_eye=eye;
                    std::lock_guard lock{self.m_mutex};++self.m_counts[3];
                    const std::array<uint64_t,2> tokens{pair->left.token,pair->right.token};
                    if(tokens!=self.m_tokens || pair->left.render_id!=self.m_render){
                        const auto choice=self.m_mode();
                        if(choice!=self.m_choice)for(auto& reference:self.m_references)reference.pair=0;
                        self.m_choice=choice;self.m_tokens=tokens;++self.m_pair;
                        self.m_render=pair->left.render_id;
                        if(choice==Refresh::shared)self.prepare_shared(*pair,owner);
                        else self.m_shared.view.reset();
                    }
                    if(NativeCameraEntries::get().current(*pair)){
                        bool force=(uint8_t(self.m_choice)&(1u<<*eye))!=0;
                        if(self.m_choice==Refresh::shared){
                            auto& state=self.m_shared;
                            if(state.view && state.owner==owner){
                                shared_camera=state.cameras[*eye];
                                shared_shadow::apply(*shared_camera,*state.view);
                                shared_pair=self.m_pair;
                                shared_slot=(light-owner-0xa0-*eye*0x3ed0)/0xfb0;
                                ++self.m_shared_stats.calls;
                                force=!(state.eligible_slots&(1u<<shared_slot));
                                if(force)++self.m_shared_stats.seeds;
                            }else{
                                ++self.m_shared_stats.fallback;
                                force=true;
                            }
                        }
                        if(self.m_choice==Refresh::guarded){
                            force=true;
                            if(*eye==0){
                                guarded_left=true;guard_pair=self.m_pair;guard_render=pair->left.render_id;
                                guard_slot=(light-owner-0xa0)/0xfb0;
                                guard=guard_input(owner,view,light);
                                const auto result=guard_decision(native_refresh,guard,self.m_references[guard_slot],guard_pair,guard_render);
                                ++self.m_guard_stats.decisions[size_t(result)];
                                force=result!=GuardResult::reuse;
                                self.m_references[guard_slot].pair=0;
                            }
                        }
                        if(force){refresh=1;++self.m_counts[4+*eye];}
                        if(native_refresh && (self.m_choice==Refresh::guarded || self.m_choice==Refresh::shared))refresh=native_refresh;
                    }
                }
            }
        }}catch(...){}
        const bool detail=timed_eye && PerformanceTrace::get().probes();
        const auto start=detail?PerformanceTrace::now_ms():0;
        const auto input=shared_camera?reinterpret_cast<uintptr_t>(shared_camera->bytes.data()):view;
        self.m_native(light,input,count,quality,special,refresh);
        if(shared_camera)self.check_fit(light,*timed_eye,shared_pair,shared_slot);
        if(detail)PerformanceTrace::get().record(*timed_eye?"shadow_prepare_right_cpu":"shadow_prepare_left_cpu",start,PerformanceTrace::now_ms()-start,refresh);
        if(guarded_left && guard){
            // Record what the actual builder did. Seed reuse only from a forced fit, so
            // an observed reuse is followed by a fresh reference even at a static pose.
            native_memory::Block<0xfb0> after;
            if(!after.read_from(light) || after.get<int32_t>(0xf00)!=guard->count)return;
            const auto generation=after.get<uint32_t>(0xf4);
            bool complete=true;
            uint64_t refits=0;
            for(size_t i=0;i<guard->count;++i){
                const size_t sub=0x100+i*0x1c0;
                refits+=after.get<uint8_t>(sub+9)!=0;
                auto& cascade=guard->cascades[i];
                cascade.generation=after.get<uint32_t>(sub+0xc);
                after.get(sub+0x10,cascade.fit);
                complete&=cascade.generation==generation && after.get<uint8_t>(sub+0xa)==0;
            }
            std::lock_guard lock{self.m_mutex};
            self.m_guard_stats.refit_cascades+=refits;
            self.m_guard_stats.reused_cascades+=guard->count-refits;
            if(refresh && complete && refits==guard->count && self.m_pair==guard_pair)
                self.m_references[guard_slot]={std::move(*guard),guard_pair,guard_render};
        }
    }
    Native m_native{};Provider m_provider;std::function<uintptr_t()> m_owner;std::function<Refresh()> m_mode;uintptr_t m_caller{};
    mutable std::mutex m_mutex;std::array<uint64_t,6> m_counts{};std::array<uint64_t,2> m_tokens{};Refresh m_choice{Refresh::native};
    uint64_t m_pair{},m_render{};
    SharedPair m_shared{};
    SharedStats m_shared_stats{};
    std::array<FitPair,4> m_fits{};
    std::array<GuardReference,4> m_references{};
    GuardStats m_guard_stats{};
};
