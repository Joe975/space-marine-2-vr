#pragma once
#include <Windows.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <type_traits>

// Fault-safe reads of native game memory.
// Supports two modes selectable at runtime (default: ReadProcessMemory, identical to master):
//   - rpm    (default): one ReadProcessMemory syscall per read (never raises SEH exceptions).
//   - cached (opt-in):  lock-free 4 KB page readability cache (VirtualQuery on miss, rejecting
//                       PAGE_GUARD/PAGE_NOACCESS) + x64 SEH around memcpy, with fault/miss counters.
namespace native_memory {
inline std::atomic<uint64_t>& calls() { static std::atomic<uint64_t> value{}; return value; } // Tests count reads.
inline std::atomic<bool>& page_cache_enabled() { static std::atomic<bool> value{false}; return value; }
inline std::atomic<uint64_t>& rpm_calls() { static std::atomic<uint64_t> value{}; return value; }
inline std::atomic<uint64_t>& cache_hits() { static std::atomic<uint64_t> value{}; return value; }
inline std::atomic<uint64_t>& vq_misses() { static std::atomic<uint64_t> value{}; return value; }
inline std::atomic<uint64_t>& seh_faults() { static std::atomic<uint64_t> value{}; return value; }

inline void set_use_page_cache(bool enabled) noexcept { page_cache_enabled().store(enabled,std::memory_order_release); }
inline bool use_page_cache() noexcept { return page_cache_enabled().load(std::memory_order_acquire); }

namespace detail {
constexpr size_t PAGE_SHIFT=12;
constexpr size_t PAGE_SLOTS=32768; // 128 MB of cached 4 KB pages.
constexpr uintptr_t USER_LIMIT=uintptr_t{1}<<47;
constexpr uintptr_t NULL_GUARD=0x10000;
inline std::array<std::atomic<uint64_t>,PAGE_SLOTS>& page_slots() {
    static auto* slots=new std::array<std::atomic<uint64_t>,PAGE_SLOTS>{};
    return *slots;
}
inline size_t page_slot(uint64_t page) noexcept {
    uint64_t h=page*0x9e3779b97f4a7c15ull;
    h^=h>>32;
    return size_t(h&(PAGE_SLOTS-1));
}
inline bool readable_protection(const MEMORY_BASIC_INFORMATION& memory) noexcept {
    constexpr DWORD READ=PAGE_READONLY|PAGE_READWRITE|PAGE_WRITECOPY|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY;
    return memory.State==MEM_COMMIT && (memory.Protect&READ) && !(memory.Protect&(PAGE_GUARD|PAGE_NOACCESS));
}
inline bool ensure_readable(uintptr_t address,size_t size) noexcept {
    if(address<NULL_GUARD || address>=USER_LIMIT || size>USER_LIMIT-address) return false;
    auto& slots=page_slots();
    const uint64_t first=address>>PAGE_SHIFT;
    const uint64_t last=(address+size-1)>>PAGE_SHIFT;
    uint64_t current=first;
    while(current<=last) {
        auto& entry=slots[page_slot(current)];
        if(entry.load(std::memory_order_relaxed)==current+1) {
            cache_hits().fetch_add(1,std::memory_order_relaxed);
            ++current;
            continue;
        }
        vq_misses().fetch_add(1,std::memory_order_relaxed);
        MEMORY_BASIC_INFORMATION memory{};
        if(VirtualQuery(reinterpret_cast<LPCVOID>(current<<PAGE_SHIFT),&memory,sizeof(memory))!=sizeof(memory) || !readable_protection(memory)) return false;
        const auto base=reinterpret_cast<uintptr_t>(memory.BaseAddress);
        const auto region_end=base+memory.RegionSize;
        if(region_end<=(current<<PAGE_SHIFT)) return false;
        const uint64_t region_last=(region_end-1)>>PAGE_SHIFT;
        const uint64_t fill_end=region_last<last?region_last:last;
        for(uint64_t p=current;p<=fill_end;++p) slots[page_slot(p)].store(p+1,std::memory_order_relaxed);
        current=fill_end+1;
    }
    return true;
}
inline void invalidate_pages(uintptr_t address,size_t size) noexcept {
    if(!size || address>=USER_LIMIT || size>USER_LIMIT-address) return;
    auto& slots=page_slots();
    const uint64_t first=address>>PAGE_SHIFT;
    const uint64_t last=(address+size-1)>>PAGE_SHIFT;
    for(uint64_t p=first;p<=last;++p) {
        auto& entry=slots[page_slot(p)];
        if(entry.load(std::memory_order_relaxed)==p+1) entry.store(0,std::memory_order_relaxed);
    }
}
inline bool seh_memcpy(uintptr_t address,void* out,size_t size) noexcept {
    __try {
        std::memcpy(out,reinterpret_cast<const void*>(address),size);
        return true;
    } __except(GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION || GetExceptionCode()==EXCEPTION_IN_PAGE_ERROR
               ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
        return false;
    }
}
}
inline void clear_page_cache() noexcept {
    for(auto& slot:detail::page_slots()) slot.store(0,std::memory_order_relaxed);
}
inline bool read_bytes(uintptr_t address,void* out,size_t size) {
    if(!address || !size || address>UINTPTR_MAX-size) return false;
    calls().fetch_add(1,std::memory_order_relaxed);
    if(!page_cache_enabled().load(std::memory_order_acquire)) {
        rpm_calls().fetch_add(1,std::memory_order_relaxed);
        SIZE_T bytes{};
        return ReadProcessMemory(GetCurrentProcess(),reinterpret_cast<const void*>(address),out,size,&bytes) && bytes==size;
    }
    if(!detail::ensure_readable(address,size)) return false;
    if(detail::seh_memcpy(address,out,size)) return true;
    seh_faults().fetch_add(1,std::memory_order_relaxed);
    detail::invalidate_pages(address,size);
    return false;
}
template<class T> bool read(uintptr_t address,T& value) {
    static_assert(std::is_trivially_copyable_v<T>);
    return read_bytes(address,&value,sizeof(T));
}
// A copy of bytes [address, address+N) taken in one read.
template<size_t N> struct Block {
    std::array<uint8_t,N> bytes{};
    bool read_from(uintptr_t address) { return read_bytes(address,bytes.data(),N); }
    template<class T> void get(size_t offset,T& value) const {
        static_assert(std::is_trivially_copyable_v<T>);
        static_assert(sizeof(T)<=N);
        if(offset>N-sizeof(T)) { std::memset(&value,0,sizeof(T)); return; } // Outside the block: never read past it.
        std::memcpy(&value,bytes.data()+offset,sizeof(T));
    }
    template<class T> T get(size_t offset) const { T value{}; get(offset,value); return value; }
};
}
