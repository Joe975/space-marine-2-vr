#pragma once
// Entering photo mode mid-animation: bones the engine drives in its world pass (physics, IK or
// constraints) don't equal parent x local. Fixture: evaluated buffer = CPU hierarchy, then one
// bone's world is displaced to stand in for a hose, finger or arm the engine moved itself.
inline void native_driven_entry(const Model& model,const std::vector<Matrix>& locals){
    std::vector<Matrix> world;require(vr_arm::hierarchy(locals,model.parents,model.root,world),"driven fixture evaluates");
    int32_t slots{};for(auto s:model.mapping)slots=std::max<int32_t>(slots,s+1);
    std::vector<Matrix> buffer(size_t(slots),vr_camera::IDENTITY);
    const auto refill=[&](std::span<const Matrix> pose){std::vector<Matrix> w;require(vr_arm::hierarchy(pose,model.parents,model.root,w),"driven pose evaluates");
        for(size_t i=0;i<pose.size();++i)if(model.mapping[i]>=0)buffer[size_t(model.mapping[i])]=w[i];};
    const auto read=[&](uint32_t slot,Matrix& value){if(slot>=buffer.size())return false;value=buffer[slot];return true;};
    // A bone the engine drives: displaced in the evaluated buffer while its local is unchanged;
    // its children hang from the displaced world natively.
    const auto drive=[&](size_t bone,std::span<const Matrix> pose){
        std::vector<Matrix> local{pose.begin(),pose.end()};vr_arm::position(local[bone],vr_arm::add(vr_arm::position(local[bone]),{.04f,.02f,0}));refill(local);};
    refill(locals);
    require(verify_evaluated(model,locals,slots,read).valid,"calm entry passes the strict check");
    {const auto calm=native_driven(model,locals,slots,read);require(calm.refusal.empty()&&calm.count==0,"calm entry finds no driven bones");}
    const auto finger=model.find("R5_fing3"),hose=[&]()->std::optional<size_t>{for(size_t i=0;i<model.names.size();++i)if(model.names[i].starts_with("hose")&&model.mapping[i]>=0&&model.descendant(i,model.centre))return i;return {};}();
    for(const auto bone:{finger,hose})if(bone){
        drive(*bone,locals);
        const auto strict=verify_evaluated(model,locals,slots,read);require(!strict.valid,"a driven bone fails the strict check, as in the 8 November run");
        const auto found=native_driven(model,locals,slots,read);
        require(found.refusal.empty()&&found.count==1&&found.driven[*bone],"only the driven bone is blamed; its children follow it natively");
        require(verify_evaluated(model,locals,slots,read,&found.driven).valid,"per-bone check accepts the entry with the driven bone skipped");
        const auto kept=without_native_driven(model,found.driven);
        require(std::ranges::none_of(kept.handles,[&](const Handle& h){return model.descendant(h.bone,*bone);}),"nodes on or under a driven bone are hidden");
        require(kept.handles.size()>=19,"body nodes stay");
        // An edit that lands passes; one the engine ignored (buffer unchanged) fails.
        auto edited=locals;const auto arm=*model.find("ARM2L");auto turn=vr_camera::IDENTITY;turn[0]=turn[5]=std::cos(.4f);turn[1]=std::sin(.4f);turn[4]=-std::sin(.4f);
        edited[arm]=vr_camera::multiply(turn,edited[arm]);
        require(!verify_evaluated(model,edited,slots,read,&found.driven).valid,"an edit that didn't reach the evaluated buffer still fails");
        drive(*bone,edited);require(verify_evaluated(model,edited,slots,read,&found.driven).valid,"an edit that landed passes with the driven bone skipped");
        refill(locals);
    }
    require(finger||hose,"fixture has a finger or hose to drive");
    // A driven arm (or anything a body node hangs from) refuses entry: body markers would be wrong.
    drive(*model.find("ARM1R"),locals);
    {const auto found=native_driven(model,locals,slots,read);require(found.refusal=="native_driven_body:ARM1R"||found.refusal.starts_with("native_driven_body:"),"a driven body bone refuses entry");}
    refill(locals);
}
