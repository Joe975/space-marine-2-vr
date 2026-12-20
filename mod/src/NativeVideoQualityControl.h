#pragma once
#include "FileStamp.h"
#include "GameBuild.h"
#include "NativeMemory.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

// Opt-in live override of the engine's VideoQuality manager slots ([base + game_build::rva(0x4d62e40)]).
// Each slot stores its exact "VideoQuality.<Name>" string pointer at +0x08 and its live value at +0x10.
// Discovery verifies every slot by its exact name string before writing anything, captures the native
// value on first sight, and restores every modified slot on `native` or restore(). Never touches video.cfg.
namespace native_video_quality {
constexpr uintptr_t OWNER_RVA=0x4d62e40;
constexpr size_t SCAN_BEGIN=0x50, SCAN_END=0x320, SCAN_STEP=0x8, MAX_NAME=64;

enum class Preset:uint32_t { native, vr_low, vr_ultra_low, vr_extreme };
enum class Kind:uint32_t { f32, i32, u8 };

enum class Field:size_t {
    gpu_placement_hide,
    gpu_placement_sm_hide,
    gpu_placement_density,
    lod_bias,
    lod_distance_scale,
    hide_distance_scale,
    shadow_hide_distance_scale,
    use_capsule_shadows,
    use_sss_blur,
    use_ssr,
    use_ssao,
    use_screen_shadows,
    use_water_sim,
    use_covering,
    use_distortion_mask,
    count
};
constexpr size_t FIELDS=size_t(Field::count);

struct Spec {
    Field field;
    const char* native_name;
    const char* key;
    Kind kind;
};

constexpr std::array<Spec,FIELDS> SPECS{{
    {Field::gpu_placement_hide,         "VideoQuality.GPUPlacementHideDistanceScale",     "gpu_placement_hide",        Kind::f32},
    {Field::gpu_placement_sm_hide,      "VideoQuality.GPUPlacementHideSMDistanceScale",   "gpu_placement_sm_hide",     Kind::f32},
    {Field::gpu_placement_density,      "VideoQuality.GPUPlacementDensityReductionCoeff", "gpu_placement_density",     Kind::f32},
    {Field::lod_bias,                   "VideoQuality.LODBias",                           "lod_bias",                  Kind::i32},
    {Field::lod_distance_scale,         "VideoQuality.LODDistanceScale",                  "lod_distance_scale",        Kind::f32},
    {Field::hide_distance_scale,        "VideoQuality.HideDistanceScale",                 "hide_distance_scale",       Kind::f32},
    {Field::shadow_hide_distance_scale, "VideoQuality.ShadowHideDistanceScale",           "shadow_hide_distance_scale",Kind::f32},
    {Field::use_capsule_shadows,        "VideoQuality.UseCapsuleShadows",                 "use_capsule_shadows",       Kind::u8},
    {Field::use_sss_blur,               "VideoQuality.UseSSSBlur",                        "use_sss_blur",              Kind::u8},
    {Field::use_ssr,                    "VideoQuality.UseSSR",                            "use_ssr",                   Kind::u8},
    {Field::use_ssao,                   "VideoQuality.UseSSAO",                           "use_ssao",                  Kind::u8},
    {Field::use_screen_shadows,         "VideoQuality.UseScreenSpaceShadows",             "use_screen_shadows",        Kind::u8},
    {Field::use_water_sim,              "VideoQuality.UseWaterSim",                       "use_water_sim",             Kind::u8},
    {Field::use_covering,               "VideoQuality.UseCovering",                       "use_covering",              Kind::u8},
    {Field::use_distortion_mask,        "VideoQuality.UseDistortionMask",                 "use_distortion_mask",       Kind::u8},
}};

struct Value {
    Kind kind{Kind::f32};
    float f{};
    int32_t i{};
    uint8_t b{};
    bool operator==(const Value& o)const{
        if(kind!=o.kind)return false;
        if(kind==Kind::f32)return std::memcmp(&f,&o.f,sizeof(f))==0;
        if(kind==Kind::i32)return i==o.i;
        return b==o.b;
    }
};

struct Config {
    Preset preset{Preset::native};
    std::array<std::optional<Value>,FIELDS> values{};
    bool operator==(const Config&)const=default;
};

inline const char* preset_name(Preset p){
    switch(p){
        case Preset::native: return "native";
        case Preset::vr_low: return "vr_low";
        case Preset::vr_ultra_low: return "vr_ultra_low";
        case Preset::vr_extreme: return "vr_extreme";
    }
    return "native";
}

inline std::optional<Preset> parse_preset(std::string_view text){
    while(!text.empty() && (text.back()=='\r' || text.back()=='\n' || text.back()==' ' || text.back()=='\t')) text.remove_suffix(1);
    while(!text.empty() && (text.front()==' ' || text.front()=='\t')) text.remove_prefix(1);
    if(text=="native" || text=="off") return Preset::native;
    if(text=="vr_low" || text=="low") return Preset::vr_low;
    if(text=="vr_ultra_low" || text=="ultra_low") return Preset::vr_ultra_low;
    if(text=="vr_extreme" || text=="extreme") return Preset::vr_extreme;
    return std::nullopt;
}

inline Config for_preset(Preset preset){
    Config c; c.preset=preset;
    auto set_f=[&](Field f,float v){c.values[size_t(f)]=Value{Kind::f32,v,0,0};};
    auto set_i=[&](Field f,int32_t v){c.values[size_t(f)]=Value{Kind::i32,0,v,0};};
    auto set_b=[&](Field f,uint8_t v){c.values[size_t(f)]=Value{Kind::u8,0,0,v};};
    if(preset==Preset::native) return c;
    if(preset==Preset::vr_low){
        set_i(Field::lod_bias,1);
        set_f(Field::lod_distance_scale,0.65f);
        set_f(Field::hide_distance_scale,0.70f);
        set_f(Field::shadow_hide_distance_scale,0.55f);
        set_f(Field::gpu_placement_hide,0.60f);
        set_f(Field::gpu_placement_sm_hide,0.45f);
        set_f(Field::gpu_placement_density,0.50f);
        set_b(Field::use_capsule_shadows,0);
        set_b(Field::use_sss_blur,0);
        set_b(Field::use_ssr,0);
        set_b(Field::use_distortion_mask,0);
    }else if(preset==Preset::vr_ultra_low){
        set_i(Field::lod_bias,2);
        set_f(Field::lod_distance_scale,0.45f);
        set_f(Field::hide_distance_scale,0.50f);
        set_f(Field::shadow_hide_distance_scale,0.35f);
        set_f(Field::gpu_placement_hide,0.40f);
        set_f(Field::gpu_placement_sm_hide,0.25f);
        set_f(Field::gpu_placement_density,0.25f);
        set_b(Field::use_capsule_shadows,0);
        set_b(Field::use_sss_blur,0);
        set_b(Field::use_ssr,0);
        set_b(Field::use_ssao,0);
        set_b(Field::use_screen_shadows,0);
        set_b(Field::use_water_sim,0);
        set_b(Field::use_covering,0);
        set_b(Field::use_distortion_mask,0);
    }else if(preset==Preset::vr_extreme){
        set_i(Field::lod_bias,3);
        set_f(Field::lod_distance_scale,0.30f);
        set_f(Field::hide_distance_scale,0.35f);
        set_f(Field::shadow_hide_distance_scale,0.20f);
        set_f(Field::gpu_placement_hide,0.25f);
        set_f(Field::gpu_placement_sm_hide,0.10f);
        set_f(Field::gpu_placement_density,0.10f);
        set_b(Field::use_capsule_shadows,0);
        set_b(Field::use_sss_blur,0);
        set_b(Field::use_ssr,0);
        set_b(Field::use_ssao,0);
        set_b(Field::use_screen_shadows,0);
        set_b(Field::use_water_sim,0);
        set_b(Field::use_covering,0);
        set_b(Field::use_distortion_mask,0);
    }
    return c;
}

inline std::optional<Value> parse_field_value(Kind kind,std::string_view raw){
    std::string s{raw};
    if(s.empty())return std::nullopt;
    try{
        size_t pos{};
        if(kind==Kind::f32){
            const float v=std::stof(s,&pos);
            if(pos!=s.size() || !std::isfinite(v) || v<0.05f || v>4.0f)return std::nullopt;
            return Value{Kind::f32,v,0,0};
        }
        if(kind==Kind::i32){
            const int v=std::stoi(s,&pos);
            if(pos!=s.size() || v<-2 || v>4)return std::nullopt;
            return Value{Kind::i32,0,int32_t(v),0};
        }
        if(s=="0" || s=="false")return Value{Kind::u8,0,0,0};
        if(s=="1" || s=="true")return Value{Kind::u8,0,0,1};
        return std::nullopt;
    }catch(...){return std::nullopt;}
}

inline std::optional<Config> parse_control_text(std::string_view text){
    auto trim=[](std::string_view v){
        while(!v.empty() && (v.front()==' ' || v.front()=='\t' || v.front()=='\r'))v.remove_prefix(1);
        while(!v.empty() && (v.back()==' ' || v.back()=='\t' || v.back()=='\r'))v.remove_suffix(1);
        return v;
    };
    Config out=for_preset(Preset::native);
    bool saw_any=false;
    size_t start=0;
    while(start<=text.size()){
        const auto nl=text.find('\n',start);
        auto line=trim(nl==std::string_view::npos?text.substr(start):text.substr(start,nl-start));
        start=(nl==std::string_view::npos)?text.size()+1:nl+1;
        if(line.empty() || line.front()=='#')continue;
        const auto eq=line.find('=');
        if(eq==std::string_view::npos){
            const auto p=parse_preset(line);
            if(!p)return std::nullopt;
            out=for_preset(*p);saw_any=true;continue;
        }
        const auto k=trim(line.substr(0,eq)), v=trim(line.substr(eq+1));
        if(k=="preset"){
            const auto p=parse_preset(v);if(!p)return std::nullopt;
            out=for_preset(*p);saw_any=true;continue;
        }
        bool matched=false;
        for(const auto& spec:SPECS){
            if(k==spec.key){
                if(v=="native"){out.values[size_t(spec.field)].reset();matched=true;saw_any=true;break;}
                const auto parsed=parse_field_value(spec.kind,v);
                if(!parsed)return std::nullopt;
                out.values[size_t(spec.field)]=*parsed;matched=true;saw_any=true;break;
            }
        }
        if(!matched)return std::nullopt;
    }
    return saw_any?std::optional{out}:std::nullopt;
}

class Controller {
public:
    struct Slot {
        uintptr_t value_address{};
        Value original{};
        bool discovered{};
        bool modified{};
    };
    struct Status {
        uintptr_t owner{};
        size_t discovered{}, applied{}, writes{}, errors{};
        Preset preset{Preset::native};
    };

