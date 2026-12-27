#pragma once
#include <d3d12.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <array>
#include <cfloat>
#include <string>
#pragma comment(lib,"gdi32.lib")
#pragma comment(lib,"d3dcompiler.lib")

// Optional native menu image composition; called on the game's direct queue.
// Every reusable eye slot owns its descriptors until that slot's fence completes.
class MenuPanelRenderer {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    Ptr<ID3D12RootSignature> m_root;Ptr<ID3D12PipelineState> m_pipeline;DXGI_FORMAT m_format{};
    // Rasterise once. One byte of coverage per pixel, six controller/loadout pages.
    Ptr<ID3D12Resource> m_help;
    bool make_help(ID3D12Device* device) {
        constexpr int width=1024,height=144,pages=6;
        D3D12_HEAP_PROPERTIES heap{};heap.Type=D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC desc{};desc.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width=width*height*pages;desc.Height=desc.DepthOrArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
        desc.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        Ptr<ID3D12Resource> buffer;
        if(FAILED(device->CreateCommittedResource(&heap,D3D12_HEAP_FLAG_NONE,&desc,D3D12_RESOURCE_STATE_GENERIC_READ,nullptr,IID_PPV_ARGS(&buffer))))return false;
        void* dst{};D3D12_RANGE empty{};
        if(FAILED(buffer->Map(0,&empty,&dst)))return false;
        BITMAPINFO info{};auto& h=info.bmiHeader;h.biSize=sizeof(h);h.biWidth=width;h.biHeight=-height;h.biPlanes=1;h.biBitCount=32;
        auto dc=CreateCompatibleDC(nullptr);void* pixels{};
        auto bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
        auto font=CreateFontW(-30,0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,ANTIALIASED_QUALITY,0,L"Segoe UI");
        bool ok=dc && bitmap && font && pixels;
        if(ok) {
            auto old=SelectObject(dc,bitmap),prev=SelectObject(dc,font);
            SetTextColor(dc,RGB(255,255,255));SetBkMode(dc,TRANSPARENT);
            for(int page=0;page<pages;++page) {
                const bool touch=page%2,walker=page>=4,left=page==2 || page==3;
                const std::string main=left?"Left ":"Right ",off=left?"Right ":"Left ";
                const std::string action=left && touch?"Y":"B";
                const std::string lines[3]={
                    walker?"DREAD   |   Punch left   |   Fire right   |   Heal: Left "+std::string(touch?"X":"A") :
                        "MARINE   |   Stim: "+(touch?main+"stick up":off+"pad right")+"   |   Swap: "+main+"hip grip",
                    walker?"Stomp: Hold right stick click 0.5 s"+std::string(touch?"":" or press right pad"):
                        main+"trigger: Primary   |   "+off+"trigger: Pistol or zoom",
                    "Look + hold "+main+action+" to use   |   "+main+(left && touch?"X":"A")+" to dodge"};
                PatBlt(dc,0,0,width,height,BLACKNESS);
                for(int i=0;i<3;++i) {
                    SIZE size{};const auto& line=lines[i];
                    ok=ok && GetTextExtentPoint32A(dc,line.data(),int(line.size()),&size) && size.cx<width &&
                        TextOutA(dc,(width-size.cx)/2,i*46+4,line.data(),int(line.size()));
                }
                GdiFlush();
                for(int i=0;i<width*height;++i)static_cast<unsigned char*>(dst)[page*width*height+i]=static_cast<unsigned char*>(pixels)[4*i];
            }
            SelectObject(dc,prev);SelectObject(dc,old);
        }
        if(font)DeleteObject(font);
        if(bitmap)DeleteObject(bitmap);
        if(dc)DeleteDC(dc);
        buffer->Unmap(0,nullptr);
        if(ok)m_help=buffer;
        return ok;
    }
public:
    struct Bindings {Ptr<ID3D12DescriptorHeap> srv,rtv;};
    HRESULT prepare(ID3D12Device* device,DXGI_FORMAT format,Bindings& bindings) {
        if(!bindings.srv) {
            D3D12_DESCRIPTOR_HEAP_DESC desc{};desc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;desc.NumDescriptors=1;desc.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            auto hr=device->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&bindings.srv));if(FAILED(hr)) return hr;
            desc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_RTV;desc.Flags=D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
            hr=device->CreateDescriptorHeap(&desc,IID_PPV_ARGS(&bindings.rtv));if(FAILED(hr)) {bindings.srv.Reset();return hr;}
        }
        if(!m_help)make_help(device);
        if(m_pipeline && m_format==format) return S_OK;
        static constexpr char shader[]=R"(
