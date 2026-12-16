#pragma once
#include "VrPoseEditor.h"
#include "VrAimDot.h"
namespace vr_pose {
// A sphere at the same world point used for picking. Both eyes intersect this
// one sphere; they do not get independently facing discs or shifted handles.
struct SphereDraw {
    std::array<float,16> corners{};
    std::array<float,4> centre_radius{},plane{}; // Eye coordinates; plane = left,top,width,height at centre.z.
};
inline std::optional<SphereDraw> sphere(const Marker& marker,const Matrix& eye,const Matrix& projection){
    if(!vr_arm::finite(marker.point)||!std::isfinite(marker.radius)||!(marker.radius>0)||
       !std::ranges::all_of(marker.colour,[](float v){return std::isfinite(v)&&v>=0&&v<=1;})||
       !vr_camera::rigid(eye,false)||!std::ranges::all_of(projection,[](float v){return std::isfinite(v);}))return {};
    const auto e=vr_hud_detail::times({marker.point[0],marker.point[1],marker.point[2],1},vr_camera::inverse(eye));
    const float r=marker.radius,z=e[2],den=z*z-r*r;
    if(!(z>r+1e-4f))return {}; // No sphere spanning or behind the eye plane.
    const auto bounds=[&](float axis){
        const float middle=axis*z*z/den,half=z*r*std::sqrt(axis*axis+den)/den;
        return std::array{middle-half,middle+half};
    };
    const auto x=bounds(e[0]),y=bounds(e[1]);SphereDraw out;
    out.centre_radius={e[0],e[1],z,r};out.plane={x[0],y[1],x[1]-x[0],y[1]-y[0]};
    for(size_t c=0;c<4;++c){
        const auto p=vr_hud_detail::times({x[c==0||c==3?0:1],y[c<2?1:0],z,1},projection);
        if(!(p[3]>0))return {};
        out.corners[c*4]=p[0];out.corners[c*4+1]=p[1];out.corners[c*4+2]=0;out.corners[c*4+3]=p[3];
    }
    if(!std::ranges::all_of(out.corners,[](float v){return std::isfinite(v);}))return {};
    return out;
}
inline std::optional<std::array<float,16>> clip(const Marker& marker,const Matrix& eye,const Matrix& projection){
    const auto draw=sphere(marker,eye,projection);return draw?std::optional{draw->corners}:std::nullopt;
}
}
