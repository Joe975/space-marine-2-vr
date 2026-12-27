#pragma once
#include "VrArmPose.h"
#include <chrono>

// The loyalist Dreadnought's arms (docs/DREADNOUGHT.md). The left ends in a fist and follows the
// player's hand like a marine's arm. The right is the gun itself: its forearm (ARM2R) hangs from the
// shoulder and only turns, so the barrel points where a marine's gun would in the same hand.
namespace vr_walker {
struct Arms { vr_arm::Chain fist; size_t gun{},muzzle{}; std::vector<vr_arm::Companion> cuffs; size_t waist{},chest{}; };
// The barrel stops this far from the walker's own forward, so it never swings back through the hull.
inline constexpr float GUN_CONE_DEGREES=80;
// The game twists the torso toward its own camera to aim, up to about 60 degrees. The player's eyes stay ahead of the
// hull, so the chest swings across their view. This much is left: the walk sways it about 8.
inline constexpr float TORSO_TWIST_DEGREES=10;
// The stomp throws the torso forward and 1.25 game units down over its front foot for 0.6 s, but the eyes stay at standing
// height, so the shoulder armour falls through the view. The torso keeps this much lean, and its chest comes this far (game
// units) ahead of and below its rest place. Standing and walking bob it about .3.
inline constexpr float TORSO_LEAN_DEGREES=4,TORSO_AHEAD=.1f,TORSO_DROP=.3f;
// Game units in the walker's own axes (left, up, forward). The fist and its guard are over two units across and
// the eyes stand ahead of the shoulders: on the player's hand itself it covers the left half of their view.
inline constexpr vr_arm::Vector FIST_CARRY{1.0f,-.6f,0};
// Seated bolter, rather than the hangar's GUN_R. In the scripted neutral
// controller pose, transform the published Gun_pose axes back through HANDR.
inline constexpr vr_arm::Vector GUN_IN_HAND{-.9982f,.017f,-.058f};
inline constexpr vr_arm::Vector GUN_RIGHT{-.0559f,.0912f,.994f};

// A command cue, not hit confirmation. Ease the gauntlet forward for the
// punch, or lift it to brace during the stomp. Never repeat on a held button.
struct Strike {
    using Time=std::chrono::steady_clock::time_point;
    Time start{};
    bool down{},stomp{},active{};
    vr_arm::Vector offset(bool punch,bool heavy,Time now) {
        if((punch || heavy) && !down) {start=now;stomp=heavy;active=true;}
        down=punch || heavy;
        const float t=std::chrono::duration<float>(now-start).count()/(stomp?.85f:.38f);
        if(!active || t<0 || t>=1) {active=false;return {};}
        const float wave=std::sin(t*3.14159265f);
        return vr_arm::scale(stomp?vr_arm::Vector{.12f,.34f,-.18f}:vr_arm::Vector{-.25f,.20f,.68f},wave*wave);
    }
};
// No marine rig has leg clavicles or L_hand; anything incomplete is not driven.
inline std::optional<Arms> arms(std::span<const std::string> names,std::span<const int32_t> parents) {
    if(names.size()!=parents.size()) return {};
    const auto find=[&](const char* name)->std::optional<size_t> {
        const auto i=std::find(names.begin(),names.end(),name);
        if(i==names.end() || std::find(i+1,names.end(),name)!=names.end()) return {};
        return static_cast<size_t>(i-names.begin());
    };
    if(!find("CLAVICLE_leg_L")) return {};
    const auto shoulder=find("ARM1L"),elbow=find("ARM2L"),fist=find("L_hand"),mount=find("ARM1R"),gun=find("ARM2R"),muzzle=find("R_hand"),waist=find("BACKdown"),chest=find("BACKup");
    const auto child=[&](std::optional<size_t> bone,std::optional<size_t> parent){return bone && parent && parents[*bone]==static_cast<int32_t>(*parent);};
    if(!child(elbow,shoulder) || !child(fist,elbow) || !child(gun,mount) || !child(muzzle,gun) || !waist || !chest) return {};
    Arms out{{*shoulder,*elbow,*fist},*gun,*muzzle,{},*waist,*chest};
    // Hung from the forearm beside the fist: the cuff stays at the wrist, the storm bolter's muzzle with the fist.
    if(const auto cuff=find("handL");child(cuff,elbow)) out.cuffs.push_back({.bone=*cuff,.follow=*fist,.endpoint_only=true});
    if(const auto tip=find("machinegun_small_tip");child(tip,elbow)) out.cuffs.push_back({.bone=*tip,.follow=*fist});
    return out;
}
// Keep the chest out of the player's view: stand it up to within TORSO_LEAN_DEGREES, turn it to within TORSO_TWIST_DEGREES of
// where the body faces, and bring it back to TORSO_AHEAD and up to TORSO_DROP. Only the waist changes; nothing when it is
// inside all four.
inline std::optional<std::vector<vr_arm::Matrix>> hold_torso(std::span<const vr_arm::Matrix> locals,std::span<const vr_arm::Matrix> bind,
    std::span<const int32_t> parents,const vr_arm::Matrix& root,const Arms& arms) {
    using namespace vr_arm;
    std::vector<Matrix> world,rest;
    if(!hierarchy(locals,parents,root,world) || !hierarchy(bind,parents,root,rest) || arms.waist>=world.size() || arms.chest>=world.size()) return {};
    const auto left=rotate({1,0,0},root),up=rotate({0,1,0},root),forward=rotate({0,0,1},root);
    // Where a body axis of the chest points now.
    const auto chest=[&](Vector axis){return rotate(rotate(axis,vr_camera::inverse(rest[arms.chest])),world[arms.chest]);};
    auto held=world[arms.waist];bool changed=false;auto facing=chest(forward);const auto top=chest(up);
    if(!finite(facing) || !finite(top)) return {};
    const auto spin=[&](const Matrix& by){held=vr_camera::multiply(held,by);position(held,position(world[arms.waist]));changed=true;};
    if(const float limit=TORSO_LEAN_DEGREES*.01745329252f,along=dot(top,up);along<std::cos(limit)) {
        const auto side=sub(top,scale(up,along));
        if(length(side)<1e-3f) return {};
        const auto by=turn(top,add(scale(up,std::cos(limit)),scale(side,std::sin(limit)/length(side))));
        spin(by);facing=rotate(facing,by);
    }
    const float yaw=std::atan2(dot(facing,left),dot(facing,forward)),limit=TORSO_TWIST_DEGREES*.01745329252f;
    if(std::abs(yaw)>limit) {
        const auto level=[&](float angle){return add(scale(left,std::sin(angle)),scale(forward,std::cos(angle)));};
        spin(turn(level(yaw),level(std::copysign(limit,yaw))));
    }
    const auto moved=vr_camera::multiply(vr_camera::multiply(world[arms.chest],vr_camera::inverse(world[arms.waist])),held);
    const auto off=sub(position(moved),position(rest[arms.chest]));
    if(const float ahead=dot(off,forward);ahead>TORSO_AHEAD) {
        position(held,add(position(held),scale(forward,TORSO_AHEAD-ahead)));changed=true;
    }
    if(const float drop=-dot(off,up);drop>TORSO_DROP) {
        position(held,add(position(held),scale(up,drop-TORSO_DROP)));changed=true;
    }
    if(!changed) return {};
    std::vector<Matrix> out(locals.begin(),locals.end());
    out[arms.waist]=vr_camera::multiply(held,vr_camera::inverse(parents[arms.waist]<0?root:world[parents[arms.waist]]));
    if(!vr_camera::rigid(out[arms.waist])) return {};
    return out;
}
// The fist follows the tracked hand, carried FIST_CARRY from it.
inline std::optional<vr_arm::Result> reach(std::span<const vr_arm::Matrix> locals,std::span<const int32_t> parents,
    const vr_arm::Matrix& root,const Arms& arms,vr_arm::Matrix hand,vr_arm::Vector pole,vr_arm::Vector cue={}) {
    vr_arm::position(hand,vr_arm::add(vr_arm::position(hand),vr_arm::rotate(vr_arm::add(FIST_CARRY,cue),root)));
    return vr_arm::solve(locals,parents,root,arms.fist,hand,pole,arms.cuffs,true);
}
struct Gun { std::vector<vr_arm::Matrix> locals; vr_arm::Matrix aim{vr_camera::IDENTITY}; bool limited{}; };
// Turn the gun's forearm about its own joint until the barrel points along `wanted` (world), within the
// cone. `aim` is the shot's pose: at the joint, z along the barrel.
inline std::optional<Gun> aim_gun(std::span<const vr_arm::Matrix> locals,std::span<const int32_t> parents,
    const vr_arm::Matrix& root,const Arms& arms,vr_arm::Vector wanted) {
    using namespace vr_arm;
    std::vector<Matrix> world;
    if(!hierarchy(locals,parents,root,world) || arms.gun>=world.size() || arms.muzzle>=world.size() || !finite(wanted) || length(wanted)<.5f) return {};
    wanted=scale(wanted,1/length(wanted));
    const auto joint=position(world[arms.gun]),barrel=sub(position(world[arms.muzzle]),joint);
    if(length(barrel)<1e-3f) return {};
    Gun out;out.locals.assign(locals.begin(),locals.end());
    const auto forward=rotate({0,0,1},root);const float limit=GUN_CONE_DEGREES*.01745329252f;
    if(const float along=dot(wanted,forward);along<std::cos(limit)) {
        auto side=sub(wanted,scale(forward,along));
        side=length(side)>1e-3f?scale(side,1/length(side)):rotate({0,1,0},root); // Straight back: up is as good as any.
        wanted=add(scale(forward,std::cos(limit)),scale(side,std::sin(limit)));out.limited=true;
    }
    auto turned=vr_camera::multiply(world[arms.gun],turn(barrel,wanted));position(turned,joint);
    out.locals[arms.gun]=vr_camera::multiply(turned,vr_camera::inverse(parents[arms.gun]<0?root:world[parents[arms.gun]]));
    auto side=cross(rotate({0,1,0},root),wanted);
    side=length(side)>1e-3f?scale(side,1/length(side)):orthogonal(wanted);
    const auto up=cross(wanted,side);
    for(int i=0;i<3;++i) {out.aim[i]=side[i];out.aim[4+i]=up[i];out.aim[8+i]=wanted[i];}
    position(out.aim,joint);
    if(!vr_camera::rigid(out.locals[arms.gun]) || !vr_camera::rigid(out.aim)) return {};
    return out;
}
// Where the tracked right wrist would point a marine's gun.
inline vr_arm::Vector gun_direction(const vr_arm::Matrix& wrist,const vr_arm::Matrix& trim=vr_camera::IDENTITY) {
    const auto up=vr_arm::cross(GUN_IN_HAND,GUN_RIGHT);
    auto fit=vr_camera::IDENTITY;
    for(int i=0;i<3;++i){fit[i]=GUN_RIGHT[i];fit[i+4]=up[i];fit[i+8]=GUN_IN_HAND[i];}
    return vr_arm::rotate(vr_arm::rotate({trim[8],trim[9],trim[10]},fit),wrist);
}
} // namespace vr_walker