cbuffer Transform : register(b0) {float4 row_u,row_v,row_w;}
ByteAddressBuffer help : register(t1);
Texture2D source_image : register(t0);SamplerState linear_clamp : register(s0);
struct Vertex {float4 position:SV_Position;float2 uv:TEXCOORD0;};
Vertex vs(uint id:SV_VertexID) {Vertex v;v.uv=float2((id<<1)&2,id&2);v.position=float4(v.uv.x*2-1,1-v.uv.y*2,0,1);return v;}
float4 ps(Vertex v):SV_Target {float4 p=float4(v.uv,1,0);float w=dot(row_w,p);
 if(w<=0) return float4(0,0,0,1);float2 uv=float2(dot(row_u,p),dot(row_v,p))/w;
 if(row_u.w>=1 && row_u.w<=6 && uv.x>=0 && uv.x<1 && uv.y>=1.015 && uv.y<1.265) {
    uint2 xy=min(uint2(uv.x*1024,(uv.y-1.015)*576),uint2(1023,143));
    uint pos=((uint(row_u.w)-1)*144+xy.y)*1024+xy.x;
    float ink=((help.Load(pos & ~3u)>>((pos&3u)*8))&255u)/255.0;
    float3 paper=xy.y<46?float3(1,.76,.32):float3(.94,.97,1);
    return float4(lerp(float3(.026,.052,.079),paper,ink),1);
 }
 if(any(uv<0) || any(uv>1)) return float4(0,0,0,1);return float4(source_image.Sample(linear_clamp,uv).rgb,1);}
)";
        Ptr<ID3DBlob> vs,ps,error;
        auto hr=D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"vs","vs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&vs,&error);if(FAILED(hr)) return hr;
        hr=D3DCompile(shader,sizeof(shader)-1,nullptr,nullptr,nullptr,"ps","ps_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&ps,&error);if(FAILED(hr)) return hr;
        D3D12_DESCRIPTOR_RANGE range{};range.RangeType=D3D12_DESCRIPTOR_RANGE_TYPE_SRV;range.NumDescriptors=1;
        D3D12_ROOT_PARAMETER parameters[3]{};parameters[2].ParameterType=D3D12_ROOT_PARAMETER_TYPE_SRV;parameters[2].Descriptor.ShaderRegister=1;parameters[0].ParameterType=D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;parameters[0].Constants.Num32BitValues=12;
        parameters[1].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;parameters[1].DescriptorTable={1,&range};
        D3D12_STATIC_SAMPLER_DESC sampler{};sampler.Filter=D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D12_TEXTURE_ADDRESS_MODE_CLAMP;sampler.MaxLOD=FLT_MAX;sampler.ShaderVisibility=D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC signature{};signature.NumParameters=3;signature.pParameters=parameters;signature.NumStaticSamplers=1;signature.pStaticSamplers=&sampler;
        Ptr<ID3DBlob> root_blob;hr=D3D12SerializeRootSignature(&signature,D3D_ROOT_SIGNATURE_VERSION_1,&root_blob,&error);if(FAILED(hr)) return hr;
        hr=device->CreateRootSignature(0,root_blob->GetBufferPointer(),root_blob->GetBufferSize(),IID_PPV_ARGS(&m_root));if(FAILED(hr)) return hr;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline{};pipeline.pRootSignature=m_root.Get();
        pipeline.VS={vs->GetBufferPointer(),vs->GetBufferSize()};pipeline.PS={ps->GetBufferPointer(),ps->GetBufferSize()};
        pipeline.SampleMask=UINT_MAX;pipeline.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;pipeline.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
        pipeline.BlendState.RenderTarget[0].RenderTargetWriteMask=D3D12_COLOR_WRITE_ENABLE_ALL;
        pipeline.DepthStencilState.DepthFunc=D3D12_COMPARISON_FUNC_ALWAYS;
        pipeline.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;pipeline.NumRenderTargets=1;pipeline.RTVFormats[0]=format;pipeline.SampleDesc.Count=1;
        hr=device->CreateGraphicsPipelineState(&pipeline,IID_PPV_ARGS(&m_pipeline));if(SUCCEEDED(hr)) m_format=format;return hr;
    }
    void draw(ID3D12Device* device,ID3D12GraphicsCommandList* commands,Bindings& bindings,ID3D12Resource* source,ID3D12Resource* target,const std::array<float,12>& transform) {
        // The view reads the menu in its own format: the back buffer can be BGRA or sRGB while the eye is not (EyeTextureCapture accepts all four).
        const auto desc=target->GetDesc();D3D12_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=source->GetDesc().Format;srv.ViewDimension=D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Shader4ComponentMapping=D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;srv.Texture2D.MipLevels=1;
        device->CreateShaderResourceView(source,&srv,bindings.srv->GetCPUDescriptorHandleForHeapStart());
        const auto rtv=bindings.rtv->GetCPUDescriptorHandleForHeapStart();device->CreateRenderTargetView(target,nullptr,rtv);
        commands->SetPipelineState(m_pipeline.Get());commands->SetGraphicsRootSignature(m_root.Get());
        ID3D12DescriptorHeap* heaps[]{bindings.srv.Get()};commands->SetDescriptorHeaps(1,heaps);
        auto rows=transform;
        if(!m_help)rows[3]=0;
        commands->SetGraphicsRootShaderResourceView(2,m_help?m_help->GetGPUVirtualAddress():0);
        commands->SetGraphicsRoot32BitConstants(0,12,rows.data(),0);commands->SetGraphicsRootDescriptorTable(1,bindings.srv->GetGPUDescriptorHandleForHeapStart());
        const D3D12_VIEWPORT viewport{0,0,float(desc.Width),float(desc.Height),0,1};const D3D12_RECT scissor{0,0,LONG(desc.Width),LONG(desc.Height)};
        commands->RSSetViewports(1,&viewport);commands->RSSetScissorRects(1,&scissor);commands->OMSetRenderTargets(1,&rtv,FALSE,nullptr);
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);commands->DrawInstanced(3,1,0,0);
    }
    void reset() {m_help.Reset();m_pipeline.Reset();m_root.Reset();m_format={};}
};
