#pragma once
#include "FileStamp.h"
#include "GpuApiForwardScope.h"
#include "GpuFoveatedVrs.h"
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
#include <unordered_map>
#include <vector>

// Opt-in early-Z Hidden Area Mesh (HAM) depth mask for D3D12.
// Converts OpenXR XR_KHR_visibility_mask triangles (or a conservative elliptical corner mask) to NDC
// and draws them into the main scene's depth buffer at z = 1.0 (SM2 reversed-Z near plane) right after
// the main ClearDepthStencilView(0.0f), so hardware early-Z skips invisible lens-corner pixels.
// Inert (one relaxed atomic load) unless enabled via SM2VR_HIDDEN_AREA_MASK or hidden_area_mask.txt.
class GpuHiddenAreaMask {
public:
    enum class Mode:uint32_t { off, xr, ellipse };
    struct Vertex { float x, y; };
    struct FovTangents { float left{}, right{}, up{}, down{}; }; // Signed tangents: left<0, right>0, down<0, up>0
    struct DsvInfo { uint32_t width{}, height{}; DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN}; };
    struct Status {
        bool ready{}, enabled{};
        Mode mode{Mode::off};
        std::array<size_t,2> xr_triangles{};
        uint64_t stamps{}, skipped{}, errors{};
    };

    static GpuHiddenAreaMask& get(){static auto* instance=new GpuHiddenAreaMask;return *instance;}

    static std::optional<Mode> parse(std::string_view text){
        while(!text.empty() && (text.back()=='\r' || text.back()=='\n' || text.back()==' ' || text.back()=='\t'))text.remove_suffix(1);
        while(!text.empty() && (text.front()==' ' || text.front()=='\t'))text.remove_prefix(1);
        if(text=="off" || text=="none" || text=="0")return Mode::off;
        if(text=="xr" || text=="auto" || text=="1")return Mode::xr;
        if(text=="ellipse" || text=="corners")return Mode::ellipse;
        return std::nullopt;
    }
    static const char* name(Mode m){
        switch(m){
            case Mode::off: return "off";
            case Mode::xr: return "xr";
            case Mode::ellipse: return "ellipse";
        }
        return "off";
    }

    // Convert OpenXR tangent-space visibility-mask vertices + indices into NDC [-1, 1] triangle list.
    // OpenXR XrVisibilityMaskKHR vertices are (tan_x, tan_y) on the z = -1 plane.
    static std::vector<Vertex> xr_to_ndc_triangles(const std::vector<Vertex>& tangent_verts,
                                                   const std::vector<uint32_t>& indices,
                                                   const FovTangents& fov){
        const float dx=fov.right-fov.left, dy=fov.up-fov.down;
        if(dx<=1e-5f || dy<=1e-5f || indices.size()<3 || indices.size()%3!=0)return {};
        std::vector<Vertex> out; out.reserve(indices.size());
        for(const uint32_t idx:indices){
            if(idx>=tangent_verts.size())return {};
            const auto& v=tangent_verts[idx];
            if(!std::isfinite(v.x) || !std::isfinite(v.y))return {};
            const float ndc_x=(2.0f*v.x-(fov.right+fov.left))/dx;
            const float ndc_y=(2.0f*v.y-(fov.up+fov.down))/dy;
            out.push_back({std::clamp(ndc_x,-1.25f,1.25f), std::clamp(ndc_y,-1.25f,1.25f)});
        }
        return out;
    }

    // Build a conservative procedural corner mask covering only the 4 extreme corners outside
    // normalized radius `radius` (default 0.96 -> leaves an inscribed circle of radius 0.96 completely clear).
    static std::vector<Vertex> build_ellipse_corner_mask(float radius=0.96f,uint32_t segments_per_corner=8){
        radius=std::clamp(radius,0.75f,1.35f);
        segments_per_corner=std::clamp(segments_per_corner,4u,32u);
        std::vector<Vertex> out;
        // 4 quadrants: corner vertex (sx, sy) fanned to arc along radius from angle a0 to a1.
        constexpr float PI=3.14159265358979323846f;
        struct Quad { float sx, sy, a0, a1; };
        const std::array<Quad,4> quads{{
            { 1.0f,  1.0f, 0.0f,          0.5f*PI},
            {-1.0f,  1.0f, 0.5f*PI,       PI},
            {-1.0f, -1.0f, PI,            1.5f*PI},
            { 1.0f, -1.0f, 1.5f*PI,       2.0f*PI},
        }};
        out.reserve(size_t(4)*segments_per_corner*3);
        for(const auto& q:quads){
            for(uint32_t i=0;i<segments_per_corner;++i){
                const float t0=q.a0+(q.a1-q.a0)*(float(i)/float(segments_per_corner));
                const float t1=q.a0+(q.a1-q.a0)*(float(i+1)/float(segments_per_corner));
                const float x0=std::clamp(radius*std::cos(t0),-1.0f,1.0f);
                const float y0=std::clamp(radius*std::sin(t0),-1.0f,1.0f);
                const float x1=std::clamp(radius*std::cos(t1),-1.0f,1.0f);
                const float y1=std::clamp(radius*std::sin(t1),-1.0f,1.0f);
                out.push_back({q.sx, q.sy});
                out.push_back({x0, y0});
                out.push_back({x1, y1});
            }
        }
        return out;
    }

    bool initialize(ID3D12Device* device){
        std::lock_guard lock{m_mutex};
        if(!device)return false;
        m_device=device;
        if(!compile_pipeline_common(device))return false;
        m_ellipse_verts=build_ellipse_corner_mask();
        m_ellipse_vb=create_upload_vb(device,m_ellipse_verts);
        m_ready=(m_root_sig!=nullptr && m_vs!=nullptr && m_ellipse_vb!=nullptr);
        m_enabled.store(m_ready && m_mode!=Mode::off,std::memory_order_release);
        return m_ready;
    }

    bool configure(const std::filesystem::path& path,Mode initial=Mode::off){
        if(!path.empty() && !path.is_absolute())return false;
        std::lock_guard lock{m_mutex};
        m_path=path;m_stamp={};m_next_ms=0;
        m_mode=initial;
        m_enabled.store(m_ready && m_mode!=Mode::off,std::memory_order_release);
        return true;
    }

    void set_mode(Mode m){
        std::lock_guard lock{m_mutex};
        m_mode=m;
        m_enabled.store(m_ready && m_mode!=Mode::off,std::memory_order_release);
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
        m_enabled.store(m_ready && m_mode!=Mode::off,std::memory_order_release);
        return true;
    }

    void set_xr_mesh(uint32_t eye,std::vector<Vertex> ndc_triangles){
        if(eye>1)return;
        // Also publish the exact same NDC triangles to GpuFoveatedVrs for 4x4 hidden-corner tiles.
        std::vector<GpuFoveatedVrs::Triangle> vrs_tris;
        vrs_tris.reserve(ndc_triangles.size()/3);
        for(size_t i=0;i+2<ndc_triangles.size();i+=3){
            vrs_tris.push_back({ndc_triangles[i].x,ndc_triangles[i].y,
                                ndc_triangles[i+1].x,ndc_triangles[i+1].y,
                                ndc_triangles[i+2].x,ndc_triangles[i+2].y});
        }
        GpuFoveatedVrs::get().set_hidden_mesh(eye,std::move(vrs_tris));
        std::lock_guard lock{m_mutex};
        m_xr_verts[eye]=std::move(ndc_triangles);
        m_xr_vb[eye].Reset();
        if(m_device && !m_xr_verts[eye].empty())m_xr_vb[eye]=create_upload_vb(m_device.Get(),m_xr_verts[eye]);
    }

    void track_dsv(D3D12_CPU_DESCRIPTOR_HANDLE handle,ID3D12Resource* resource,const D3D12_DEPTH_STENCIL_VIEW_DESC* desc){
        if(!m_enabled.load(std::memory_order_relaxed) || !handle.ptr || !resource)return;
        const auto rd=resource->GetDesc();
        if(rd.Dimension!=D3D12_RESOURCE_DIMENSION_TEXTURE2D || rd.SampleDesc.Count!=1)return;
        DXGI_FORMAT fmt=desc && desc->Format!=DXGI_FORMAT_UNKNOWN?desc->Format:rd.Format;
        fmt=normalize_dsv_format(fmt);
        if(fmt==DXGI_FORMAT_UNKNOWN)return;
        std::lock_guard lock{m_mutex};
        if(m_dsvs.size()>=2048)m_dsvs.clear();
        m_dsvs[handle.ptr]={uint32_t(rd.Width),rd.Height,fmt};
    }

    std::optional<DsvInfo> lookup_dsv(D3D12_CPU_DESCRIPTOR_HANDLE handle)const{
        std::lock_guard lock{m_mutex};
        const auto it=m_dsvs.find(handle.ptr);
        return it==m_dsvs.end()?std::nullopt:std::optional{it->second};
    }

    void set_eye_slot_provider(std::function<std::optional<uint32_t>()> provider){
        std::lock_guard lock{m_mutex};m_eye_slot=std::move(provider);
    }

    // Hook entry called right after ClearDepthStencilView(0.0f) on a full target.
    // Disarmed on live game command lists (2026-12-20 RTX 4090 live test): D3D12
    // SetGraphicsRootSignature invalidates all previously bound root arguments and
    // desynchronizes the engine's cached root-signature/PSO state on the active command
    // list, causing an immediate nvwgf2umx.dll null-deref (0xc0000005) on the next draw.
    // OpenXR XR_KHR_visibility_mask triangles are still published to GpuFoveatedVrs (4x4
    // shading rate on hidden corners), which uses RSSetShadingRateImage without touching
    // root signature, PSO, or render targets. Explicit stamp() remains for isolated lists.
    bool on_depth_clear(ID3D12GraphicsCommandList* command,D3D12_CPU_DESCRIPTOR_HANDLE dsv){
        if(!m_enabled.load(std::memory_order_acquire) || !command || !dsv.ptr)return false;
        std::lock_guard lock{m_mutex};
        ++m_skipped;
        return false;
    }

    bool enabled()const noexcept{return m_enabled.load(std::memory_order_acquire);}
    Status status()const{
        std::lock_guard lock{m_mutex};
        return {m_ready,m_enabled.load(std::memory_order_relaxed),m_mode,
                {m_xr_verts[0].size()/3,m_xr_verts[1].size()/3},m_stamps,m_skipped,m_errors};
    }

    // Stamp hidden-area triangles at z = 1.0 (reversed-Z near plane) directly into the cleared DSV.
    // Returns true if a draw was emitted.
    bool stamp(ID3D12GraphicsCommandList* command,D3D12_CPU_DESCRIPTOR_HANDLE dsv,uint32_t eye_slot,
               std::optional<DsvInfo> explicit_info=std::nullopt){
        if(!m_enabled.load(std::memory_order_acquire) || !command || !dsv.ptr || eye_slot>1)return false;
        DsvInfo info{};
        ID3D12PipelineState* pso{};
        ID3D12RootSignature* root{};
        D3D12_VERTEX_BUFFER_VIEW vbv{};
        UINT vertex_count{};
        {
            std::lock_guard lock{m_mutex};
            if(!m_ready || !m_device || m_mode==Mode::off)return false;
            if(explicit_info)info=*explicit_info;
            else{
                const auto it=m_dsvs.find(dsv.ptr);
                if(it==m_dsvs.end()){++m_skipped;return false;}
                info=it->second;
            }
            if(info.width<64 || info.height<64 || info.format==DXGI_FORMAT_UNKNOWN){++m_skipped;return false;}
            pso=get_or_create_pso_locked(info.format);
            if(!pso){++m_errors;return false;}
            root=m_root_sig.Get();
            const bool use_xr=(m_mode==Mode::xr) && !m_xr_verts[eye_slot].empty();
            if(use_xr){
                if(!m_xr_vb[eye_slot])m_xr_vb[eye_slot]=create_upload_vb(m_device.Get(),m_xr_verts[eye_slot]);
                if(!m_xr_vb[eye_slot]){++m_errors;return false;}
                vbv={m_xr_vb[eye_slot]->GetGPUVirtualAddress(),UINT(m_xr_verts[eye_slot].size()*sizeof(Vertex)),sizeof(Vertex)};
                vertex_count=UINT(m_xr_verts[eye_slot].size());
            }else if(m_mode==Mode::ellipse || (m_mode==Mode::xr && m_xr_verts[eye_slot].empty())){
                if(!m_ellipse_vb || m_ellipse_verts.empty()){++m_skipped;return false;}
                vbv={m_ellipse_vb->GetGPUVirtualAddress(),UINT(m_ellipse_verts.size()*sizeof(Vertex)),sizeof(Vertex)};
                vertex_count=UINT(m_ellipse_verts.size());
            }else{
                ++m_skipped;return false;
            }
            ++m_stamps;
        }
        D3D12_VIEWPORT vp{0.0f,0.0f,float(info.width),float(info.height),0.0f,1.0f};
        D3D12_RECT sc{0,0,LONG(info.width),LONG(info.height)};
        GpuApiForwardScope forward;
        command->SetGraphicsRootSignature(root);
        command->SetPipelineState(pso);
        command->RSSetViewports(1,&vp);
        command->RSSetScissorRects(1,&sc);
        command->OMSetRenderTargets(0,nullptr,FALSE,&dsv);
        command->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        command->IASetVertexBuffers(0,1,&vbv);
        command->DrawInstanced(vertex_count,1,0,0);
        return true;
    }

    void reset_device(){
        std::lock_guard lock{m_mutex};
        m_psos.clear();m_dsvs.clear();
        m_xr_vb[0].Reset();m_xr_vb[1].Reset();m_ellipse_vb.Reset();
        m_root_sig.Reset();m_vs.Reset();m_device.Reset();
        m_ready=false;m_enabled.store(false,std::memory_order_release);
    }

