#pragma once
#include <Windows.h>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include "GameBuild.h"

// Photo posing moves a frozen Marine's bones, never its root. The bounds service the editor runs
// (NativeArmPoseInvalidation, mask 0x100) writes OBB/AABB A (+0x390/+0x408), sets +0x30 bit 0x20
// and lists the instance on the scene's dirty list (0x1d95b90), which sets +0x2c bit 31. The
// scene's drain copies A to B (+0x3cc/+0x420, the bounds culling follows), updates the render
// proxies and clears bit 31. After some hangar loads bit 31 stays set with the instance on no
// list: it is never listed again and the body is culled at its photo-entry spot
// (docs/PHOTO_CARRY_VISIBILITY_2026-11-08.md). A drained instance clears both bits within a
// frame, so both still set across resolves for ORPHAN_MS means orphaned. The native scene
// enqueue (the drain's last step) clears bit 31 and queues a grid move in a per-thread buffer;
// the bounds flush that follows lists the instance again and the engine's drain does the rest.
namespace vr_bounds_requeue {
inline constexpr uintptr_t RVA=0x1d92f20;
inline constexpr uint32_t BOUNDS_CHANGED=0x20,LISTED=0x80000000u,DRAIN_SKIPS_ENQUEUE=8;
inline constexpr double ORPHAN_MS=250,RETRY_MS=1000;
struct Watch {
    std::optional<double> since;double next{};
    uint64_t orphaned{},requeued{},failed{},refused{};
    const char* status{"idle"};
};
using Read=std::function<bool(uintptr_t,uint32_t&)>;
using Requeue=std::function<void(uintptr_t)>;
// Before the bounds invalidation, under the instance's critical section. True when requeued.
inline bool step(Watch& w,uintptr_t instance,const Read& read,const Requeue& requeue,double now_ms) {
    uint32_t changed{},listed{};
    if(!read||!read(instance+0x30,changed)||!read(instance+0x2c,listed)){w.since.reset();w.status="flags_unavailable";return false;}
    if(!(changed&BOUNDS_CHANGED)||!(listed&LISTED)){w.since.reset();w.status="drained";return false;}
    if(!w.since){w.since=now_ms;w.status="pending";return false;}
    if(now_ms-*w.since<ORPHAN_MS||now_ms<w.next)return false;
    w.next=now_ms+RETRY_MS;
    // The drain clears bit 31 itself instead of enqueueing for this flag; not seen on the Marine.
    if(listed&DRAIN_SKIPS_ENQUEUE){++w.refused;w.status="enqueue_skipped_by_native";return false;}
    ++w.orphaned;
    if(!requeue){++w.failed;w.status="requeue_unavailable";return false;}
    try{requeue(instance);}catch(...){++w.failed;w.status="requeue_exception";return false;}
    if(!read(instance+0x2c,listed)||(listed&LISTED)){++w.failed;w.status="requeue_left_listed";return false;}
    ++w.requeued;w.since.reset();w.status="requeued";return true;
}
inline bool matches(uint32_t stamp,std::span<const uint8_t> bytes) {
    constexpr game_build::Code signature=game_build::hashed(0x1d92f20,17,"100935487992ee353f72df5c8721dfec0a8ab1b359e3428bda7546798891af0e");
    return game_build::code(stamp,RVA,bytes,signature);
}
inline Requeue bind(HMODULE game) {
    auto* base=reinterpret_cast<const uint8_t*>(game);if(!base)return {};
    const auto* dos=reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if(dos->e_magic!=IMAGE_DOS_SIGNATURE||dos->e_lfanew<=0||dos->e_lfanew>4096)return {};
    const auto* nt=reinterpret_cast<const IMAGE_NT_HEADERS64*>(base+dos->e_lfanew);
    const auto stamp=nt->Signature==IMAGE_NT_SIGNATURE?nt->FileHeader.TimeDateStamp:0;
    const auto rva=game_build::rva(stamp,RVA);
    if(nt->Signature!=IMAGE_NT_SIGNATURE||!game_build::supported(stamp)||!rva||nt->OptionalHeader.SizeOfImage<rva+17||!matches(stamp,{base+rva,17}))return {};
    const auto native=reinterpret_cast<void(*)(uintptr_t)>(const_cast<uint8_t*>(base)+rva);
    return [native](uintptr_t instance){native(instance);};
}
}
