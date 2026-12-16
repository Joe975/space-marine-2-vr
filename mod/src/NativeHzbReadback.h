#pragma once
#include "NativeHzbCulling.h"
#include "NativeMemory.h"
#include <MinHook.h>
#include <atomic>

// Optional live HZB control. After the game's visibility readback, group 5
// contains surface IDs in GPU completion order. Stabilise this list before
// submission without dropping right-only items or changing object visibility.
class NativeHzbReadback {
    using Mode=native_hzb_culling::Mode;
    using Readback=void(*)(uintptr_t,uintptr_t,uintptr_t);
    struct Group {uint32_t* ids;int32_t count,capacity;uint64_t reserved[3];};
    static_assert(sizeof(Group)==40);
    struct TryLock {
        PSRWLOCK lock;
        explicit TryLock(uintptr_t address):lock(reinterpret_cast<PSRWLOCK>(address)){
            if(!TryAcquireSRWLockExclusive(lock))lock=nullptr;
        }
        TryLock(const TryLock&)=delete;
        ~TryLock(){if(lock)ReleaseSRWLockExclusive(lock);}
    };
    Readback original{};
    const std::atomic<Mode>* mode{};
    uintptr_t guard{},group{};
    std::atomic<uint64_t> ordered{};
public:
    static NativeHzbReadback& get(){static auto* instance=new NativeHzbReadback;return *instance;}
    uint64_t passes()const{return ordered.load(std::memory_order_relaxed);}
    void install(uintptr_t base,const std::atomic<Mode>& current){
        constexpr auto expected=game_build::hashed(0x1edf0e0,16,"75d8067dc0b3c39fd7a2eccdb805a8ba3fbfcc5a594b30c11458f7cc4f3f8f22");
        const auto site=game_build::rva(0x1edf0e0),lock=game_build::rva(0x4fb4660),list=game_build::rva(0x4fb46a0);
        std::array<uint8_t,16> bytes{};
        if(original || !site || !lock || list!=lock+64 || !native_memory::read(base+site,bytes) ||
           !game_build::code(0x1edf0e0,bytes,expected))return;
        guard=base+lock;
        group=base+list+native_hzb_culling::SURFACE_GROUP*sizeof(Group);
        mode=&current;
        auto target=reinterpret_cast<void*>(base+site);
        if(MH_CreateHook(target,reinterpret_cast<void*>(&call),reinterpret_cast<void**>(&original))!=MH_OK)return;
        if(MH_EnableHook(target)!=MH_OK){MH_RemoveHook(target);original=nullptr;}
    }
private:
    static void call(uintptr_t manager,uintptr_t context,uintptr_t cameras){
        auto& self=get();
        self.original(manager,context,cameras);
        const auto current=self.mode->load(std::memory_order_relaxed);
        if(current==Mode::shared_stable && manager && cameras)self.apply(manager,cameras,current);
    }
    void apply(uintptr_t manager,uintptr_t cameras,Mode current){
        using namespace native_hzb_culling;
        const auto* left=reinterpret_cast<const uint8_t*>(cameras+LIST_ENTRIES);
        const auto* right=left+ENTRY_STRIDE;
        const auto count=*reinterpret_cast<const int32_t*>(cameras+LIST_COUNT);
        if(count<2 || count>64)return;
        const bool pair=stereo_pair(count,*reinterpret_cast<const uint32_t*>(left),left[ENTRY_SLOT],
                                    *reinterpret_cast<const uint32_t*>(right),right[ENTRY_SLOT]);
        if(!order_surfaces(current,pair,eyes_close(reinterpret_cast<const float*>(left+ENTRY_POSITION),
                                                  reinterpret_cast<const float*>(right+ENTRY_POSITION))))return;
        // Match the readback's lock order. Skip a contested frame rather than stall a worker.
        TryLock local{manager+0x48};if(!local.lock)return;
        TryLock global{guard};if(!global.lock)return;
        Group list{};
        if(!native_memory::read(group,list) || !list.ids || !valid_surface_list(list.count,list.capacity))return;
        MEMORY_BASIC_INFORMATION region{};
        const size_t size=size_t(list.count)*sizeof(uint32_t);
        if(uintptr_t(list.ids)%alignof(uint32_t) || !VirtualQuery(list.ids,&region,sizeof(region)) ||
           region.State!=MEM_COMMIT || region.Protect!=PAGE_READWRITE || size>region.RegionSize ||
           uintptr_t(list.ids)-uintptr_t(region.BaseAddress)>region.RegionSize-size)return;
        if(order_surface_ids(list.ids,list.count,list.capacity))ordered.fetch_add(1,std::memory_order_relaxed);
    }
};
