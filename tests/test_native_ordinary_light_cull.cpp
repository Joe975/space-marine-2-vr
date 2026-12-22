#include "NativeOrdinaryLightCull.h"
#include <cstdlib>
#include <iostream>
#include <limits>
using namespace stereo_light_cull;
void check(bool ok,const char* label){if(!ok){std::cerr<<label<<'\n';std::exit(1);}}
int main(){
    // A box-shaped view: x -10..10, y -10..10, z 1..100, normals pointing in, as the engine stores them.
    struct Plane {float n[3];float d;uint8_t pad,corner[3];};static_assert(sizeof(Plane)==native_hzb_culling::PLANE_SIZE);
    struct View {int32_t count;Plane planes[13];} view{6,{{{1,0,0},-10},{{-1,0,0},-10},{{0,1,0},-10},{{0,-1,0},-10},{{0,0,1},1},{{0,0,-1},-100}}};
    const auto* raw=reinterpret_cast<const uint8_t*>(&view);
    check(reaches_view(raw,{0,0,50},0),"a light standing in the view reaches it");
    check(!reaches_view(raw,{11,0,50},0),"one just outside with no range doesn't");
    check(reaches_view(raw,{12,0,50},3),"a range that crosses the edge does");
    check(!reaches_view(raw,{12,0,50},1.9f),"a range that stops short doesn't");
    check(reaches_view(raw,{12,12,50},3),"past a corner, near enough");
    check(!reaches_view(raw,{12,12,50},2.5f),"past a corner, each edge alone is in range but the corner isn't");
    check(!reaches_view(raw,{0,0,-5},4),"behind the camera and out of range");
    view.planes[0].n[0]=2;view.planes[0].d=-20;
    check(reaches_view(raw,{-12,0,50},3) && !reaches_view(raw,{-12,0,50},1.9f),"plane length doesn't change the distance");
    view.planes[0].n[0]=1;view.planes[0].d=-10;
    const float nan=std::numeric_limits<float>::quiet_NaN(),inf=std::numeric_limits<float>::infinity();
    check(!reaches_view(raw,{nan,0,50},3) && !reaches_view(raw,{0,0,50},nan) && !reaches_view(raw,{0,0,50},inf) && !reaches_view(raw,{0,0,50},-1),"bad numbers keep the light's test");
    view.count=0;check(!reaches_view(raw,{0,0,50},3),"no planes prove nothing");
    view.count=13;check(!reaches_view(raw,{0,0,50},3),"a bad plane count refuses");view.count=6;

    check(hidden_from_left(2,raw,POINT_LIGHT,{0,0,50},8),"right bit only, in the left eye's view: the left eye found it hidden");
    check(!hidden_from_left(3,raw,POINT_LIGHT,{0,0,50},8) && !hidden_from_left(1,raw,POINT_LIGHT,{0,0,50},8) && !hidden_from_left(0,raw,POINT_LIGHT,{0,0,50},8),"only a right-eye-only light can be skipped");
    check(hidden_from_left(0x86,raw,POINT_LIGHT,{0,0,50},8),"shadow camera bits don't matter");
    check(!hidden_from_left(2,raw,POINT_LIGHT,{12,0,50},3),"half the range is trusted, so a light at the edge keeps its test");
    check(hidden_from_left(2,raw,POINT_LIGHT,{12,0,50},6),"half of a longer range reaches in");
    check(hidden_from_left(2,raw,SPOT_LIGHT,{0,0,50},8) && !hidden_from_left(2,raw,SPOT_LIGHT,{12,0,50},60),"a spot light counts only from where it stands");
    check(!hidden_from_left(2,raw,2,{0,0,50},8),"sun-type lights are never skipped");

    using Cull=NativeOrdinaryLightCull;
    check(Cull::parse("shared\r")==true && Cull::parse("native")==false && !Cull::parse("") && !Cull::parse("on"),"control values");
    check(!Cull::answer(8,1,[]{return 4;}),"outside a job the engine's result stands");

    {   // Hidden lights take turns; each is tested once in every eight frames.
        Recheck recheck;std::array<int,16> tests{};
        for(int frame=0;frame<16;++frame){recheck.next();int now{};
            for(uint32_t i=0;i<16;++i)if(recheck.test(100+i*8,i)){++tests[i];++now;check(recheck.result(100+i*8,0)==0,"a hidden result stays hidden");}
            check(now==2,"the tests are spread over the frames");}
        for(const auto n:tests)check(n==2,"every light gets its turn");
    }
    {   // The right eye does see it: results arrive three frames after a test, and the light must not blink.
        Recheck recheck;std::array<bool,80> tested{};int first=-1,off=-1;
        for(int frame=0;frame<80;++frame){recheck.next();tested[size_t(frame)]=recheck.test(800,5);
            const int32_t native=frame>=3 && tested[size_t(frame-3)]?(frame<40?7:0):-1;
            const auto shown=recheck.result(800,native)>=Recheck::VISIBLE;
            if(shown && first<0)first=frame;
            if(first>=0 && frame<40)check(shown && (frame==first || tested[size_t(frame)]),"once found it stays lit, and is tested every frame from the next one");
            if(frame>=40 && !shown && off<0)off=frame;
            if(off>=0)check(!shown,"and stays off once hidden");}
        check(first>=3 && first<=11,"found within eight frames of tests");check(off==40,"a hidden result ends it at once");
        int late{};for(int frame=72;frame<80;++frame)late+=tested[size_t(frame)];check(late==1,"then it goes back to taking turns");
    }
}
