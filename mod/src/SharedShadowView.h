#pragma once
#include "NativeMemory.h"
#include "VrCameraPose.h"
#include <algorithm>
#include <optional>

// Input to the synchronous directional split builder only. It reads the world
// pose, near plane and four polygon corners, not the draw camera's projection.
// Keep the live camera entries, per-eye depth resources and caster lists intact.
namespace shared_shadow {
using Camera=native_memory::Block<0xa60>;
using Corners=std::array<float,8>;
struct View {
    vr_camera::Matrix world{};
    Corners corners{};
    float near_z{},far_z{};
};
inline std::optional<View> read_view(const Camera& camera){
    if(camera.get<uint32_t>(0xbc)!=4 || (camera.get<uint64_t>(0)&0x50000044))return {};
    View v{camera.get<vr_camera::Matrix>(0x34),camera.get<Corners>(0xc0),
           camera.get<float>(0xb4),camera.get<float>(0xb8)};
    const auto& p=v.corners;
    if(!vr_camera::rigid(v.world,false) || !(v.near_z>0 && v.far_z>v.near_z) ||
       !std::isfinite(v.far_z) || !(p[0]<0 && p[1]<0 && p[2]>0 && p[5]>0) ||
       p[0]!=p[6] || p[1]!=p[3] || p[2]!=p[4] || p[5]!=p[7])return {};
    return v;
}
inline std::optional<View> envelope(const Camera& left,const Camera& right){
    auto a=read_view(left),b=read_view(right);
    if(!a || !b || a->near_z!=b->near_z || a->far_z!=b->far_z)return {};
    // Parallel views only. A canted pair would also require transforming
    // each of its corner rays into the common basis.
    for(int i=0;i<12;++i)if(a->world[i]!=b->world[i])return {};
    View out=*a;
    float separation2=0;
    for(int i=12;i<15;++i){
        const float delta=b->world[i]-a->world[i];
        separation2+=delta*delta;
        out.world[i]+=delta*.5f;
    }
    if(!(separation2>1e-8f && separation2<=.25f*.25f))return {};
    // For either side of a parallel frustum the slope from the midpoint
    // is s + offset / depth. Bound both endpoints (near and infinity).
    float x0=0,y0=0,x1=0,y1=0;
    for(const auto* eye:{&*a,&*b}){
        float offset[3]{};
        for(int j=0;j<3;++j)for(int i=0;i<3;++i)
            offset[j]+=(eye->world[12+i]-out.world[12+i])*out.world[j*4+i];
        if(std::abs(offset[2])>1e-4f)return {};
        const auto& p=eye->corners;
        const float n=out.near_z;
        // Allow for the residual longitudinal component from float rounding.
        if(n<=std::abs(offset[2]))return {};
        const float scale=n/(n+offset[2]);
        x0=std::min({x0,p[0],(p[0]+offset[0])*scale});
        x1=std::max({x1,p[2],(p[2]+offset[0])*scale});
        y0=std::min({y0,p[1],(p[1]+offset[1])*scale});
        y1=std::max({y1,p[5],(p[5]+offset[1])*scale});
    }
    out.corners={x0,y0,x1,y0,x1,y1,x0,y1};
    for(float v:out.corners)if(!std::isfinite(v) || std::abs(v)>4*out.near_z)return {};
    return out;
}
inline void apply(Camera& copy,const View& view){
    const auto inverse=vr_camera::inverse(view.world);
    std::memcpy(copy.bytes.data()+0x34,view.world.data(),64);
    std::memcpy(copy.bytes.data()+0x74,inverse.data(),64);
    std::memcpy(copy.bytes.data()+0xc0,view.corners.data(),sizeof(view.corners));
    const auto& p=view.corners;
    const std::array<float,4> rect{p[0],p[1],p[2]-p[0],p[5]-p[1]};
    std::memcpy(copy.bytes.data()+0x160,rect.data(),sizeof(rect));
}
} // namespace shared_shadow
