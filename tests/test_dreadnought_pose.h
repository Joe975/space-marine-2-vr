#pragma once
// Dreadnoughts in the pose editor. The fixture is the loyalist's rig with its real bind pose; the
// other two cases rename its bones to what the Helbrute's rig calls them.
struct WalkerRig {std::vector<std::string> names;std::vector<int32_t> parents;std::vector<int16_t> mapping;std::vector<Matrix> locals;
    size_t at(std::string_view name)const{const auto i=std::find(names.begin(),names.end(),name);require(i!=names.end(),"walker fixture has the bone");return size_t(i-names.begin());}
    std::optional<Model> make(std::string* refusal=nullptr)const{return Model::make(names,parents,mapping,locals,vr_camera::IDENTITY,refusal);}
};
inline std::vector<std::string> node_names(const Model& model){std::vector<std::string> out;for(const auto& h:model.handles)out.push_back(model.names[h.bone]);std::ranges::sort(out);return out;}
inline void walker_gestures(const Model& model,const std::vector<Matrix>& locals){
    anchored_gestures(model,locals);bone_length_gestures(model,locals);face_offset_gestures(model,locals);}
inline void dreadnought_pose(const char* file){
    WalkerRig rig;{std::ifstream in{file};nlohmann::json j;in>>j;j.at("names").get_to(rig.names);j.at("parents").get_to(rig.parents);j.at("mapping").get_to(rig.mapping);j.at("locals").get_to(rig.locals);}
    std::string refusal;const auto made=rig.make(&refusal);
    if(!made)throw std::runtime_error{"loyalist Dreadnought refused: "+refusal};
    const auto& model=*made;
    std::vector<std::string> expected{"CENTRE","BACKdown","BACKup","ARM1L","ARM2L","L_hand","ARM1R","ARM2R","machinegun_big","L_turret_base","R_turret_base","add_up1_C",
        "LEG1L","LEG2L","FOOT1L_base","FOOT2L_front","FOOT2L_left_side","FOOT2L_right_side","LEG1R","LEG2R","FOOT1R_base","FOOT2R_front","FOOT2R_left_side","FOOT2R_right_side",
        "L_finger1_1","L_finger1_2","L_finger2_1","L_finger2_2","L_finger2_3","L_finger3_1","L_finger3_2","L_finger3_3","L_finger4_1","L_finger4_2","L_finger4_3"};
    std::ranges::sort(expected);require(node_names(model)==expected,"every moving part of the loyalist gets one node, and helper bones with no mesh (neck, head, R_hand) get none");
    require(model.wrists[0]==rig.at("L_hand")&&model.wrists[1]==rig.at("ARM2R"),"the fist and the gun's forearm are the wrists");
    walker_gestures(model,rig.locals);
    std::vector<Matrix> world;require(vr_arm::hierarchy(rig.locals,rig.parents,model.root,world),"walker evaluates");
    require(attachment_locator("L_hand")&&attachment_locator("HUMMER_ADD"),"a melee weapon in the fist follows it");
    // One hand alone, at the joint: the fist is longer than the distance that reveals a marine's fingers.
    for(const auto& handle:model.handles)if(handle.finger)for(const float units:{.9f,1.45f}){
        Editor editor;require(editor.begin(model,rig.locals),"finger editor begins");Input in;in.active=true;in.units=units;
        in.hands[1]=vr_camera::IDENTITY;vr_arm::position(*in.hands[1],vr_arm::position(world[handle.bone]));
        editor.input(in);in.triggers[1]=1;editor.input(in);require(editor.selected()==handle.bone,"a finger is grabbed by the hand that reaches for it");
        // Far from the fist, fingers stay hidden.
        Editor far;far.begin(model,rig.locals);in.triggers[1]=0;vr_arm::position(*in.hands[1],vr_arm::position(world[rig.at("LEG2R")]));far.input(in);
        require(std::ranges::count_if(far.markers(rig.locals),[&](const Marker& m){return m.radius==.007f*units;})==0,"fingers stay hidden away from the fist");
    }
    // About the machine's own left-right axis, so a leg swings forward.
    auto turn=vr_camera::IDENTITY;turn[5]=turn[10]=std::cos(.4f);turn[6]=std::sin(.4f);turn[9]=-std::sin(.4f);
    {
        const auto swung=move(model,rig.locals,rig.at("LEG1L"),turn,true);require(bool(swung),"hip turns");
        std::vector<Matrix> after;vr_arm::hierarchy(*swung,rig.parents,model.root,after);
        require(vr_arm::length(vr_arm::sub(vr_arm::position(after[rig.at("FOOT2L_front")]),vr_arm::position(world[rig.at("FOOT2L_front")])))>.5f,"the foot follows the hip");
        require(after[rig.at("FOOT2R_front")]==world[rig.at("FOOT2R_front")],"the other leg stays put");
    }
    {   // Aiming the forearm swings the barrels and an equipped gun; turning the barrels leaves the arm.
        auto armed=model;const auto gun=rig.at("machinegun_big_tip"),wrist=*model.wrists[1],barrels=rig.at("machinegun_big");
        require(attachment_locator("machinegun_big_tip")&&armed.attach_weapon(gun),"the gun attaches at its locator");
        const auto span=vr_arm::length(vr_arm::sub(vr_arm::position(world[barrels]),vr_arm::position(world[wrist])));require(span>2&&span<4,"the barrels sit well ahead of the forearm joint");
        const auto spun=move(armed,rig.locals,barrels,turn,true);require(spun&&(*spun)[wrist]==rig.locals[wrist]&&(*spun)[gun]==rig.locals[gun],"the barrels turn alone");
        const auto fit=vr_camera::multiply(world[gun],vr_camera::inverse(world[wrist]));
        for(const char* name:{"CENTRE","ARM1R","ARM2R"}){
            const auto bone=rig.at(name);const auto changed=move(armed,rig.locals,bone,turn,bone!=model.centre);require(bool(changed),"armed walker edit accepted");
            std::vector<Matrix> after;vr_arm::hierarchy(*changed,rig.parents,model.root,after);
            require(error(after[gun],vr_camera::multiply(fit,after[wrist]))<.0002f,"the gun keeps its place on the arm");}
    }
    {   // Feet the engine drives lose their nodes; a driven thigh still refuses entry.
        int32_t slots{};for(auto s:rig.mapping)slots=std::max<int32_t>(slots,s+1);
        std::vector<Matrix> buffer(size_t(slots),vr_camera::IDENTITY);
        const auto drive=[&](size_t bone){auto local=rig.locals;local[bone][12]+=.04f;std::vector<Matrix> w;vr_arm::hierarchy(local,rig.parents,model.root,w);
            for(size_t i=0;i<w.size();++i)if(rig.mapping[i]>=0)buffer[size_t(rig.mapping[i])]=w[i];};
        const auto read=[&](uint32_t slot,Matrix& value){if(slot>=buffer.size())return false;value=buffer[slot];return true;};
        drive(rig.at("FOOT1L_base"));const auto foot=native_driven(model,rig.locals,slots,read);
        require(foot.refusal.empty()&&foot.count==1,"an engine-planted foot doesn't refuse the Dreadnought");
        require(without_native_driven(model,foot.driven).handles.size()==model.handles.size()-4,"only that foot and its three toes lose their nodes");
        drive(rig.at("LEG1L"));require(native_driven(model,rig.locals,slots,read).refusal=="native_driven_body:LEG1L","a driven thigh still refuses entry");
    }
    for(const char* name:{"ARM2R","LEG2L","BACKup"}){auto broken=rig;broken.mapping[rig.at(name)]=-1;
        require(!broken.make(&refusal)&&refusal=="required_node:"+std::string{name},"a missing limb names itself");}
    // The Helbrute's rig: its own bone names, and which of them each mesh maps.
    auto other=rig;const auto rename=[&](const char* from,const char* to){other.names[rig.at(from)]=to;};
    for(const auto& [from,to]:std::initializer_list<std::pair<const char*,const char*>>{{"CLAVICLE_leg_L","CLAVICLE_legs_L"},{"CLAVICLE_leg_R","CLAVICLE_legs_R"},
        {"L_hand","HUMMER_ADD"},{"R_hand","HANDR"},{"machinegun_small","HAMMER"},{"CHEST","Plate"},{"L_turret_base","Pilot_head"},{"R_turret_base","Flesh_1"},{"add_up1_C","Vein_1_1"},{"machinegun_big","ARM_jaw_1"},
        {"FOOT1L_base","FOOT1L_front_side"},{"FOOT1R_base","FOOT1R_front_side"},{"FOOT2L_front","FOOT2L_front_side"},{"FOOT2R_front","FOOT2R_front_side"}})rename(from,to);
    for(int d=1;d<=4;++d)for(int j=1;j<=(d==1?2:3);++j){const auto name="L_finger"+std::to_string(d)+"_"+std::to_string(j);other.names[rig.at(name)]="tentacle_"+name;}
    const auto helbrute=other.make(&refusal);if(!helbrute)throw std::runtime_error{"Helbrute refused: "+refusal};
    const auto shown=node_names(*helbrute);for(const char* name:{"NECK","Pilot_head","HUMMER_ADD","ARM_jaw_1","FOOT1L_front_side","FOOT2R_front_side"})
        require(std::ranges::binary_search(shown,std::string{name}),"the Helbrute's carapace, pilot, hammer fist, gun jaws and feet get nodes");
    for(const char* name:{"HEAD","HAMMER","HANDR"})require(!std::ranges::binary_search(shown,std::string{name}),"its bare helper bones get none");
    walker_gestures(*helbrute,other.locals);
    // The loyalist mesh on that rig shares only its side toes with the Helbrute's extra parts.
    for(const char* name:{"HUMMER_ADD","HANDR","HAMMER","Plate","Pilot_head","ARM_jaw_1","FOOT1L_front_side","FOOT1R_front_side","FOOT2L_front_side","FOOT2R_front_side"})
        other.mapping[other.at(name)]=-1;
    const auto borrowed=other.make(&refusal);if(!borrowed)throw std::runtime_error{"loyalist on the Helbrute's rig refused: "+refusal};
    require(borrowed->handles.size()==15&&borrowed->wrists[0]==other.at("ARM2L")&&borrowed->wrists[1]==other.at("ARM2R"),"torso, arms, legs and side toes still pose when the mesh has none of the rig's hands or ankles");
    walker_gestures(*borrowed,other.locals);
}
