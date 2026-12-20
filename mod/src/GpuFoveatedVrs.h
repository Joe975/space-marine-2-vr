#pragma once
#include "FileStamp.h"
#include "GpuApiForwardScope.h"
#include <d3d12.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

// Opt-in D3D12 Tier 2 Variable Rate Shading (fixed foveated rendering).
// Builds a screen-space R8_UINT shading-rate image (1x1 center, 2x2 mid, 4x4 outer and hidden-mesh
// corners) and binds it via ID3D12GraphicsCommandList5::RSSetShadingRateImage on 3D scene raster
// passes (depth bound, width >= 960, height >= 540), resetting to 1x1 before 2D/UI/DLSS passes.
// Inert (one relaxed atomic load) unless enabled by SM2VR_FOVEATED_VRS or foveated_vrs.txt.
class GpuFoveatedVrs {
public:
    enum class Mode:uint32_t { off, conservative, balanced, aggressive };
    struct Radii { float inner{}, mid{}; }; // Normalized distance from eye center [0..1]
    struct Triangle { float x0,y0,x1,y1,x2,y2; }; // NDC [-1, 1]
    struct Status {
        bool supported{}, enabled{};
        uint32_t tier{}, tile_size{};
        Mode mode{Mode::off};
        uint64_t applied{}, resets{}, images_built{}, errors{};
    };

    static GpuFoveatedVrs& get(){static auto* instance=new GpuFoveatedVrs;return *instance;}

    static std::optional<Mode> parse(std::string_view text){
        while(!text.empty() && (text.back()=='\r' || text.back()=='\n' || text.back()==' ' || text.back()=='\t'))text.remove_suffix(1);
        while(!text.empty() && (text.front()==' ' || text.front()=='\t'))text.remove_prefix(1);
        if(text=="off" || text=="none" || text=="0")return Mode::off;
        if(text=="conservative" || text=="low")return Mode::conservative;
        if(text=="balanced" || text=="medium" || text=="1")return Mode::balanced;
        if(text=="aggressive" || text=="high")return Mode::aggressive;
        return std::nullopt;
    }
    static const char* name(Mode m){
        switch(m){
            case Mode::off: return "off";
            case Mode::conservative: return "conservative";
            case Mode::balanced: return "balanced";
            case Mode::aggressive: return "aggressive";
        }
        return "off";
    }
    static Radii radii(Mode m){
        switch(m){
            case Mode::conservative: return {0.55f, 0.80f};
            case Mode::balanced:     return {0.42f, 0.70f};
            case Mode::aggressive:   return {0.30f, 0.55f};
            default:                 return {2.0f, 2.0f};
        }
    }

    static bool point_in_triangle(float px,float py,const Triangle& t) noexcept {
        const float d1=(px-t.x1)*(t.y0-t.y1)-(t.x0-t.x1)*(py-t.y1);
        const float d2=(px-t.x2)*(t.y1-t.y2)-(t.x1-t.x2)*(py-t.y2);
        const float d3=(px-t.x0)*(t.y2-t.y0)-(t.x2-t.x0)*(py-t.y0);
        const bool neg=(d1<0) || (d2<0) || (d3<0);
        const bool pos=(d1>0) || (d2>0) || (d3>0);
        return !(neg && pos);
    }

    // Pure CPU tile-map generator (100% unit-testable). Each byte is a D3D12_SHADING_RATE enum value.
    static std::vector<uint8_t> build_tile_rates(uint32_t rt_width,uint32_t rt_height,uint32_t tile_size,
                                                 Mode mode,const std::vector<Triangle>& hidden_mesh={},
                                                 float center_ndc_x=0.0f,float center_ndc_y=0.0f){
        if(!rt_width || !rt_height || !tile_size)return {};
        const uint32_t tw=(rt_width+tile_size-1)/tile_size;
        const uint32_t th=(rt_height+tile_size-1)/tile_size;
        std::vector<uint8_t> rates(size_t(tw)*size_t(th),uint8_t(D3D12_SHADING_RATE_1X1));
        if(mode==Mode::off)return rates;
        const auto r=radii(mode);
        const float inner2=r.inner*r.inner, mid2=r.mid*r.mid;
        for(uint32_t y=0;y<th;++y){
            const float cy=(float(y)+0.5f)*float(tile_size)/float(rt_height);
            const float ndc_y=1.0f-2.0f*cy; // D3D12 top-left -> NDC +Y up
            for(uint32_t x=0;x<tw;++x){
                const float cx=(float(x)+0.5f)*float(tile_size)/float(rt_width);
                const float ndc_x=2.0f*cx-1.0f;
                uint8_t rate=uint8_t(D3D12_SHADING_RATE_1X1);
                bool hidden=false;
                for(const auto& tri:hidden_mesh){
                    if(point_in_triangle(ndc_x,ndc_y,tri)){hidden=true;break;}
                }
                if(hidden){
                    rate=uint8_t(D3D12_SHADING_RATE_4X4);
                }else{
                    const float dx=ndc_x-center_ndc_x, dy=ndc_y-center_ndc_y;
                    const float d2=dx*dx+dy*dy;
                    if(d2>mid2) rate=uint8_t(D3D12_SHADING_RATE_4X4);
                    else if(d2>inner2) rate=uint8_t(D3D12_SHADING_RATE_2X2);
                }
                rates[size_t(y)*tw+x]=rate;
            }
        }
        return rates;
    }