    bool configure(const std::filesystem::path& path,std::optional<Preset> initial=std::nullopt){
        if(!path.empty() && !path.is_absolute())return false;
        m_path=path;m_stamp={};m_next_ms=0;
        if(initial){m_config=for_preset(*initial);m_configured=true;}
        else if(!path.empty()){m_configured=true;}
        return m_configured;
    }
    bool configured()const{return m_configured;}
    const Config& config()const{return m_config;}
    void set_config(const Config& config){m_config=config;m_configured=true;}

    // Polls the control file at most once per second. Returns true when config changed.
    bool poll_file(double now_ms){
        if(m_path.empty() || now_ms<m_next_ms)return false;
        m_next_ms=now_ms+1000.0;
        if(!m_stamp.changed(m_path))return false;
        std::ifstream file{m_path};
        if(!file)return false;
        std::ostringstream ss;ss<<file.rdbuf();
        const auto text=ss.str();
        if(text.size()>4096)return false;
        const auto parsed=parse_control_text(text);
        if(!parsed || *parsed==m_config)return false;
        m_config=*parsed;return true;
    }

    // Discovers verified VideoQuality slots on `owner` and applies m_config.
    Status apply(uintptr_t owner){
        Status s; s.owner=owner; s.preset=m_config.preset;
        if(!owner)return s;
        if(owner!=m_owner) discover(owner);
        for(size_t i=0;i<FIELDS;++i){
            auto& slot=m_slots[i];
            if(!slot.discovered)continue;
            ++s.discovered;
            const Value want=m_config.values[i]?*m_config.values[i]:slot.original;
            const auto current=read_value(slot.value_address,SPECS[i].kind);
            if(!current){++s.errors;continue;}
            if(!(*current==want)){
                if(write_value(slot.value_address,want)){++s.writes;slot.modified=!(want==slot.original);}
                else ++s.errors;
            }else{
                slot.modified=!(want==slot.original);
            }
            if(slot.modified)++s.applied;
        }
        m_last=s;return s;
    }

