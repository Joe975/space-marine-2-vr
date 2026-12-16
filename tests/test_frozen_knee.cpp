#include "VrFrozenKnee.h"
#include "fixtures/body_render_placement.h"
#include <iostream>
#include <stdexcept>
namespace {
void require(bool value,const char* reason){if(!value)throw std::runtime_error(reason);}
}
int main() {
    try {
        std::vector<std::string> names(body_fixture::names.begin(),body_fixture::names.end());
        const std::vector<vr_arm::Matrix> original(body_fixture::locals.begin(),body_fixture::locals.end());
        auto edit=vr_frozen_knee::select(original,body_fixture::parents,names,body_fixture::mapping);
        require(edit.has_value(),"captured native knee chain is accepted");
        auto locals=original;locals[edit->index]=edit->after;
        require(edit->before==original[31]&&edit->index==31,"edit is the actual knee, not the thigh");
        require(vr_arm::position(edit->before)==vr_arm::position(edit->after),"knee local translation is retained");
        std::vector<vr_arm::Matrix> before,after;
        require(vr_arm::hierarchy(original,body_fixture::parents,vr_camera::IDENTITY,before)&&
            vr_arm::hierarchy(locals,body_fixture::parents,vr_camera::IDENTITY,after),"both real native hierarchies evaluate");
        for(size_t i=0;i<locals.size();++i) {
            if(i!=31)require(locals[i]==original[i],"all other locals remain byte-for-byte unchanged");
            if(i!=31&&i!=32&&i!=33)require(before[i]==after[i],"only the knee subtree changes in world space");
        }
        require(vr_arm::length(vr_arm::sub(vr_arm::position(before[32]),vr_arm::position(after[32])))>.05f,"foot visibly changes position downstream");
        require(std::abs(vr_arm::length(vr_arm::sub(vr_arm::position(before[32]),vr_arm::position(before[31])))-
            vr_arm::length(vr_arm::sub(vr_arm::position(after[32]),vr_arm::position(after[31]))))<.0001f,"rotation preserves shin length");
        auto bad_map=body_fixture::mapping;bad_map[31]=-1;
        require(!vr_frozen_knee::select(original,body_fixture::parents,names,bad_map),"unmapped knee refused");
        auto bad_parents=body_fixture::parents;bad_parents[32]=30;
        require(!vr_frozen_knee::select(original,bad_parents,names,body_fixture::mapping),"unexpected foot parent refused");
        auto value=edit->before;unsigned writes{},evaluations{};bool valid=true,fail_first=false;
        auto commit=[&](const auto& expected,const auto& desired) {
            return vr_frozen_knee::commit(expected,desired,[&]{return valid;},[&](auto& out){out=value;return true;},
                [&](const auto& in){value=in;++writes;return true;},[&]{++evaluations;return !(fail_first&&evaluations==1);});
        };
        require(commit(edit->before,edit->before).committed&&value==edit->before&&evaluations==1,"baseline synchronization evaluates the current pose without changing its local transform");
        evaluations=0;
        require(commit(edit->before,edit->after).committed&&value==edit->after&&evaluations==1,"real transaction writes and evaluates one edit");
        require(commit(edit->after,edit->before).committed&&value==edit->before,"reset exactly restores entry local");
        valid=false;const auto prior=writes;
        require(!commit(edit->before,edit->after).committed&&writes==prior,"lost owner performs no writes");valid=true;
        value=edit->after;
        require(!commit(edit->before,edit->after).committed&&writes==prior,"unexpected native local is never overwritten");
        value=edit->before;evaluations=0;fail_first=true;
        auto rollback=commit(edit->before,edit->after);
        require(!rollback.committed&&rollback.rolled_back&&!rollback.poisoned&&value==edit->before&&evaluations==2,
            "failed evaluated world restores local and reevaluates the original");
        const auto poisoned=vr_frozen_knee::commit(value,edit->after,[]{return true;},[&](auto& out){out=value;return true;},
            [&](const auto& in){value=in;return true;},[]{return false;});
        require(poisoned.poisoned&&!poisoned.committed,"failed recovery poisons the experiment");
        using A=vr_frozen_knee::Action;
        require(vr_frozen_knee::action(3.99,false,false)==A::wait&&vr_frozen_knee::action(4,false,false)==A::rotate&&
            vr_frozen_knee::action(9.99,true,false)==A::wait&&vr_frozen_knee::action(10,true,false)==A::restore&&
            vr_frozen_knee::action(60,true,true)==A::done,"four-second baseline and ten-second reset do not repeatedly rotate");
        std::cout<<"frozen knee: captured hierarchy, downstream rotation, ownership, reset, rollback and schedule passed\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