    bool initialize(ID3D12Device* device,ID3D12CommandQueue* queue){
        std::lock_guard lock{m_mutex};
        if(!device || !queue)return false;
        D3D12_FEATURE_DATA_D3D12_OPTIONS6 opts{};
        if(FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS6,&opts,sizeof(opts))))return false;
        m_tier=uint32_t(opts.VariableShadingRateTier);
        m_tile_size=opts.ShadingRateImageTileSize;
        m_supported=(opts.VariableShadingRateTier>=D3D12_VARIABLE_SHADING_RATE_TIER_2) && m_tile_size>=4;
        if(!m_supported)return false;
        m_device=device;m_queue=queue;
        m_enabled.store(m_supported && m_mode!=Mode::off,std::memory_order_release);
        return true;
    }

    bool configure(const std::filesystem::path& path,Mode initial=Mode::off){
        if(!path.empty() && !path.is_absolute())return false;
        std::lock_guard lock{m_mutex};
        m_path=path;m_stamp={};m_next_ms=0;
        m_mode=initial;
        m_enabled.store(m_supported && m_mode!=Mode::off,std::memory_order_release);
        return true;
    }

    void set_mode(Mode m){
        std::lock_guard lock{m_mutex};
        m_mode=m;
        m_enabled.store(m_supported && m_mode!=Mode::off,std::memory_order_release);
    }

    bool poll_file(double now_ms){
        if(m_path.empty() || now_ms<m_next_ms)return false;
        m_next_ms=now_ms+1000.0;
        if(!m_stamp.changed(m_path))return false;
        std::ifstream file{m_path};std::string line;
        if(!std::getline(file,line) || line.size()>32)return false;
        const auto parsed=parse(line);
        if(!parsed)return false;
        std::lock_guard lock{m_mutex};
        if(*parsed==m_mode)return false;
        m_mode=*parsed;
        m_enabled.store(m_supported && m_mode!=Mode::off,std::memory_order_release);
        return true;
    }

    void set_hidden_mesh(uint32_t eye,std::vector<Triangle> triangles){
        if(eye>1)return;
        std::lock_guard lock{m_mutex};
        m_hidden[eye]=std::move(triangles);
        ++m_mesh_generation[eye];
        m_cache.clear();
    }

    bool enabled()const noexcept{return m_enabled.load(std::memory_order_acquire);}
    bool supported()const{std::lock_guard lock{m_mutex};return m_supported;}
    Mode mode()const{std::lock_guard lock{m_mutex};return m_mode;}
    Status status()const{
        std::lock_guard lock{m_mutex};
        return {m_supported,m_enabled.load(std::memory_order_relaxed),m_tier,m_tile_size,m_mode,m_applied,m_resets,m_images_built,m_errors};
    }

    void set_eye_slot_provider(std::function<std::optional<uint32_t>()> provider){
        std::lock_guard lock{m_mutex};m_eye_slot=std::move(provider);
    }
    std::optional<uint32_t> query_eye_slot()const{
        std::function<std::optional<uint32_t>()> provider;
        {std::lock_guard lock{m_mutex};provider=m_eye_slot;}
        return provider?provider():std::nullopt;
    }

    void on_command_list_reset(uintptr_t command){
        if(!m_enabled.load(std::memory_order_relaxed))return;
        std::lock_guard lock{m_mutex};
        m_active_lists.erase(command);
    }

    // Called right after OMSetRenderTargets on a direct command list.
    // Applies VRS only on 3D scene passes (has_depth && rt_width >= 960 && rt_height >= 540 && eye <= 1).
    // Resets VRS to 1x1 whenever a list that previously used VRS binds a non-qualifying target (UI/HUD/post/shadow).
    void on_render_targets_bound(ID3D12GraphicsCommandList* command,uint32_t rt_width,uint32_t rt_height,
                                 bool has_depth,bool allow_vrs,uint32_t eye_slot){
        if(!command)return;
        const bool is_on=m_enabled.load(std::memory_order_acquire);
        const auto key=reinterpret_cast<uintptr_t>(command);
        const bool qualify=is_on && allow_vrs && has_depth && eye_slot<=1 && rt_width>=960 && rt_height>=540;
        if(!qualify){
            bool was_active=false;
            {std::lock_guard lock{m_mutex};was_active=m_active_lists.erase(key)>0;}
            if(!was_active)return;
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList5> list5;
            if(SUCCEEDED(command->QueryInterface(IID_PPV_ARGS(&list5)))){
                GpuApiForwardScope forward;
                list5->RSSetShadingRateImage(nullptr);
                list5->RSSetShadingRate(D3D12_SHADING_RATE_1X1,nullptr);
                std::lock_guard lock{m_mutex};++m_resets;
            }
            return;
        }
        ID3D12Resource* image=get_or_build_image(rt_width,rt_height,eye_slot);
        if(!image)return;
        Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList5> list5;
        if(FAILED(command->QueryInterface(IID_PPV_ARGS(&list5))))return;
        constexpr std::array<D3D12_SHADING_RATE_COMBINER,2> combiners{
            D3D12_SHADING_RATE_COMBINER_PASSTHROUGH,
            D3D12_SHADING_RATE_COMBINER_OVERRIDE
        };
        {
            GpuApiForwardScope forward;
            list5->RSSetShadingRate(D3D12_SHADING_RATE_1X1,combiners.data());
            list5->RSSetShadingRateImage(image);
        }
        std::lock_guard lock{m_mutex};
        m_active_lists.insert(key);
        ++m_applied;
    }

    // Direct helper for tests and callers wanting the built GPU texture for a size/eye.
    ID3D12Resource* image_for(uint32_t rt_width,uint32_t rt_height,uint32_t eye_slot){
        return get_or_build_image(rt_width,rt_height,eye_slot);
    }

    void reset_device(){
        std::lock_guard lock{m_mutex};
        m_cache.clear();m_active_lists.clear();
        m_queue.Reset();m_device.Reset();
        m_supported=false;m_enabled.store(false,std::memory_order_release);
    }

