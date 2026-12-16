#include "VrPoseMarkers.h"
#include "VrProjection.h"
#include <iostream>
#include <stdexcept>
namespace {
void require(bool value,const char* why){if(!value)throw std::runtime_error{why};}
}
int main(){try{
    using namespace vr_pose;
    Matrix projection{};require(vr_projection::build({-1.2f,.8f,-1,1.1f},.05f,1000,projection),"asymmetric projection");
    for(float units:std::array{.3f,.9f,1.477951f,3.f})for(float yaw:std::array{0.f,.6f}){
        auto anchor=vr_camera::IDENTITY;anchor[0]=std::cos(yaw);anchor[2]=-std::sin(yaw);anchor[8]=-std::sin(yaw);anchor[10]=-std::cos(yaw);
        anchor[12]=-14.48f;anchor[13]=-704.f;anchor[14]=-75.74f;
        auto controller=vr_camera::IDENTITY;controller[12]=.1f;controller[13]=-.15f;controller[14]=-.6f;
        const auto hand=vr_arm::wrist_world(anchor,controller,vr_camera::IDENTITY,units);require(bool(hand),"production hand mapping");
        Marker marker{vr_arm::position(*hand),.022f*units,{.1f,.8f,1,.8f}};
        std::array<Matrix,2> eyes;
        for(size_t eye=0;eye<2;++eye){
            auto relative=vr_camera::IDENTITY;relative[12]=eye?.032f:-.032f;Matrix view{};
            require(vr_camera::compose(anchor,relative,units,eyes[eye],view),"production stereo eye mapping");
            const auto draw=sphere(marker,eyes[eye],projection);require(bool(draw),"reachable hand sphere projects in both eyes");
            // Independent row-dot view calculation. The sphere centre and the
            // controller used for picking must give exactly the same eye ray.
            const auto delta=vr_arm::sub(marker.point,vr_arm::position(eyes[eye]));
            for(int axis=0;axis<3;++axis){float expected{};for(int k=0;k<3;++k)expected+=delta[k]*eyes[eye][axis*4+k];
                require(std::abs(expected-draw->centre_radius[axis])<.0001f,"sphere and picking centre agree through real viewer scale/yaw");}
            // All sampled surface points fit the tangent bounds, including
            // off-axis near nodes where a billboard's radius was too small.
            const auto& e=draw->centre_radius;const auto& b=draw->plane;
            for(int polar=1;polar<30;++polar)for(int azimuth=0;azimuth<60;++azimuth){
                const float p=polar*3.14159265f/30,a=azimuth*6.2831853f/60;
                const float x=e[0]+e[3]*std::sin(p)*std::cos(a),y=e[1]+e[3]*std::sin(p)*std::sin(a),z=e[2]+e[3]*std::cos(p);
                const float px=x*e[2]/z,py=y*e[2]/z;
                require(px>=b[0]-.0001f&&px<=b[0]+b[2]+.0001f&&py<=b[1]+.0001f&&py>=b[1]-b[3]-.0001f,"sphere silhouette stays inside projected tangent rectangle");
            }
        }
        const auto left=sphere(marker,eyes[0],projection),right=sphere(marker,eyes[1],projection);
        require(std::abs((left->centre_radius[0]-right->centre_radius[0])-.064f*units)<.0001f,"binocular separation retains physical IPD at viewer scale");
    }
    Marker invalid{{0,0,1},NAN,{1,1,1,1}};require(!sphere(invalid,vr_camera::IDENTITY,projection),"nonfinite radius refused");
    invalid.radius=.02f;invalid.point[2]=-.5f;require(!sphere(invalid,vr_camera::IDENTITY,projection),"behind-eye node refused");
    invalid.point[2]=.01f;require(!sphere(invalid,vr_camera::IDENTITY,projection),"sphere crossing eye plane refused");
    std::cout<<"pose markers: stereo hand registration, IPD, viewer scale and tangent bounds passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
