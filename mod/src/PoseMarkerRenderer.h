#pragma once
#include "VrPoseMarkers.h"
#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <climits>

// Analytic spheres with their own depth attachment. A depth-only pass followed
// by equal-depth colour makes overlapping translucent nodes order-independent.
// Native scene depth is untouched: joints inside armour remain accessible.
class PoseMarkerRenderer {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D12RootSignature> m_root;
    Ptr<ID3D12PipelineState> m_depth_pass,m_colour_pass;
    Ptr<ID3D12Resource> m_depth;
    Ptr<ID3D12DescriptorHeap> m_dsv;
public:
    struct Bindings {Ptr<ID3D12DescriptorHeap> rtv;};
    struct Draw {vr_pose::SphereDraw sphere;std::array<float,4> colour;};
    HRESULT prepare(ID3D12Device* device,const D3D12_RESOURCE_DESC& target,Bindings& bindings){
        if(!bindings.rtv){D3D12_DESCRIPTOR_HEAP_DESC h{};h.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;h.NumDescriptors=1;
            const auto hr=device->CreateDescriptorHeap(&h,IID_PPV_ARGS(&bindings.rtv));if(FAILED(hr))return hr;}
        if(m_colour_pass)return S_OK; // EyeTextureCapture resets this on any device/size/format/queue change.
        static constexpr char shader[]=R"(
cbuffer Node : register(b0) {float4 corner[4];float4 sphere;float4 plane;float4 colour;}
struct V {float4 position:SV_Position;float3 ray:TEXCOORD0;};
V vs(uint id:SV_VertexID){
    static const uint order[6]={0,1,2,0,2,3};
    static const float2 uv[4]={float2(0,0),float2(1,0),float2(1,1),float2(0,1)};
    uint c=order[id];V v;v.position=corner[c];
    v.ray=float3(plane.x+uv[c].x*plane.z,plane.y-uv[c].y*plane.w,sphere.z);return v;
}
struct P {float4 colour:SV_Target;float depth:SV_Depth;};
P ps(V v){
    float3 ray=normalize(v.ray);
    float along=dot(ray,sphere.xyz);
    // Perpendicular distance avoids cancellation in b*b-c for distant small nodes.
    float3 perpendicular=sphere.xyz-along*ray;
    float discriminant=sphere.w*sphere.w-dot(perpendicular,perpendicular);
    if(discriminant<0) discard;
    float t=along-sqrt(max(0,discriminant));if(t<=0) discard;
    float3 hit=t*ray,normal=(hit-sphere.xyz)/sphere.w;
    float facing=saturate(dot(-ray,normal));
    float shade=.3+.7*facing;
    P p;p.colour=float4(colour.rgb*shade,colour.a);
    p.depth=1/(1+hit.z);return p;
})";
        Ptr<ID3DBlob> vs,ps,error;
        auto hr=D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"vs","vs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&vs,&error);if(FAILED(hr))return hr;
        hr=D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"ps","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&ps,&error);if(FAILED(hr))return hr;
        D3D12_ROOT_PARAMETER parameter{};parameter.ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;parameter.Constants.Num32BitValues=28;
        D3D12_ROOT_SIGNATURE_DESC signature{};signature.NumParameters=1;signature.pParameters=&parameter;
        Ptr<ID3DBlob> blob;hr=D3D12SerializeRootSignature(&signature,D3D_ROOT_SIGNATURE_VERSION_1,&blob,&error);if(FAILED(hr))return hr;
        hr=device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&m_root));if(FAILED(hr))return hr;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};p.pRootSignature=m_root.Get();p.VS={vs->GetBufferPointer(),vs->GetBufferSize()};p.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
        p.SampleMask=UINT_MAX;p.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;p.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;p.RasterizerState.DepthClipEnable=TRUE;
        p.DepthStencilState.DepthEnable=TRUE;p.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ALL;p.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_GREATER;
        p.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;p.NumRenderTargets=1;p.RTVFormats[0]=target.Format;p.DSVFormat=DXGI_FORMAT_D32_FLOAT;p.SampleDesc.Count=1;
        hr=device->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&m_depth_pass));if(FAILED(hr))return hr;
        p.DepthStencilState.DepthWriteMask=D3D12_DEPTH_WRITE_MASK_ZERO;p.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_EQUAL;
        auto& b=p.BlendState.RenderTarget[0];b.RenderTargetWriteMask=7;b.BlendEnable=TRUE;b.SrcBlend=D3D12_BLEND_SRC_ALPHA;b.DestBlend=D3D12_BLEND_INV_SRC_ALPHA;b.BlendOp=D3D12_BLEND_OP_ADD;
        b.SrcBlendAlpha=D3D12_BLEND_ZERO;b.DestBlendAlpha=D3D12_BLEND_ONE;b.BlendOpAlpha=D3D12_BLEND_OP_ADD;
        hr=device->CreateGraphicsPipelineState(&p,IID_PPV_ARGS(&m_colour_pass));if(FAILED(hr))return hr;
        D3D12_DESCRIPTOR_HEAP_DESC heap{};heap.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV;heap.NumDescriptors=1;
        hr=device->CreateDescriptorHeap(&heap,IID_PPV_ARGS(&m_dsv));if(FAILED(hr)){m_colour_pass.Reset();return hr;}
        D3D12_RESOURCE_DESC depth=target;depth.Format=DXGI_FORMAT_D32_FLOAT;depth.Flags=D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;depth.Layout=D3D12_TEXTURE_LAYOUT_UNKNOWN;
        D3D12_HEAP_PROPERTIES properties{};properties.Type=D3D12_HEAP_TYPE_DEFAULT;properties.CreationNodeMask=properties.VisibleNodeMask=1;
        D3D12_CLEAR_VALUE clear{};clear.Format=depth.Format;clear.DepthStencil.Depth=0;
        hr=device->CreateCommittedResource(&properties,D3D12_HEAP_FLAG_NONE,&depth,D3D12_RESOURCE_STATE_DEPTH_WRITE,&clear,IID_PPV_ARGS(&m_depth));
        if(FAILED(hr)){m_colour_pass.Reset();return hr;}
        device->CreateDepthStencilView(m_depth.Get(),nullptr,m_dsv->GetCPUDescriptorHandleForHeapStart());return S_OK;
    }
    void draw(ID3D12Device* device,ID3D12GraphicsCommandList* commands,Bindings& bindings,ID3D12Resource* target,std::span<const Draw> draws){
        // Coincident surfaces have equal depth. Keep their alpha tie order
        // deterministic too, rather than inheriting skeleton traversal order.
        std::vector<const Draw*> ordered;for(const auto& draw:draws)ordered.push_back(&draw);
        std::ranges::sort(ordered,[](const Draw* a,const Draw* b){return a->colour!=b->colour?a->colour<b->colour:a->sphere.centre_radius<b->sphere.centre_radius;});
        const auto desc=target->GetDesc();const auto rtv=bindings.rtv->GetCPUDescriptorHandleForHeapStart(),dsv=m_dsv->GetCPUDescriptorHandleForHeapStart();
        device->CreateRenderTargetView(target,nullptr,rtv);
        // The depth attachment is shared by successive captures on this one queue.
        // Queue order and a clear per eye keep it independent of image-slot leases.
        commands->ClearDepthStencilView(dsv,D3D12_CLEAR_FLAG_DEPTH,0,0,0,nullptr);
        const D3D12_VIEWPORT viewport{0,0,float(desc.Width),float(desc.Height),0,1};const D3D12_RECT scissor{0,0,LONG(desc.Width),LONG(desc.Height)};
        commands->RSSetViewports(1,&viewport);commands->RSSetScissorRects(1,&scissor);commands->OMSetRenderTargets(1,&rtv,FALSE,&dsv);
        commands->SetGraphicsRootSignature(m_root.Get());commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        for(int pass=0;pass<2;++pass){
            commands->SetPipelineState(pass?m_colour_pass.Get():m_depth_pass.Get());
            for(const auto* item:ordered){const auto& draw=*item;
                std::array<float,28> constants{};
                std::copy(draw.sphere.corners.begin(),draw.sphere.corners.end(),constants.begin());
                std::copy(draw.sphere.centre_radius.begin(),draw.sphere.centre_radius.end(),constants.begin()+16);
                std::copy(draw.sphere.plane.begin(),draw.sphere.plane.end(),constants.begin()+20);
                std::copy(draw.colour.begin(),draw.colour.end(),constants.begin()+24);
                commands->SetGraphicsRoot32BitConstants(0,28,constants.data(),0);commands->DrawInstanced(6,1,0,0);
            }
        }
    }
    void reset(){m_depth.Reset();m_dsv.Reset();m_depth_pass.Reset();m_colour_pass.Reset();m_root.Reset();}
};