private:
    struct CachedImage {
        uint32_t width{}, height{}, eye{};
        Mode mode{Mode::off};
        uint64_t mesh_gen{};
        Microsoft::WRL::ComPtr<ID3D12Resource> texture;
    };

    ID3D12Resource* get_or_build_image(uint32_t rt_width,uint32_t rt_height,uint32_t eye_slot){
        Mode mode{}; uint32_t tile{}; uint64_t mesh_gen{};
        std::vector<Triangle> mesh;
        Microsoft::WRL::ComPtr<ID3D12Device> device;
        Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
        {
            std::lock_guard lock{m_mutex};
            if(!m_supported || !m_device || !m_queue || m_mode==Mode::off || eye_slot>1)return nullptr;
            mode=m_mode; tile=m_tile_size; mesh_gen=m_mesh_generation[eye_slot];
            for(const auto& item:m_cache){
                if(item.width==rt_width && item.height==rt_height && item.eye==eye_slot && item.mode==mode && item.mesh_gen==mesh_gen)
                    return item.texture.Get();
            }
            device=m_device; queue=m_queue; mesh=m_hidden[eye_slot];
        }
        auto tex=create_and_upload(device.Get(),queue.Get(),rt_width,rt_height,tile,mode,mesh);
        std::lock_guard lock{m_mutex};
        if(!tex){++m_errors;return nullptr;}
        if(m_cache.size()>=8)m_cache.erase(m_cache.begin());
        m_cache.push_back({rt_width,rt_height,eye_slot,mode,mesh_gen,tex});
        ++m_images_built;
        return tex.Get();
    }

    static Microsoft::WRL::ComPtr<ID3D12Resource> create_and_upload(
        ID3D12Device* device,ID3D12CommandQueue* queue,uint32_t rt_width,uint32_t rt_height,
        uint32_t tile_size,Mode mode,const std::vector<Triangle>& mesh){
        const uint32_t tw=(rt_width+tile_size-1)/tile_size;
        const uint32_t th=(rt_height+tile_size-1)/tile_size;
        const auto rates=build_tile_rates(rt_width,rt_height,tile_size,mode,mesh);
        if(rates.size()!=size_t(tw)*size_t(th))return {};

        D3D12_RESOURCE_DESC desc{};
        desc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width=tw; desc.Height=th; desc.DepthOrArraySize=1; desc.MipLevels=1;
        desc.Format=DXGI_FORMAT_R8_UINT; desc.SampleDesc.Count=1;
        desc.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
        D3D12_HEAP_PROPERTIES def_heap{}; def_heap.Type=D3D12_HEAP_TYPE_DEFAULT; def_heap.CreationNodeMask=def_heap.VisibleNodeMask=1;
        Microsoft::WRL::ComPtr<ID3D12Resource> tex;
        if(FAILED(device->CreateCommittedResource(&def_heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&tex))))return {};

        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{}; UINT rows{}; UINT64 row_bytes{}, total_bytes{};
        device->GetCopyableFootprints(&desc,0,1,0,&footprint,&rows,&row_bytes,&total_bytes);
        D3D12_HEAP_PROPERTIES up_heap{}; up_heap.Type=D3D12_HEAP_TYPE_UPLOAD; up_heap.CreationNodeMask=up_heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC buf{}; buf.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER; buf.Width=total_bytes; buf.Height=1;
        buf.DepthOrArraySize=1; buf.MipLevels=1; buf.SampleDesc.Count=1; buf.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        Microsoft::WRL::ComPtr<ID3D12Resource> upload;
        if(FAILED(device->CreateCommittedResource(&up_heap,D3D12_HEAP_FLAG_NONE,&buf,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&upload))))return {};

        uint8_t* mapped{}; D3D12_RANGE read_none{0,0};
        if(FAILED(upload->Map(0,&read_none,reinterpret_cast<void**>(&mapped))))return {};
        for(uint32_t y=0;y<th;++y)
            std::memcpy(mapped+footprint.Offset+size_t(y)*footprint.Footprint.RowPitch, rates.data()+size_t(y)*tw, tw);
        upload->Unmap(0,nullptr);

        Microsoft::WRL::ComPtr<ID3D12CommandAllocator> alloc;
        Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> cmd;
        Microsoft::WRL::ComPtr<ID3D12Fence> fence;
        if(FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,IID_PPV_ARGS(&alloc))) ||
           FAILED(device->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,alloc.Get(),nullptr,IID_PPV_ARGS(&cmd))) ||
           FAILED(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence))))return {};

        {
            GpuApiForwardScope forward;
            D3D12_TEXTURE_COPY_LOCATION dst{}; dst.pResource=tex.Get(); dst.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; dst.SubresourceIndex=0;
            D3D12_TEXTURE_COPY_LOCATION src{}; src.pResource=upload.Get(); src.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; src.PlacedFootprint=footprint;
            cmd->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
            D3D12_RESOURCE_BARRIER b{}; b.Type=D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition={tex.Get(),D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_SHADING_RATE_SOURCE};
            cmd->ResourceBarrier(1,&b);
            if(FAILED(cmd->Close()))return {};
            ID3D12CommandList* lists[]{cmd.Get()};
            queue->ExecuteCommandLists(1,lists);
            if(FAILED(queue->Signal(fence.Get(),1)))return {};
        }
        HANDLE ev=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        if(!ev)return {};
        const bool ok=SUCCEEDED(fence->SetEventOnCompletion(1,ev)) && WaitForSingleObject(ev,2000)==WAIT_OBJECT_0;
        CloseHandle(ev);
        return ok?tex:Microsoft::WRL::ComPtr<ID3D12Resource>{};
    }

    mutable std::mutex m_mutex;
    Microsoft::WRL::ComPtr<ID3D12Device> m_device;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> m_queue;
    bool m_supported{}; uint32_t m_tier{}, m_tile_size{};
    Mode m_mode{Mode::off};
    std::atomic<bool> m_enabled{};
    std::filesystem::path m_path; FileStamp m_stamp; double m_next_ms{};
    std::array<std::vector<Triangle>,2> m_hidden{};
    std::array<uint64_t,2> m_mesh_generation{};
    std::vector<CachedImage> m_cache;
    std::unordered_set<uintptr_t> m_active_lists;
    std::function<std::optional<uint32_t>()> m_eye_slot;
    uint64_t m_applied{}, m_resets{}, m_images_built{}, m_errors{};
};
