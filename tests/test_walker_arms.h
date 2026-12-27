#pragma once
// The Dreadnought's arms through the real driver: loyalist rig, bind pose, one publication buffer.
#include "VrWalkerArms.h"
#include <nlohmann/json.hpp>
#include <fstream>
inline void walker_arms(const char* walker_file,const char* marine_file) {
    const auto rig=[](const char* file) {
        std::ifstream in{file};nlohmann::json j;in>>j;auto layout=std::make_shared<EngineArmProbe::RigLayout>();
        j.at("names").get_to(layout->names);j.at("parents").get_to(layout->parents);j.at("locals").get_to(layout->bind_locals);return layout;
    };
    const auto marine=rig(marine_file);
    require(!vr_walker::arms(marine->names,marine->parents),"a marine is never taken for a Dreadnought");
    const auto layout=rig(walker_file);
    const auto arms=vr_walker::arms(layout->names,layout->parents);require(arms.has_value(),"the loyalist's arms are found");
    {auto names=layout->names;names[arms->muzzle]="gone";require(!vr_walker::arms(names,layout->parents),"half a pair of arms is not driven");}
    const auto at=[&](const char* name){return size_t(std::find(layout->names.begin(),layout->names.end(),name)-layout->names.begin());};
    std::vector<vr_arm::Matrix> buffer=layout->bind_locals,native,world;const auto original=buffer;
    // Turned and moved, so world and body axes cannot be confused.
    auto root=vr_camera::IDENTITY;root[0]=0;root[2]=-1;root[8]=1;root[10]=0;vr_arm::position(root,{10,2,-5});
    require(vr_arm::hierarchy(buffer,layout->parents,root,native),"native walker hierarchy");
    const auto now=EngineArmDriver::Clock::now();EngineArmProbe::Pose pose;
    pose.owner.actor=123;pose.owner.instance=456;pose.layout=layout;pose.world=root;pose.world_valid=true;pose.received=now;pose.buffer=reinterpret_cast<uintptr_t>(buffer.data());
    for(size_t i=0;i<buffer.size();++i)pose.bones.push_back({static_cast<uint32_t>(i),static_cast<int16_t>(i),buffer[i]});
    EngineArmDriver driver;EngineArmDriver::Api api;api.current=[](const auto&,auto){return true;};api.enter=[](auto){};api.leave=[](auto){};
    api.write=[](auto address,const auto& value){std::memcpy(reinterpret_cast<void*>(address),value.data(),sizeof(value));return true;};
    driver.configure(api);driver.enable(true);driver.enable_upright(true);driver.follow_weapon(true);driver.allow(true,5);
    VrWeaponAim::Pose shot;driver.set_weapon_observer([&](const auto& p){shot=p;});
    const auto body=[&](vr_arm::Vector p){return vr_arm::add(vr_arm::rotate(p,root),vr_arm::position(root));};
    // A right wrist whose marine gun would point along `direction` (body axes).
    const auto aimed=[&](vr_arm::Vector direction){auto m=vr_arm::turn(vr_walker::GUN_IN_HAND,vr_arm::rotate(direction,root));vr_arm::position(m,body({-.7f,3.6f,2.5f}));return m;};
    EngineArmDriver::Targets targets;targets.actor=123;targets.epoch=5;targets.reference=1;targets.captured=now;targets.units_per_metre=1.7255f;
    auto fist=vr_arm::turn({1,0,0},vr_arm::rotate({.2f,.3f,.9f},root));vr_arm::position(fist,body({.7f,3.6f,2.5f}));
    const auto run=[&](vr_arm::Vector direction) {
        buffer=original;shot={};targets.wrists={fist,aimed(direction)};driver.targets(targets);driver.apply(pose,now);
        require(vr_arm::hierarchy(buffer,layout->parents,root,world),"driven walker stays rigid");
        const auto barrel=vr_arm::sub(vr_arm::position(world[arms->muzzle]),vr_arm::position(world[arms->gun]));
        return vr_arm::scale(barrel,1/vr_arm::length(barrel));
    };
    const auto matches=[](vr_arm::Vector a,vr_arm::Vector b,float tolerance=1e-3f){return vr_arm::length(vr_arm::sub(a,b))<tolerance;};
    const auto unit=[](vr_arm::Vector v){return vr_arm::scale(v,1/vr_arm::length(v));};
    {
        using namespace std::chrono_literals;
        vr_weapon::Settings grip;grip.values={0,0,0,-90,-45,90};
        const auto direction=vr_walker::gun_direction(grip.matrix());
        require(matches(direction,{.058f,-.694f,-.718f},.002f),"neutral Index pose matches measured bolter ray");
        vr_weapon::Settings trim;trim.values[3]=20;
        require(vr_arm::length(vr_arm::sub(direction,vr_walker::gun_direction(grip.matrix(),trim.matrix())))>.30f,"weapon calibration turns the cannon");
        vr_walker::Strike strike;
        strike.offset(true,false,now);
        require(strike.offset(false,false,now+190ms)[2]>.6f,"fist follows through after input ends");
        strike.offset(false,true,now+1s);
        require(strike.offset(false,true,now+1400ms)[1]>.3f,"brace for stomp");
        require(vr_arm::length(strike.offset(false,true,now+2s))==0,"held stomp has no repeated cue");
    }
    const vr_arm::Vector up_left=unit({.4f,.3f,.8f});
    const auto barrel=run(up_left);
    require(driver.snapshot().hands==2,"both arms are driven");
    require(driver.walker_rig(123)==true && !driver.walker_rig(7).has_value(),"unknown actor is not a confirmed Marine");
    require(driver.walker(123) && !driver.walker(7) && !driver.walker(0),"the driver knows which actor is the Dreadnought");
    require(matches(barrel,vr_arm::rotate(up_left,root)),"the barrel points where the hand aims");
    require(matches(vr_arm::position(world[arms->gun]),vr_arm::position(native[arms->gun]),1e-4f),"the gun turns about its own joint");
    require(matches(vr_arm::position(world[at("L_hand")]),vr_arm::add(vr_arm::position(fist),vr_arm::rotate({1,-.6f,0},root))),"the fist follows the hand, carried wide and low of the view");
    require(matches(vr_arm::rotate({1,0,0},world[at("L_hand")]),vr_arm::rotate({1,0,0},fist)),"the fist turns with the hand");
    for(const char* name:{"BACKup","ARM1R","L_turret_base","LEG1L","L_finger2_1"})require(buffer[at(name)]==original[at(name)],"everything else keeps its animation");
    require(shot.actor==123 && shot.hand==1 && matches(vr_arm::rotate({0,0,1},shot.world),barrel) && matches(vr_arm::position(shot.world),vr_arm::position(world[arms->gun])),"shots leave along the barrel");
    require(vr_arm::rotate({0,1,0},shot.world)[1]>.5f,"the shot's frame is upright");
    // Behind the walker the barrel stops at the cone, on the side the hand points to.
    const auto back=run(unit({-.6f,0,-.8f}));const float limit=vr_walker::GUN_CONE_DEGREES*.01745329252f;
    require(matches(back,vr_arm::rotate({-std::sin(limit),0,std::cos(limit)},root)),"the barrel never swings back through the hull");
    // The game twists the torso to its own camera's side: the chest stays ahead, and the aim is unchanged.
    const auto chest_yaw=[&]{const auto f=vr_arm::rotate(vr_arm::rotate(vr_arm::rotate({0,0,1},root),vr_camera::inverse(native[at("BACKup")])),world[at("BACKup")]);
        return std::atan2(vr_arm::dot(f,vr_arm::rotate({1,0,0},root)),vr_arm::dot(f,vr_arm::rotate({0,0,1},root)))/.01745329252f;};
    const auto twisted=[&](float degrees) {
        const float a=degrees*.01745329252f;const size_t waist=at("BACKdown");
        auto m=vr_camera::multiply(native[waist],vr_arm::turn(vr_arm::rotate({0,0,1},root),vr_arm::rotate({std::sin(a),0,std::cos(a)},root)));
        vr_arm::position(m,vr_arm::position(native[waist]));
        buffer=original;buffer[waist]=vr_camera::multiply(m,vr_camera::inverse(native[layout->parents[waist]]));
        const auto shown=buffer;for(size_t i=0;i<buffer.size();++i)pose.bones[i].local=buffer[i];
        targets.wrists={fist,aimed(up_left)};driver.targets(targets);driver.apply(pose,now);
        require(vr_arm::hierarchy(buffer,layout->parents,root,world),"held walker stays rigid");
        const auto gun=vr_arm::sub(vr_arm::position(world[arms->muzzle]),vr_arm::position(world[arms->gun]));
        require(matches(vr_arm::scale(gun,1/vr_arm::length(gun)),vr_arm::rotate(up_left,root)),"a twisted torso does not move the aim");
        return buffer[waist]==shown[waist];
    };
    for(const float side:{63.f,-63.f}) {
        require(!twisted(side) && std::abs(chest_yaw()-std::copysign(vr_walker::TORSO_TWIST_DEGREES,side))<.1f,"the torso stops at its limit, on the side it turned to");
        require(matches(vr_arm::position(world[at("BACKdown")]),vr_arm::position(native[at("BACKdown")]),1e-4f),"the torso turns about its waist");
    }
    require(twisted(8) && std::abs(chest_yaw()-8)<.1f,"the walk's own sway is left alone");
    // The stomp throws the torso forward and down over its front foot, into the player's eyes: it stays upright, back and up.
    const auto lunged=[&](float degrees,float ahead,float drop) {
        const float a=degrees*.01745329252f;const size_t waist=at("BACKdown");
        auto m=vr_camera::multiply(native[waist],vr_arm::turn(vr_arm::rotate({0,1,0},root),vr_arm::rotate({0,std::cos(a),std::sin(a)},root)));
        vr_arm::position(m,vr_arm::add(vr_arm::position(native[waist]),vr_arm::rotate({0,-drop,ahead},root)));
        buffer=original;buffer[waist]=vr_camera::multiply(m,vr_camera::inverse(native[layout->parents[waist]]));
        const auto shown=buffer;for(size_t i=0;i<buffer.size();++i)pose.bones[i].local=buffer[i];
        targets.wrists={fist,aimed(up_left)};driver.targets(targets);driver.apply(pose,now);
        require(vr_arm::hierarchy(buffer,layout->parents,root,world),"a lunging walker stays rigid");
        return buffer[waist]==shown[waist];
    };
    const auto chest_lean=[&]{const auto u=vr_arm::rotate(vr_arm::rotate(vr_arm::rotate({0,1,0},root),vr_camera::inverse(native[at("BACKup")])),world[at("BACKup")]);
        return std::acos(std::clamp(vr_arm::dot(u,vr_arm::rotate({0,1,0},root)),-1.f,1.f))/.01745329252f;};
    const auto chest_moved=[&](vr_arm::Vector axis){return vr_arm::dot(vr_arm::sub(vr_arm::position(world[at("BACKup")]),vr_arm::position(native[at("BACKup")])),vr_arm::rotate(axis,root));};
    require(!lunged(50,1.5f,1.3f) && std::abs(chest_lean()-vr_walker::TORSO_LEAN_DEGREES)<.1f,"the torso leans no further than its limit");
    require(std::abs(chest_moved({0,0,1})-vr_walker::TORSO_AHEAD)<1e-3f,"the chest comes no further forward than its limit");
    require(std::abs(chest_moved({0,-1,0})-vr_walker::TORSO_DROP)<1e-3f,"the chest drops no further than its limit");
    require(!lunged(0,1.5f,0) && std::abs(chest_moved({0,0,1})-vr_walker::TORSO_AHEAD)<1e-3f,"an upright lunge is held back too");
    require(!lunged(0,0,1.3f) && std::abs(chest_moved({0,-1,0})-vr_walker::TORSO_DROP)<1e-3f,"a straight drop is held up too");
    require(lunged(3,0,.25f),"the walk's own bob and lean are left alone");
    for(size_t i=0;i<buffer.size();++i)pose.bones[i].local=original[i];
    // One hand lost: only its own arm goes back to the animation.
    buffer=original;shot={};targets.wrists={fist,std::nullopt};driver.targets(targets);driver.apply(pose,now);
    require(buffer[arms->gun]==original[arms->gun] && buffer[at("ARM1L")]!=original[at("ARM1L")] && !shot.actor,"a lost right hand releases the gun alone");
    // A class switch can reuse the actor address. A cold Continue begins with an unseen actor.
    auto publish=[&](EngineArmDriver& active,const auto& skeleton,uintptr_t actor) {
        auto bones=skeleton->bind_locals;
        auto frame=pose;frame.owner.actor=actor;frame.layout=skeleton;frame.bones.clear();
        frame.buffer=reinterpret_cast<uintptr_t>(bones.data());
        for(size_t i=0;i<bones.size();++i)frame.bones.push_back({static_cast<uint32_t>(i),static_cast<int16_t>(i),bones[i]});
        targets.actor=actor;active.targets(targets);active.apply(frame,now);
        return active.walker_rig(actor);
    };
    require(publish(driver,marine,123)==false,"a Marine at the same address drops walker controls");
    require(publish(driver,layout,789)==true && !driver.walker_rig(123).has_value(),"new walker replaces the Marine");
    EngineArmDriver cold;cold.configure(api);cold.enable(true);cold.allow(true,5);
    require(publish(cold,marine,789)==false,"cold Continue identifies a Marine even with the walker box ticked");
}
