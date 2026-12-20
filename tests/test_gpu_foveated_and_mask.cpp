#include "GpuTestHost.h"
#include "GpuFoveatedVrs.h"
#include "GpuHiddenAreaMask.h"
#include <cmath>
#include <cstring>
#include <iostream>
#include <vector>

namespace {
std::vector<float> readback_depth_r32f(Host& host,ID3D12Resource* depth_tex,uint32_t w,uint32_t h){
    D3D12_RESOURCE_DESC desc=depth_tex->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{}; UINT rows{}; UINT64 row_bytes{}, total{};
    host.device->GetCopyableFootprints(&desc,0,1,0,&fp,&rows,&row_bytes,&total);
    D3D12_HEAP_PROPERTIES rb_heap{}; rb_heap.Type=D3D12_HEAP_TYPE_READBACK; rb_heap.CreationNodeMask=rb_heap.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC buf{}; buf.Dimension=D3D12_RESOURCE_DIMENSION_BUFFER; buf.Width=total; buf.Height=1;
    buf.DepthOrArraySize=1; buf.MipLevels=1; buf.SampleDesc.Count=1; buf.Layout=D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> rb;
    check(host.device->CreateCommittedResource(&rb_heap,D3D12_HEAP_FLAG_NONE,&buf,D3D12_RESOURCE_STATE_COPY_DEST,nullptr,IID_PPV_ARGS(&rb)));

    auto to_src=barrier(depth_tex,D3D12_RESOURCE_STATE_DEPTH_WRITE,D3D12_RESOURCE_STATE_COPY_SOURCE);
    host.commands->ResourceBarrier(1,&to_src);
    D3D12_TEXTURE_COPY_LOCATION dst{}; dst.pResource=rb.Get(); dst.Type=D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint=fp;
    D3D12_TEXTURE_COPY_LOCATION src{}; src.pResource=depth_tex; src.Type=D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; src.SubresourceIndex=0;
    host.commands->CopyTextureRegion(&dst,0,0,0,&src,nullptr);
    auto back=barrier(depth_tex,D3D12_RESOURCE_STATE_COPY_SOURCE,D3D12_RESOURCE_STATE_DEPTH_WRITE);
    host.commands->ResourceBarrier(1,&back);
    host.execute();

    uint8_t* mapped{}; D3D12_RANGE range{0,size_t(total)};
    check(rb->Map(0,&range,reinterpret_cast<void**>(&mapped)));
    std::vector<float> pixels(size_t(w)*size_t(h));
    for(uint32_t y=0;y<h;++y){
        std::memcpy(pixels.data()+size_t(y)*w, mapped+fp.Offset+size_t(y)*fp.Footprint.RowPitch, size_t(w)*sizeof(float));
    }
    D3D12_RANGE none{0,0};
    rb->Unmap(0,&none);
    return pixels;
}
}

