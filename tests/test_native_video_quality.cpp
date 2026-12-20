#include "NativeVideoQualityControl.h"
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}

struct FakeVideoQuality {
    alignas(16) std::array<uint8_t,0x400> mem{};
    uintptr_t base()const{return reinterpret_cast<uintptr_t>(mem.data());}
    template<class T> void put(size_t off,const T& v){std::memcpy(mem.data()+off,&v,sizeof(T));}
    template<class T> T get(size_t off)const{T v{};std::memcpy(&v,mem.data()+off,sizeof(T));return v;}
    void set_slot_f(size_t slot_off,const char* name,float val){
        put(slot_off+0x08,reinterpret_cast<uintptr_t>(name));
        put(slot_off+0x10,val);
    }
    void set_slot_i(size_t slot_off,const char* name,int32_t val){
        put(slot_off+0x08,reinterpret_cast<uintptr_t>(name));
        put(slot_off+0x10,val);
    }
    void set_slot_b(size_t slot_off,const char* name,uint8_t val){
        put(slot_off+0x08,reinterpret_cast<uintptr_t>(name));
        put(slot_off+0x10,val);
    }
};
}

int main(){try{
    using namespace native_video_quality;
    FakeVideoQuality vq;
    // Populate all 15 slots at the real Retail.exe offsets (including realistic defaults).
    vq.set_slot_f(0x68,"VideoQuality.GPUPlacementHideDistanceScale",1.0f);
    vq.set_slot_f(0x80,"VideoQuality.GPUPlacementHideSMDistanceScale",1.0f);
    vq.set_slot_f(0x98,"VideoQuality.GPUPlacementDensityReductionCoeff",1.0f);
    vq.set_slot_i(0xe0,"VideoQuality.LODBias",0);
    vq.set_slot_f(0xf8,"VideoQuality.LODDistanceScale",1.0f);
    vq.set_slot_f(0x110,"VideoQuality.HideDistanceScale",1.0f);
    vq.set_slot_f(0x128,"VideoQuality.ShadowHideDistanceScale",1.0f);
    vq.set_slot_b(0x170,"VideoQuality.UseCapsuleShadows",1);
    vq.set_slot_b(0x1a0,"VideoQuality.UseSSSBlur",1);
    vq.set_slot_b(0x1b8,"VideoQuality.UseSSR",1);
    vq.set_slot_b(0x1d0,"VideoQuality.UseSSAO",1);
    vq.set_slot_b(0x1e8,"VideoQuality.UseScreenSpaceShadows",1);
    vq.set_slot_b(0x200,"VideoQuality.UseWaterSim",1);
    vq.set_slot_b(0x218,"VideoQuality.UseCovering",1);
    vq.set_slot_b(0x260,"VideoQuality.UseDistortionMask",1);

    Controller ctrl;
    ctrl.set_config(for_preset(Preset::vr_low));
    const auto s1=ctrl.apply(vq.base());
    require(s1.discovered==FIELDS,"all 15 VideoQuality slots discovered by name");
    require(s1.applied==11 && s1.writes==11 && s1.errors==0,"vr_low applies 11 overrides cleanly");
    require(vq.get<int32_t>(0xf0)==1,"vr_low sets LODBias=1");
    require(vq.get<float>(0x108)==0.65f,"vr_low sets LODDistanceScale=0.65");
    require(vq.get<float>(0x120)==0.70f,"vr_low sets HideDistanceScale=0.70");
    require(vq.get<uint8_t>(0x1c8)==0 && vq.get<uint8_t>(0x1e0)==1,"vr_low disables SSR while leaving SSAO native");

    // Re-applying same config is a zero-write idempotent check.
    const auto s2=ctrl.apply(vq.base());
    require(s2.writes==0 && s2.applied==11,"idempotent re-apply performs zero writes");

    // Switching to vr_ultra_low applies all 15 overrides.
    ctrl.set_config(for_preset(Preset::vr_ultra_low));
    const auto s3=ctrl.apply(vq.base());
    require(s3.applied==FIELDS && vq.get<int32_t>(0xf0)==2 && vq.get<uint8_t>(0x1e0)==0,"vr_ultra_low overrides all 15 slots");

    // Switching back to native restores original captured values exactly.
    ctrl.set_config(for_preset(Preset::native));
    const auto s4=ctrl.apply(vq.base());
    require(s4.applied==0 && vq.get<int32_t>(0xf0)==0 && vq.get<float>(0x108)==1.0f && vq.get<uint8_t>(0x1c8)==1 && vq.get<uint8_t>(0x1e0)==1,
            "native restores every slot back to original captured values");

    // Custom control file parsing: preset + per-field override + malformed refusal.
    const auto parsed=parse_control_text("preset=vr_low\nlod_bias=3\nhide_distance_scale=0.4\nuse_ssr=native\n");
    require(parsed.has_value(),"custom control text parses");
    ctrl.set_config(*parsed);
    ctrl.apply(vq.base());
    require(vq.get<int32_t>(0xf0)==3 && vq.get<float>(0x120)==0.4f && vq.get<uint8_t>(0x1c8)==1,"custom overrides and native fallback work");
    require(!parse_control_text("lod_bias=99\n").has_value(),"out-of-range lod_bias rejected");
    require(!parse_control_text("hide_distance_scale=0.001\n").has_value(),"out-of-range scale rejected");
    require(!parse_control_text("unknown_field=1\n").has_value(),"unknown field rejected");
    require(ctrl.restore()==10 && vq.get<int32_t>(0xf0)==0 && vq.get<float>(0x120)==1.0f,"restore() returns every modified slot to native");

    // Shifted offsets (+0x18) still discover cleanly by name; bogus name is refused.
    FakeVideoQuality shifted;
    shifted.set_slot_i(0xf8,"VideoQuality.LODBias",0);
    shifted.set_slot_f(0x110,"VideoQuality.NotRealScale",1.0f);
    Controller ctrl2;
    ctrl2.set_config(for_preset(Preset::vr_extreme));
    const auto s5=ctrl2.apply(shifted.base());
    require(s5.discovered==1 && s5.applied==1 && shifted.get<int32_t>(0x108)==3 && shifted.get<float>(0x120)==1.0f,
            "name-verified discovery adapts to shifted offsets and ignores unknown slots");

    // Control file polling test.
    const auto path=std::filesystem::temp_directory_path()/("sm2vr-vq-"+std::to_string(GetCurrentProcessId())+".txt");
    {std::ofstream f{path};f<<"vr_low\n";}
    Controller file_ctrl;
    require(file_ctrl.configure(path) && !file_ctrl.configure("relative.txt"),"absolute control path required");
    require(file_ctrl.poll_file(1000.0) && file_ctrl.config().preset==Preset::vr_low,"poll reads initial preset");
    require(!file_ctrl.poll_file(1500.0),"poll throttles to 1 Hz");
    std::filesystem::remove(path);

    std::cout<<"native video quality control: discovery, presets, overrides, bounds and restore PASS\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
