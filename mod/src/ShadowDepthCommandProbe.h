#pragma once
#include "HistoryDescriptorProbe.h"
#include <limits>
#include <optional>
#include <unordered_map>

// Observes recorded and submitted commands for one native cache texture.
// A bound DSV is separate from explicit writes. Neither proves GPU completion.
class ShadowDepthCommandProbe {
public:
    enum class Kind {bind_writable,bind_read_only,clear,pass_clear,copy_in,copy_out,count};
    static constexpr uint32_t WHOLE_RESOURCE=std::numeric_limits<uint32_t>::max();
    struct Event {
        Kind kind{};
        uintptr_t resource{},other{};
        uint32_t mip_or_subresource{WHOLE_RESOURCE},slice_or_other_subresource{WHOLE_RESOURCE};
        uint32_t view_slices{},rects{};
        D3D12_RECT first_rect{};
        uint64_t descriptor_serial{};
    };
    struct Submission {
        Event event;
        uintptr_t queue{},list{};
        uint64_t generation{},sequence{};
        uint32_t list_index{};
    };
    struct Stats {
        uintptr_t target{};
        uint64_t target_changes{},lost{},unresolved_views{};
        std::array<uint64_t,size_t(Kind::count)> submitted{};
        std::array<Submission,size_t(Kind::count)> last{};
    };
    void hooks(bool descriptors,bool clear) {m_descriptors=descriptors;m_clear=clear;}
    bool descriptor_hook() const {return m_descriptors;}
    bool clear_hook() const {return m_clear;}
    static bool requested() {
        static const bool enabled=[]{
            wchar_t value[2]{};
            return GetEnvironmentVariableW(L"SM2VR_DIAG_SHADOW_WRITES",value,2)==1 && value[0]==L'1';
        }();
        return enabled;
    }
    static ShadowDepthCommandProbe& get() {
        static auto* probe=new ShadowDepthCommandProbe;
        return *probe;
    }
    uintptr_t target() const {return m_target.load(std::memory_order_relaxed);}
    void watch(uintptr_t resource) {
        if(resource==target())return;
        std::lock_guard lock{m_mutex};
        if(resource==target())return;
        m_target.store(resource,std::memory_order_relaxed);
        const auto changes=m_stats.target_changes+1;
        m_stats={};
        m_stats.target=resource;
        m_stats.target_changes=changes;
        m_lists.clear();
    }
    void reset(uintptr_t list) {
        if(!target())return;
        std::lock_guard lock{m_mutex};
        m_lists.erase(list);
    }
    Stats stats() const {
        std::lock_guard lock{m_mutex};
        return m_stats;
    }
    static std::optional<Event> depth_event(uintptr_t target,const HistoryDescriptorProbe::View& view,
                                           Kind kind,UINT rects=0,const D3D12_RECT* first=nullptr) {
        if(!target || view.resource!=target || !view.known || !view.explicit_view ||
           !view.array_size || view.kind!=HistoryDescriptorProbe::Kind::dsv)return {};
        const bool read_only=(view.view_flags&D3D12_DSV_FLAG_READ_ONLY_DEPTH)!=0;
        if(kind==Kind::bind_writable) {
            if(read_only)kind=Kind::bind_read_only;
        } else if(read_only)return {};
        Event event{kind,target,0,view.mip_slice,view.first_array,view.array_size,rects};
        if(rects && first)event.first_rect=*first;
        event.descriptor_serial=view.serial;
        return event;
    }
    void depth(uintptr_t list,D3D12_CPU_DESCRIPTOR_HANDLE handle,Kind kind,UINT rects=0,const D3D12_RECT* first=nullptr) {
        const auto resource=target();
        if(!resource || !handle.ptr)return;
        const auto view=HistoryDescriptorProbe::get().depth_view(handle.ptr);
        if(!view){
            std::lock_guard lock{m_mutex};++m_stats.unresolved_views;
            return;
        }
        if(const auto event=depth_event(resource,*view,kind,rects,first))record(list,*event);
    }
    void copy(uintptr_t list,uintptr_t destination,uintptr_t source,
              UINT destination_sub=WHOLE_RESOURCE,UINT source_sub=WHOLE_RESOURCE) {
        const auto resource=target();
        if(!resource || !destination || !source || destination==source)return;
        if(destination==resource)record(list,{Kind::copy_in,resource,source,destination_sub,source_sub});
        else if(source==resource)record(list,{Kind::copy_out,resource,destination,source_sub,destination_sub});
    }
    void record(uintptr_t list,const Event& event) {
        if(!list || !event.resource || event.resource!=target())return;
        std::lock_guard lock{m_mutex};
        if(event.resource!=target())return;
        auto found=m_lists.find(list);
        if(found==m_lists.end()){
            if(m_lists.size()>=256){++m_stats.lost;return;}
            found=m_lists.emplace(list,Recording{++m_generation,{}}).first;
        }
        auto& events=found->second.events;
        if(events.size()<64)events.push_back(event);
        else ++m_stats.lost;
    }
    void submitted(uintptr_t queue,UINT count,ID3D12CommandList*const* lists,uint64_t sequence) {
        if(!target() || !queue || !lists)return;
        std::lock_guard lock{m_mutex};
        for(UINT i=0;i<count;++i){
            const auto key=reinterpret_cast<uintptr_t>(lists[i]);
            const auto found=m_lists.find(key);
            if(found==m_lists.end())continue;
            for(const auto& event:found->second.events){
                const auto kind=size_t(event.kind);
                ++m_stats.submitted[kind];
                m_stats.last[kind]={event,queue,key,found->second.generation,sequence,i};
            }
        }
    }
private:
    struct Recording {uint64_t generation{};std::vector<Event> events;};
    std::atomic<uintptr_t> m_target{};
    mutable std::mutex m_mutex;
    std::unordered_map<uintptr_t,Recording> m_lists;
    uint64_t m_generation{};
    Stats m_stats;
    std::atomic_bool m_descriptors{},m_clear{};
};