int main(){try{
    // 1. GpuFoveatedVrs parsing & CPU tile-rate generation.
    require(GpuFoveatedVrs::parse("off")==GpuFoveatedVrs::Mode::off &&
            GpuFoveatedVrs::parse("conservative")==GpuFoveatedVrs::Mode::conservative &&
            GpuFoveatedVrs::parse("balanced")==GpuFoveatedVrs::Mode::balanced &&
            GpuFoveatedVrs::parse("aggressive")==GpuFoveatedVrs::Mode::aggressive &&
            !GpuFoveatedVrs::parse("bogus").has_value(),"VRS preset parsing");

    const uint32_t rt_w=1920, rt_h=1080, tile=16;
    const uint32_t tw=(rt_w+tile-1)/tile, th=(rt_h+tile-1)/tile;
    const auto rates=GpuFoveatedVrs::build_tile_rates(rt_w,rt_h,tile,GpuFoveatedVrs::Mode::balanced);
    require(rates.size()==size_t(tw)*size_t(th),"VRS tile map dimensions");
    const auto at=[&](uint32_t x,uint32_t y){return rates[size_t(y)*tw+x];};
    require(at(tw/2,th/2)==uint8_t(D3D12_SHADING_RATE_1X1),"center tile stays 1x1");
    require(at(0,0)==uint8_t(D3D12_SHADING_RATE_4X4) && at(tw-1,th-1)==uint8_t(D3D12_SHADING_RATE_4X4),"outer corners are 4x4");
    // Mid ring around ndc_x = 0.55, ndc_y = 0 -> x = 0.775 * tw
    require(at(uint32_t(0.775f*tw),th/2)==uint8_t(D3D12_SHADING_RATE_2X2),"mid ring is 2x2");

    // Hidden triangle forces center tile to 4x4 even in conservative mode.
    const std::vector<GpuFoveatedVrs::Triangle> center_tri{{-0.2f,-0.2f, 0.2f,-0.2f, 0.0f,0.2f}};
    const auto rates_masked=GpuFoveatedVrs::build_tile_rates(rt_w,rt_h,tile,GpuFoveatedVrs::Mode::conservative,center_tri);
    require(rates_masked[size_t(th/2)*tw+(tw/2)]==uint8_t(D3D12_SHADING_RATE_4X4),"hidden mesh triangle forces 4x4 rate");

    // 2. GpuHiddenAreaMask parsing & OpenXR tangent -> NDC math.
    require(GpuHiddenAreaMask::parse("off")==GpuHiddenAreaMask::Mode::off &&
            GpuHiddenAreaMask::parse("xr")==GpuHiddenAreaMask::Mode::xr &&
            GpuHiddenAreaMask::parse("ellipse")==GpuHiddenAreaMask::Mode::ellipse &&
            !GpuHiddenAreaMask::parse("bad").has_value(),"HAM preset parsing");

    // Asymmetric FOV: left=-1.0, right=0.5, down=-0.8, up=0.8.
    // Tangent (-1.0, 0.8) -> NDC (-1, +1); tangent (0.5, -0.8) -> NDC (+1, -1).
    const GpuHiddenAreaMask::FovTangents fov{-1.0f,0.5f,0.8f,-0.8f};
    const std::vector<GpuHiddenAreaMask::Vertex> tverts{{-1.0f,0.8f},{0.5f,-0.8f},{-0.25f,0.0f}};
    const std::vector<uint32_t> idx{0,1,2};
    const auto ndc=GpuHiddenAreaMask::xr_to_ndc_triangles(tverts,idx,fov);
    require(ndc.size()==3,"3 NDC vertices produced");
    require(std::abs(ndc[0].x-(-1.0f))<1e-5f && std::abs(ndc[0].y-1.0f)<1e-5f,"left-top tangent maps to (-1, +1)");
    require(std::abs(ndc[1].x-1.0f)<1e-5f && std::abs(ndc[1].y-(-1.0f))<1e-5f,"right-bottom tangent maps to (+1, -1)");
    require(std::abs(ndc[2].x)<1e-5f && std::abs(ndc[2].y)<1e-5f,"FOV midpoint maps to (0, 0)");

    // 3. Real D3D12 WARP GPU tests.
    Host host;

    // 3a. VRS on WARP (if Tier 2 supported on this WARP runtime).
    GpuFoveatedVrs vrs;
    vrs.configure({},GpuFoveatedVrs::Mode::balanced);
    const bool vrs_ok=vrs.initialize(host.device.Get(),host.queue.Get());
    const auto vrs_st=vrs.status();
    std::cout<<"WARP VRS tier="<<vrs_st.tier<<" tile="<<vrs_st.tile_size<<" supported="<<vrs_st.supported<<"\n";
    if(vrs_ok){
        host.begin();
        vrs.on_render_targets_bound(host.commands.Get(),1920,1080,true,true,0);
        require(vrs.status().applied==1 && vrs.status().images_built==1,"VRS applies on 3D pass");
        vrs.on_render_targets_bound(host.commands.Get(),1920,1080,false,true,0);
        require(vrs.status().resets==1,"VRS resets on 2D/UI pass without depth");
        host.execute();
    }

    // 3b. Hidden Area Mask real WARP depth render + pixel readback!
    GpuHiddenAreaMask mask;
    require(mask.initialize(host.device.Get()),"HAM initializes shader/root-sig/VB on WARP");
    mask.set_mode(GpuHiddenAreaMask::Mode::ellipse);

    constexpr uint32_t W=64, H=64;
    D3D12_HEAP_PROPERTIES def_heap{}; def_heap.Type=D3D12_HEAP_TYPE_DEFAULT; def_heap.CreationNodeMask=def_heap.VisibleNodeMask=1;
    D3D12_RESOURCE_DESC ddesc{};
    ddesc.Dimension=D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    ddesc.Width=W; ddesc.Height=H; ddesc.DepthOrArraySize=1; ddesc.MipLevels=1;
    ddesc.Format=DXGI_FORMAT_R32_TYPELESS; ddesc.SampleDesc.Count=1;
    ddesc.Flags=D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    D3D12_CLEAR_VALUE clear_val{}; clear_val.Format=DXGI_FORMAT_D32_FLOAT; clear_val.DepthStencil.Depth=0.0f;
    ComPtr<ID3D12Resource> depth_tex;
    check(host.device->CreateCommittedResource(&def_heap,D3D12_HEAP_FLAG_NONE,&ddesc,D3D12_RESOURCE_STATE_DEPTH_WRITE,&clear_val,IID_PPV_ARGS(&depth_tex)));

    D3D12_DESCRIPTOR_HEAP_DESC dsv_heap_desc{}; dsv_heap_desc.Type=D3D12_DESCRIPTOR_HEAP_TYPE_DSV; dsv_heap_desc.NumDescriptors=1;
    ComPtr<ID3D12DescriptorHeap> dsv_heap;
    check(host.device->CreateDescriptorHeap(&dsv_heap_desc,IID_PPV_ARGS(&dsv_heap)));
    D3D12_DEPTH_STENCIL_VIEW_DESC dsv_desc{}; dsv_desc.Format=DXGI_FORMAT_D32_FLOAT; dsv_desc.ViewDimension=D3D12_DSV_DIMENSION_TEXTURE2D;
    const auto dsv_handle=dsv_heap->GetCPUDescriptorHandleForHeapStart();
    host.device->CreateDepthStencilView(depth_tex.Get(),&dsv_desc,dsv_handle);
    mask.track_dsv(dsv_handle,depth_tex.Get(),&dsv_desc);

    // Ellipse mode: clear to 0.0f (reversed-Z), stamp HAM -> corners=1.0f, center=0.0f.
    host.begin();
    host.commands->ClearDepthStencilView(dsv_handle,D3D12_CLEAR_FLAG_DEPTH,0.0f,0,0,nullptr);
    require(mask.stamp(host.commands.Get(),dsv_handle,0),"HAM ellipse stamp emits draw");
    const auto px_ellipse=readback_depth_r32f(host,depth_tex.Get(),W,H);
    const auto p_at=[&](const std::vector<float>& p,uint32_t x,uint32_t y){return p[size_t(y)*W+x];};
    require(p_at(px_ellipse,W/2,H/2)==0.0f,"center depth pixel stays 0.0f");
    require(p_at(px_ellipse,0,0)==1.0f && p_at(px_ellipse,W-1,0)==1.0f &&
            p_at(px_ellipse,0,H-1)==1.0f && p_at(px_ellipse,W-1,H-1)==1.0f,
            "all 4 hidden corners stamped to reversed-Z near (1.0f)");

    // XR mode: custom single top-left corner triangle -> (1,1)=1.0f, (62,62)=0.0f.
    mask.set_mode(GpuHiddenAreaMask::Mode::xr);
    mask.set_xr_mesh(0,{{-1.0f,1.0f},{-0.2f,1.0f},{-1.0f,0.2f}});
    host.begin();
    host.commands->ClearDepthStencilView(dsv_handle,D3D12_CLEAR_FLAG_DEPTH,0.0f,0,0,nullptr);
    require(mask.stamp(host.commands.Get(),dsv_handle,0),"HAM xr stamp emits draw");
    const auto px_xr=readback_depth_r32f(host,depth_tex.Get(),W,H);
    require(p_at(px_xr,1,1)==1.0f,"XR hidden corner stamped to 1.0f");
    require(p_at(px_xr,W/2,H/2)==0.0f && p_at(px_xr,W-2,H-2)==0.0f,"unmasked region stays 0.0f");

    // Live mid-list ClearDepthStencilView hook must stay disarmed (prevents D3D12 root-sig clobber).
    mask.set_eye_slot_provider([](){return std::optional<uint32_t>{0u};});
    const uint64_t skipped_before=mask.status().skipped;
    require(!mask.on_depth_clear(host.commands.Get(),dsv_handle),"mid-list on_depth_clear stays disarmed");
    require(mask.status().skipped==skipped_before+1,"disarmed on_depth_clear records skip");

    std::cout<<"gpu foveated VRS and hidden area mask: tile map, XR math and WARP depth stamp PASS\n";
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
