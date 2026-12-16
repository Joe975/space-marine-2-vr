#pragma once
#include "VrArmPose.h"
#include <functional>

// The deliberately small photo-mode experiment. No IK, no pose editor or gameplay changes.
namespace vr_frozen_knee {
using Matrix=vr_arm::Matrix;
struct Edit {size_t index{};Matrix before{},after{};};
inline std::optional<Edit> select(std::span<const Matrix> locals,std::span<const int32_t> parents,
    std::span<const std::string> names,std::span<const int16_t> mapping,float degrees=35) {
    if(locals.size()!=names.size()||parents.size()!=names.size()||mapping.size()!=names.size() ||
       !std::isfinite(degrees)||std::abs(degrees)>60||std::abs(degrees)<1)return {};
    std::array<size_t,4> chain{};
    const std::array<const char*,4> wanted{"LEG1L","LEG2L","FOOT1L","FOOT2L"};
    for(size_t j=0;j<chain.size();++j) {
        auto found=std::find(names.begin(),names.end(),wanted[j]);
        if(found==names.end()||std::count(names.begin(),names.end(),wanted[j])!=1)return {};
        chain[j]=size_t(found-names.begin());
        if(mapping[chain[j]]<0||mapping[chain[j]]>=4096||std::count(mapping.begin(),mapping.end(),mapping[chain[j]])!=1 ||
           !vr_camera::rigid(locals[chain[j]]) || (j && parents[chain[j]]!=int32_t(chain[j-1])))return {};
    }
    Edit edit{chain[1],locals[chain[1]],locals[chain[1]]};
    const float radians=degrees*3.14159265358979323846f/180.f,c=std::cos(radians),s=std::sin(radians);
    const Matrix rotation{c,s,0,0,-s,c,0,0,0,0,1,0,0,0,0,1};
    edit.after=vr_camera::multiply(rotation,edit.before);
    vr_arm::position(edit.after,vr_arm::position(edit.before));
    return vr_camera::rigid(edit.after)?std::optional{edit}:std::nullopt;
}
// Caller holds the native instance lock. The exact expected local prevents restoring over
// an animation publication or another edit. Evaluation failure must also rebuild rollback.
struct Transaction {bool committed{},rolled_back{},poisoned{};};
inline Transaction commit(const Matrix& expected,const Matrix& desired,
    const std::function<bool()>& current,const std::function<bool(Matrix&)>& read,
    const std::function<bool(const Matrix&)>& write,const std::function<bool()>& evaluate) {
    Transaction result;Matrix actual{};
    if(!current||!read||!write||!evaluate||!vr_camera::rigid(desired)||!current()||!read(actual)||actual!=expected)return result;
    if(write(desired)&&evaluate()){result.committed=true;return result;}
    result.rolled_back=write(expected)&&evaluate();result.poisoned=!result.rolled_back;return result;
}
enum class Action {wait,rotate,restore,done};
inline Action action(double frozen_seconds,bool changed,bool restored) {
    if(restored)return Action::done;
    if(changed)return frozen_seconds>=10?Action::restore:Action::wait;
    return frozen_seconds>=4?Action::rotate:Action::wait;
}
}
