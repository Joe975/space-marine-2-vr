// OptInControl.h: an opt-in control is enabled only by its own variable, never by the shading.txt
// fallback that every launch sets up.
#include "OptInControl.h"
#include <iostream>
#include <stdexcept>

namespace {
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
constexpr const wchar_t* kVar=L"SM2VR_TEST_OPT_IN_CONTROL";
}

int main()
{
    try{
        // Every dev and player launch sets this; it must not enable anything on its own.
        SetEnvironmentVariableW(L"SM2VR_ORDINARY_SHADING_CONTROL",L"C:\\dump\\shading.txt");
        SetEnvironmentVariableW(kVar,nullptr);
        require(opt_in_control::path(kVar).empty(),"unset variable stays off despite shading.txt");
        SetEnvironmentVariableW(kVar,L"");
        require(opt_in_control::path(kVar).empty(),"empty variable stays off");
        SetEnvironmentVariableW(kVar,L"video_quality.txt");
        require(opt_in_control::path(kVar).empty(),"relative path stays off");
        SetEnvironmentVariableW(kVar,L"C:\\dump\\video_quality.txt");
        require(opt_in_control::path(kVar)==std::filesystem::path{L"C:\\dump\\video_quality.txt"},"absolute path enables, exactly");
    }catch(const std::exception& e){std::cerr<<"FAIL: "<<e.what()<<"\n";return 1;}
    std::cout<<"opt_in_control: ok\n";
    return 0;
}
