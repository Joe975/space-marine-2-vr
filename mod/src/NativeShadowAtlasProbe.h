#pragma once
#include "GameBuild.h"
#include "NativeOrdinarySceneScope.h"
#include "ShadowDepthCommandProbe.h"
#include <MinHook.h>
#include <intrin.h>
#include <atomic>

// Diagnostic written on patch 16.0. Publication and command recording are CPU evidence.
// A wrapper address alone does not identify a GPU write or a sampled tile.
class NativeShadowAtlasProbe {
public:
    using Descriptor=std::array<uint8_t,0x1c0>;
    struct Publication {
        uint64_t sequence{};
        int32_t cascade{-1};
        int16_t static_camera{-1};
        std::array<int16_t,2> primary{-1,-1},auxiliary{-1,-1};
        std::array<uint8_t,2> refit{},cached{};
        unsigned eyes{},matching_descriptor{};
        uintptr_t atlas{},cache{};
    };
    struct Stats {
        uint64_t publications{},static_writer{},conditional_reader{},unattributed{};
        std::array<uint64_t,2> readers{};
        std::array<uintptr_t,2> sources{};
        Publication last;
    };
    static NativeShadowAtlasProbe& get(){
        static auto* probe=new NativeShadowAtlasProbe;
        return *probe;
    }
    static unsigned matching_eyes(const Descriptor& shared,const std::array<Descriptor,2>& eyes,unsigned valid){
        unsigned mask{};
        for(size_t eye=0;eye<eyes.size();++eye)
            if((valid & (1u<<eye)) && shared==eyes[eye])mask|=1u<<eye;
        return mask;
    }
    // Reference-build RVAs (0x6ac3e716), translated by game_build like every other module. Written
    // on patch 16.0 at 0x1f8d5d0/0x1804902, 0x1f8da70/0x1f01e90, 0x1f8fba0/0x1f8ecb3 and moved to
    // the reference addresses in the 2026-12-09 port (docs/GAME_PATCH_2026-12-10.md).
    // {hooked function, the one call site whose callers are counted}
    inline static constexpr std::array<std::array<game_build::Code,2>,3> SITES{{
        {game_build::hashed(0x1f86ff0,16,"fc65c25030149c1c535a802db8e2c93c9ce78afad90deb7f67f55c762476023e"),
         game_build::hashed(0x17ff7d2,5,"0d98165a2e26f3e7b3a19910900feee1327330afa2fbd5bcbd91922293ee898b")},
        {game_build::hashed(0x1f87490,16,"910387d611f5f9c79f433b80b3e779542995d6b5cc399da69b3b45f860bce871"),
         game_build::hashed(0x1efb990,5,"cd9c7cb2f7b8333d16c69619af413b919a19d22020c65d7ce6d34945020c3132")},
        {game_build::hashed(0x1f895c0,16,"b743ea389c9e3f5c4f6ff38a97a46f8262e6f9db0f416e98138de77bbc96c03f"),
         game_build::hashed(0x1f886d3,5,"eca8f0527361e94fd904e60020125fe3cac2f8251a670ed0a1621037349306bb")},
    }};
    // Translated {function, call site} RVAs on the running build; 0 when any part is not verified.
    static std::array<std::array<uintptr_t,2>,3> resolve(uintptr_t base){
        std::array<std::array<uintptr_t,2>,3> out{};
        for(size_t i=0;i<SITES.size();++i)
            for(size_t j=0;j<2;++j){
                const auto& expected=SITES[i][j];
                const auto rva=game_build::rva(expected.reference);
                std::array<uint8_t,16> code{};
                if(!rva || !native_memory::read_bytes(base+rva,code.data(),expected.size()) ||
                   !game_build::code(expected.reference,{code.data(),expected.size()},expected))return {};
                out[i][j]=rva;
            }
        return out;
    }
    bool install(uintptr_t base){
        const auto sites=resolve(base);
        if(!sites[0][0])return false;
        const auto owner=game_build::rva(0x4faef88);
        if(!owner)return false;
        m_owner=base+owner;
        m_callers={base+sites[0][1]+5,base+sites[1][1]+5,base+sites[2][1]+5};
        const auto init=MH_Initialize();
        if(init!=MH_OK && init!=MH_ERROR_ALREADY_INITIALIZED)return false;
        const bool publish=hook(base+sites[0][0],reinterpret_cast<void*>(&publish_call),reinterpret_cast<void**>(&m_publish));
        const bool reader=hook(base+sites[1][0],reinterpret_cast<void*>(&reader_call),reinterpret_cast<void**>(&m_reader));
        const bool writer=hook(base+sites[2][0],reinterpret_cast<void*>(&writer_call),reinterpret_cast<void**>(&m_writer));
        m_installed=publish || reader || writer;
        return publish && reader && writer;
    }
    bool installed() const{return m_installed;}
    Stats stats() const{
        std::lock_guard lock{m_mutex};
        Stats result=m_stats;
        result.publications=m_publications.load(std::memory_order_relaxed);
        return result;
    }
private:
    using Publish=void(*)(uintptr_t);
    using Reader=void(*)(uintptr_t,uintptr_t,uintptr_t,uintptr_t,uintptr_t,uintptr_t,uint8_t);
    using Writer=void(*)(uintptr_t,uintptr_t);
    static bool hook(uintptr_t address,void* detour,void** original){
        auto* target=reinterpret_cast<void*>(address);
        if(MH_CreateHook(target,detour,original)!=MH_OK)return false;
        if(MH_EnableHook(target)==MH_OK)return true;
        MH_RemoveHook(target);
        return false;
    }
    bool owns(uintptr_t owner) const{
        uintptr_t current{};
        return owner && owner<UINTPTR_MAX-0x21000 && native_memory::read(m_owner,current) && current==owner;
    }
    static uintptr_t cached_texture(uintptr_t owner,int32_t cascade){
        uintptr_t texture{};
        if(cascade>=0 && cascade<3)native_memory::read(owner+0x30+size_t(cascade)*8,texture);
        return texture;
    }
    void sample_publication(uintptr_t owner,uint64_t sequence){
        Publication p;
        p.sequence=sequence;
        native_memory::read(owner+0x80,p.atlas);
        native_memory::read(owner+0x1fc52,p.static_camera);
        if(!native_memory::read(owner+0x1fe20,p.cascade) || p.cascade<0 || p.cascade>=3){
            std::lock_guard lock{m_mutex};m_stats.last=p;
            return;
        }
        p.cache=cached_texture(owner,p.cascade);
        Descriptor shared{};
        std::array<Descriptor,2> eyes{};
        if(!native_memory::read(owner+0x1fc60,shared))return;
        for(unsigned eye=0;eye<2;++eye){
            const auto block=owner+0xff60+eye*0x3ed0;
            int32_t lights{};
            if(!native_memory::read(block,lights) || lights<1 || lights>4)continue;
            for(int32_t n=0;n<lights;++n){
                const auto light=block+0x10+size_t(n)*0xfb0;
                int32_t kind{},cascades{};
                if(!native_memory::read(light+0xa4,kind) || kind!=1 ||
                   !native_memory::read(light+0xf00,cascades) || cascades<=p.cascade || cascades>8)continue;
                const auto sub=light+0x100+size_t(p.cascade)*0x1c0;
                if(!native_memory::read(sub,eyes[eye]))break;
                const auto& data=eyes[eye];
                std::memcpy(&p.primary[eye],data.data()+0x1b2,2);
                std::memcpy(&p.auxiliary[eye],data.data()+0x1b4,2);
                p.refit[eye]=data[9];p.cached[eye]=data[10];
                p.eyes|=1u<<eye;
                break;
            }
        }
        p.matching_descriptor=matching_eyes(shared,eyes,p.eyes);
        std::lock_guard lock{m_mutex};m_stats.last=p;
    }
    static void publish_call(uintptr_t owner){
        auto& self=get();
        const auto caller=reinterpret_cast<uintptr_t>(_ReturnAddress());
        self.m_publish(owner);
        if(caller!=self.m_callers[0] || !self.owns(owner))return;
        const auto sequence=1+self.m_publications.fetch_add(1,std::memory_order_relaxed);
        if(sequence==1 || sequence%61==0){
            if(ShadowDepthCommandProbe::requested()){
                uintptr_t resource{},after{};
                const auto wrapper=cached_texture(owner,2);
                if(wrapper && wrapper<=UINTPTR_MAX-0x280 &&
                   native_memory::read(wrapper+0x278,resource) &&
                   native_memory::read(wrapper+0x278,after) && resource==after)
                    ShadowDepthCommandProbe::get().watch(resource);
                else ShadowDepthCommandProbe::get().watch(0);
            }
            self.sample_publication(owner,sequence);
        }
    }
    static void reader_call(uintptr_t owner,uintptr_t context,uintptr_t a,uintptr_t b,
                            uintptr_t c,uintptr_t d,uint8_t e){
        auto& self=get();
        const auto caller=reinterpret_cast<uintptr_t>(_ReturnAddress());
        if(caller==self.m_callers[1] && self.owns(owner)){
            const auto scene=NativeRenderProbe::current_scene();
            const auto pair=NativeRenderProbe::current_ordinary_pair();
            std::lock_guard lock{self.m_mutex};
            ++self.m_stats.conditional_reader;
            if(scene && pair && scene->slot<2 &&
               scene->entry==(scene->slot?pair->right.entry:pair->left.entry)){
                int32_t cascade{-1};uint8_t cached{};
                const auto eye=scene->slot;
                ++self.m_stats.readers[eye];
                uintptr_t source{};
                native_memory::read(owner+0x88,source);
                if(native_memory::read(owner+0x1fe17,cached) && cached &&
                   native_memory::read(owner+0x1fe20,cascade))
                    if(const auto texture=cached_texture(owner,cascade))source=texture;
                self.m_stats.sources[eye]=source;
            }else ++self.m_stats.unattributed;
        }
        self.m_reader(owner,context,a,b,c,d,e);
    }
    static void writer_call(uintptr_t owner,uintptr_t context){
        auto& self=get();
        if(reinterpret_cast<uintptr_t>(_ReturnAddress())==self.m_callers[2] && self.owns(owner)){
            std::lock_guard lock{self.m_mutex};++self.m_stats.static_writer;
        }
        self.m_writer(owner,context);
    }
    uintptr_t m_owner{};
    std::array<uintptr_t,3> m_callers{};
    Publish m_publish{};Reader m_reader{};Writer m_writer{};
    bool m_installed{};
    mutable std::mutex m_mutex;
    std::atomic<uint64_t> m_publications{};
    Stats m_stats;
};