    // Restores every modified slot back to its original native value.
    size_t restore(){
        size_t restored=0;
        for(size_t i=0;i<FIELDS;++i){
            auto& slot=m_slots[i];
            if(!slot.discovered || !slot.modified)continue;
            if(write_value(slot.value_address,slot.original)){slot.modified=false;++restored;}
        }
        m_last.applied=0;m_last.preset=Preset::native;
        return restored;
    }

    Status status()const{return m_last;}
    const std::array<Slot,FIELDS>& slots()const{return m_slots;}

    static uintptr_t read_owner_in_game(uintptr_t base){
        const auto rva=game_build::rva(OWNER_RVA);
        if(!base || !rva)return 0;
        uintptr_t owner{};
        return native_memory::read(base+rva,owner)?owner:0;
    }

private:
    static std::optional<Value> read_value(uintptr_t addr,Kind kind){
        Value v; v.kind=kind;
        if(kind==Kind::f32){if(!native_memory::read(addr,v.f) || !std::isfinite(v.f))return std::nullopt;}
        else if(kind==Kind::i32){if(!native_memory::read(addr,v.i))return std::nullopt;}
        else{if(!native_memory::read(addr,v.b))return std::nullopt;}
        return v;
    }
    static bool write_value(uintptr_t addr,const Value& v){
        SIZE_T n{};
        if(v.kind==Kind::f32)return WriteProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(addr),&v.f,sizeof(v.f),&n) && n==sizeof(v.f);
        if(v.kind==Kind::i32)return WriteProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(addr),&v.i,sizeof(v.i),&n) && n==sizeof(v.i);
        return WriteProcessMemory(GetCurrentProcess(),reinterpret_cast<void*>(addr),&v.b,sizeof(v.b),&n) && n==sizeof(v.b);
    }
    static bool matches_name(uintptr_t str_ptr,const char* expected){
        const size_t len=std::strlen(expected);
        if(!str_ptr || len>=MAX_NAME)return false;
        std::array<char,MAX_NAME> buf{};
        if(!native_memory::read_bytes(str_ptr,buf.data(),len+1))return false;
        return buf[len]=='\0' && std::memcmp(buf.data(),expected,len)==0;
    }
    void discover(uintptr_t owner){
        m_owner=owner;
        m_slots={};
        for(size_t off=SCAN_BEGIN; off<=SCAN_END; off+=SCAN_STEP){
            uintptr_t name_ptr{};
            if(!native_memory::read(owner+off,name_ptr) || name_ptr<0x10000)continue;
            // Fast precheck: first 13 bytes must be "VideoQuality."
            std::array<char,13> prefix{};
            if(!native_memory::read_bytes(name_ptr,prefix.data(),prefix.size()) || std::memcmp(prefix.data(),"VideoQuality.",13)!=0)continue;
            for(size_t i=0;i<FIELDS;++i){
                if(m_slots[i].discovered)continue;
                if(!matches_name(name_ptr,SPECS[i].native_name))continue;
                const auto val_addr=owner+off+8;
                const auto orig=read_value(val_addr,SPECS[i].kind);
                if(!orig)continue;
                // Sanity-check native values before accepting the slot.
                if(SPECS[i].kind==Kind::f32 && (orig->f<0.0f || orig->f>100.0f))continue;
                if(SPECS[i].kind==Kind::i32 && (orig->i<-16 || orig->i>16))continue;
                if(SPECS[i].kind==Kind::u8 && orig->b>1)continue;
                m_slots[i]={val_addr,*orig,true,false};
                break;
            }
        }
    }

    bool m_configured{};
    std::filesystem::path m_path;
    FileStamp m_stamp;
    double m_next_ms{};
    Config m_config{for_preset(Preset::native)};
    uintptr_t m_owner{};
    std::array<Slot,FIELDS> m_slots{};
    Status m_last{};
};
}