private:
    static DXGI_FORMAT normalize_dsv_format(DXGI_FORMAT f){
        switch(f){
            case DXGI_FORMAT_D32_FLOAT:
            case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_D32_FLOAT;
            case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
            case DXGI_FORMAT_R32G8X24_TYPELESS: return DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
            case DXGI_FORMAT_D24_UNORM_S8_UINT:
            case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_D24_UNORM_S8_UINT;
            case DXGI_FORMAT_D16_UNORM:
            case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_D16_UNORM;
            default: return DXGI_FORMAT_UNKNOWN;
        }
    }

    bool compile_pipeline_common(ID3D12Device* device){
        using CompileFn=HRESULT(WINAPI*)(LPCVOID,SIZE_T,LPCSTR,const void*,void*,LPCSTR,LPCSTR,UINT,UINT,ID3DBlob**,ID3DBlob**);
        static const auto compile_fn=[]()->CompileFn{
            HMODULE mod=GetModuleHandleW(L"d3dcompiler_47.dll");
            if(!mod)mod=LoadLibraryW(L"d3dcompiler_47.dll");
            return mod?reinterpret_cast<CompileFn>(GetProcAddress(mod,"D3DCompile")):nullptr;
        }();
        if(!compile_fn)return false;
        static constexpr const char* VS_SRC=
            "float4 main(float2 p : POSITION) : SV_Position { return float4(p.xy, 1.0, 1.0); }\n";
        Microsoft::WRL::ComPtr<ID3DBlob> errors;
        if(FAILED(compile_fn(VS_SRC,std::strlen(VS_SRC),nullptr,nullptr,nullptr,"main","vs_5_0",0,0,&m_vs,&errors)))return false;
        D3D12_ROOT_SIGNATURE_DESC rs{}; rs.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        Microsoft::WRL::ComPtr<ID3DBlob> sig;
        if(FAILED(D3D12SerializeRootSignature(&rs,D3D_ROOT_SIGNATURE_VERSION_1,&sig,&errors)))return false;
        return SUCCEEDED(device->CreateRootSignature(0,sig->GetBufferPointer(),sig->GetBufferSize(),IID_PPV_ARGS(&m_root_sig)));
    }

    ID3D12PipelineState* get_or_create_pso_locked(DXGI_FORMAT dsv_format){
        if(const auto it=m_psos.find(dsv_format); it!=m_psos.end())return it->second.Get();
        if(!m_device || !m_root_sig || !m_vs)return nullptr;
        D3D12_INPUT_ELEMENT_DESC elem{"POSITION",0,DXGI_FORMAT_R32G32_FLOAT,0,0,D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,0};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature=m_root_sig.Get();
        desc.VS={m_vs->GetBufferPointer(),m_vs->GetBufferSize()};
        desc.InputLayout={&elem,1};
        desc.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        desc.NumRenderTargets=0;
        desc.DSVFormat=dsv_format;
        desc.SampleDesc.Count=1;
        desc.SampleMask=UINT_MAX;
        desc.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
        desc.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        desc.RasterizerState.DepthClipEnable=FALSE;
        desc.DepthStencilState.DepthEnable=TRUE;
        desc.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;
        desc.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;
        desc.BlendState.RenderTarget[0].RenderTargetWriteMask=0;
        Microsoft::WRL::ComPtr<ID3D12PipelineState> pso;
        if(FAILED(m_device->CreateGraphicsPipelineState(&desc,IID_PPV_ARGS(&pso))))return nullptr;
        auto* raw=pso.Get();
        m_psos.emplace(dsv_format,std::move(pso));
        return raw;
    }

    static Microsoft::WRL::ComPtr<ID3D12Resource> create_upload_vb(ID3D12Device* device,const std::vector<Vertex>& verts){
        if(!device || verts.empty())return {};
        const UINT64 bytes=UINT64(verts.size()*sizeof(Vertex));
        D3D12_HEAP_PROPERTIES heap{}; heap.Type=D3D12_HEAP_TYPE_UPLOAD; heap.CreationNodeMask=heap.VisibleNodeMask=1;
        D3D12_RESOURCE_DESC desc{}; desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER; desc.Width=bytes; desc.Height=1;
        desc.DepthOrArraySize=1; desc.MipLevels=1; desc.SampleDesc.Count=1; desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        Microsoft::WRL::ComPtr<ID3D12Resource> buf;
        if(FAILED(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&buf))))return {};
        void* mapped{}; D3D12_RANGE none{0,0};
        if(FAILED(buf->Map(0,&none,&mapped)))return {};
        std::memcpy(mapped,verts.data(),size_t(bytes));
        buf->Unmap(0,nullptr);
        return buf;
    }

    mutable std::mutex m_mutex;
    Microsoft::WRL::ComPtr<ID3D12Device> m_device;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_root_sig;
    Microsoft::WRL::ComPtr<ID3DBlob> m_vs;
    std::unordered_map<DXGI_FORMAT,Microsoft::WRL::ComPtr<ID3D12PipelineState>> m_psos;
    std::unordered_map<uintptr_t,DsvInfo> m_dsvs;
    std::array<std::vector<Vertex>,2> m_xr_verts{};
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>,2> m_xr_vb{};
    std::vector<Vertex> m_ellipse_verts;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_ellipse_vb;
    bool m_ready{};
    Mode m_mode{Mode::off};
    std::atomic<bool> m_enabled{};
    std::filesystem::path m_path; FileStamp m_stamp; double m_next_ms{};
    std::function<std::optional<uint32_t>()> m_eye_slot;
    uint64_t m_stamps{}, m_skipped{}, m_errors{};
};
