#include "VrPoseEditor.h"
#include "PoseEditBreadcrumbs.h"
#include "VrViewer.h"
#include "fixtures/body_render_placement.h"
#include <iostream>
#include <stdexcept>
#include <nlohmann/json.hpp>
using namespace vr_pose;
void require(bool value,const char* why){if(!value)throw std::runtime_error{why};}
#include "test_native_driven.h"
float error(const Matrix& a,const Matrix& b){float e{};for(size_t i=0;i<16;++i)e=std::max(e,std::abs(a[i]-b[i]));return e;}
// Unit direction from a bone's parent joint to the bone, and one perpendicular to it.
Vector along(std::span<const Matrix> world,const Model& model,size_t bone){
    const auto d=vr_arm::sub(vr_arm::position(world[bone]),vr_arm::position(world[model.parents[bone]]));const float l=vr_arm::length(d);
    return l>1e-4f?vr_arm::scale(d,1/l):Vector{1,0,0};}
Vector across(std::span<const Matrix> world,const Model& model,size_t bone){
    const auto a=along(world,model,bone);auto c=vr_arm::cross(a,std::abs(a[1])<.9f?Vector{0,1,0}:Vector{1,0,0});return vr_arm::scale(c,1/vr_arm::length(c));}
void anchored_gestures(const Model& model,const std::vector<Matrix>& entry){
    std::vector<Matrix> world;require(vr_arm::hierarchy(entry,model.parents,model.root,world),"anchored fixture evaluates");
    auto rotation=vr_camera::IDENTITY;rotation[0]=rotation[5]=std::cos(.3f);rotation[1]=std::sin(.3f);rotation[4]=-std::sin(.3f);
    for(const auto& handle:model.handles)if(handle.bone!=model.centre&&!handle.weapon&&model.names[handle.bone]!="shield_pos")for(float units:std::array{.01f,.3f,1.45f,10.f}){
        require(model.anchored(handle),"every body and finger handle must enforce the anchor policy");
        // Isolate each handle while using the real trigger/edit/history path.
        auto focused=model;focused.handles={handle};Editor editor;require(editor.begin(focused,entry),"anchored editor begins");
        Input input;input.active=true;input.units=units;auto hand=world[handle.bone];
        vr_arm::position(hand,vr_arm::add(handle.point(world),{.001f*units,0,0}));input.hands[0]=hand;
        if(handle.finger)input.hands[1]=world[*model.wrists[handle.hand]];
        editor.input(input);input.triggers[0]=1;editor.input(input);require(editor.selected()==handle.bone,"body/finger attachment can be grabbed without snapping");
        // Across the bone: no length change. bone_length_gestures covers pulls along it.
        auto pulled=hand;const auto side=across(world,model,handle.bone);for(int k=0;k<3;++k)pulled[12+k]+=3*units*side[k];input.hands[0]=pulled;
        editor.input(input);input.units=units==10?5:units*2;editor.input(input);
        require(editor.locals()==entry,"pulling a body or finger node across its bone, including during scaling, cannot stretch any joint");
        // Turn the controller in place: a moved hand would now also change the bone length.
        auto turned=vr_camera::multiply(pulled,rotation);vr_arm::position(turned,vr_arm::position(pulled));input.hands[0]=turned;editor.input(input);
        require(editor.locals()!=entry&&vr_arm::position(editor.locals()[handle.bone])==vr_arm::position(entry[handle.bone]),"rotation edits the joint while preserving its exact parent-relative attachment");
        std::vector<Matrix> after;require(vr_arm::hierarchy(editor.locals(),model.parents,model.root,after),"anchored rotated hierarchy evaluates");
        const auto pivot_error=vr_arm::length(vr_arm::sub(vr_arm::position(after[handle.bone]),vr_arm::position(world[handle.bone])));
        require(pivot_error<.00001f,"controller rotation about an offset hand cannot displace the joint pivot");
        const auto glove=model.find(model.names[handle.bone]+"_glove");
        for(size_t bone=0;bone<entry.size();++bone)if(bone!=handle.bone&&(!glove||bone!=*glove))require(editor.locals()[bone]==entry[bone],"anchored edits preserve downstream and unrelated local matrices");
        const auto edited=editor.locals();input.triggers[0]=0;editor.input(input);require(editor.locals()==edited,"release keeps constrained pose");
        // Re-grabbing must not introduce attachment drift between gestures.
        input.units=units;input.hands[0]=after[handle.bone];editor.input(input);input.triggers[0]=1;editor.input(input);
        require(editor.selected()==handle.bone,"anchored joint can be re-grabbed");
        for(int k=0;k<3;++k)input.hands[0]->at(12+k)+=2*units*side[k];editor.input(input);require(editor.locals()==edited,"repeated pulls cannot ratchet a joint away from its attachment");
        input.triggers[0]=0;editor.input(input);editor.undo();require(editor.locals()==entry,"one undo restores the actual rotation without a translation-only history entry");
    }
}
void bone_length_gestures(const Model& model,const std::vector<Matrix>& entry){
    std::vector<Matrix> world;require(vr_arm::hierarchy(entry,model.parents,model.root,world),"length fixture evaluates");
    unsigned checked{};
    for(const auto& handle:model.handles)if(model.anchored(handle))for(float units:std::array{.3f,1.45f,10.f}){
        const auto bone=handle.bone;const float length=vr_arm::length(vr_arm::position(entry[bone]));if(length<1e-4f)continue;
        auto focused=model;focused.handles={handle};
        const auto axis=along(world,model,bone);const float dead=BONE_LENGTH_DEAD_ZONE_METRES*units;
        const auto pull=[&](float distance){
            Editor editor;require(editor.begin(focused,entry),"length editor begins");Input input;input.active=true;input.units=units;
            auto hand=world[bone];vr_arm::position(hand,handle.point(world));input.hands[0]=hand;
            if(handle.finger)input.hands[1]=world[*model.wrists[handle.hand]];
            editor.input(input);input.triggers[0]=1;editor.input(input);require(editor.selected()==bone,"length handle grabbed");
            for(int k=0;k<3;++k)input.hands[0]->at(12+k)+=distance*axis[k];editor.input(input);
            auto result=editor.locals();input.triggers[0]=0;editor.input(input);editor.undo();require(editor.locals()==entry,"undo restores the bone length");
            return result;};
        const auto scaled=[&](const std::vector<Matrix>& locals,float factor){
            const auto expected=vr_arm::scale(vr_arm::position(entry[bone]),factor);
            return vr_arm::length(vr_arm::sub(vr_arm::position(locals[bone]),expected))<=5e-3f*length;};
        require(pull(.5f*dead)==entry,"hand drift inside the dead zone leaves the length alone");
        const auto longer=pull(dead+.15f*length*vr_arm::length(vr_arm::sub(vr_arm::position(world[bone]),vr_arm::position(world[model.parents[bone]])))/length);
        require(scaled(longer,1.15f),"pulling along the bone lengthens it by the distance beyond the dead zone");
        require(vr_arm::position(longer[bone])!=vr_arm::position(entry[bone]),"length edit changes the joint offset");
        require(scaled(pull(dead+100*units+10*length),1+BONE_LENGTH_RANGE),"lengthening stops at +30%");
        require(scaled(pull(-(dead+100*units+10*length)),1-BONE_LENGTH_RANGE),"shortening stops at -30%");
        const auto glove=model.find(model.names[bone]+"_glove");
        for(size_t i=0;i<entry.size();++i)if(i!=bone&&(!glove||i!=*glove))require(longer[i]==entry[i],"only the grabbed bone (and its glove twin) changes length");
        if(glove&&model.mapping[*glove]>=0&&!model.descendant(*glove,bone))
            require(vr_arm::length(vr_arm::sub(vr_arm::position(longer[*glove]),vr_arm::scale(vr_arm::position(entry[*glove]),1.15f)))<=5e-3f*length,"glove twin gets the same length factor");
        ++checked;
    }
    require(checked>0,"length fixture has bones with length");
    // Free handles (torso, weapons, shield) ignore the length parameter.
    for(const auto& handle:model.handles)if(!model.anchored(handle)){
        auto moved=vr_camera::IDENTITY;vr_arm::position(moved,{.1f,0,0});
        require(move(model,entry,handle.bone,moved,false,.2f)==move(model,entry,handle.bone,moved,false),"length applies to anchored nodes only");}
    require(attachment_locator("shield_pos")&&attachment_locator("shield_spine_pose")&&attachment_locator("GUN_R")&&!attachment_locator("HANDR")&&!attachment_locator("shield_twist"),
        "weapon and shield locators carry their instances; body bones and other helpers don't");
}
void face_offset_gestures(const Model& model,const std::vector<Matrix>& entry){
    std::vector<Matrix> world;require(vr_arm::hierarchy(entry,model.parents,model.root,world),"face-offset fixture evaluates");
    for(const auto& handle:model.handles)for(float units:std::array{.01f,.3f,1.45f,10.f}){
        auto focused=model;focused.handles={handle};Editor editor;editor.begin(focused,entry);Input in;in.active=true;in.units=units;
        const auto original=handle.point(world);in.head=vr_arm::add(original,{-units,0,0});auto expected=original;expected[0]-=.20f*units;
        auto hand=vr_camera::IDENTITY;vr_arm::position(hand,expected);in.hands[0]=hand;
        if(handle.finger){auto wrist=vr_camera::IDENTITY;vr_arm::position(wrist,headward_point(vr_arm::position(world[*model.wrists[handle.hand]]),*in.head,.20f*units));in.hands[1]=wrist;}
        const auto revision=editor.revision();editor.input(in);const auto markers=editor.markers(entry);
        require(!markers.empty()&&vr_arm::length(vr_arm::sub(markers.front().point,expected))<.00002f,"every node renders 20 player centimetres toward the common headset centre at every viewer scale");
        require(markers.size()>=2&&markers[1].point==vr_arm::position(hand),"the hand pointer stays at the physical grip while only the node moves");
        require(editor.locals()==entry&&editor.revision()==revision,"face offset moves only handles, never the posed skeleton");
        (*in.head)[0]+=.2f*units;editor.input(in);
        require(vr_arm::length(vr_arm::sub(editor.node_point(editor.model().handles.front(),world),expected))<.00002f,"approaching an unheld node straight on leaves its offset position fixed outside the near-head clamp");
        (*in.head)[2]+=.3f*units;editor.input(in);
        require(vr_arm::length(vr_arm::sub(editor.node_point(editor.model().handles.front(),world),expected))>.01f*units&&editor.locals()==entry,"unheld nodes follow the current headward direction without moving the skeleton");
        in.head=vr_arm::add(original,{-units,0,0});editor.input(in);
        auto settings=editor.settings();settings.values.values[Settings::FACE_OFFSET]=0;editor.settings(settings);
        const auto unshifted=editor.markers(entry);require(!unshifted.empty()&&unshifted.front().point==original,"live zero offset restores the actual original handle position");
        settings.values.values[Settings::FACE_OFFSET]=.20f;editor.settings(settings);
        in.hands[0]=hand;vr_arm::position(*in.hands[0],original);editor.input(in);in.triggers[0]=1;editor.input(in);
        require(!editor.selected(),"the old bone position cannot grab the shifted visible node");
        in.triggers[0]=0;in.hands[0]=hand;editor.input(in);in.triggers[0]=1;editor.input(in);
        require(editor.selected()==handle.bone&&editor.locals()==entry,"the visible shifted node is the real grab point without snapping the Marine");
        const auto frozen=editor.node_point(editor.model().handles.front(),world);(*in.head)[2]+=.3f*units;editor.input(in);
        require(editor.locals()==entry&&vr_arm::length(vr_arm::sub(editor.node_point(editor.model().handles.front(),world),frozen))<.00002f,"head movement cannot pull the held handle or skeleton around");
        in.units*=2;editor.input(in);
        if(model.anchored(handle))require(editor.locals()==entry,"scaling an offset anchored joint never stretches its attachment");
        else{
            std::vector<Matrix> moved;require(vr_arm::hierarchy(editor.locals(),model.parents,model.root,moved),"free shifted handle evaluates after scale change");
            require(vr_arm::length(vr_arm::sub(editor.node_point(editor.model().handles.front(),moved),vr_arm::position(hand)))<.0002f,"free torso/weapon grabs keep the shifted node on the hand while scaling");
        }
        auto turned=hand;turned[0]=turned[5]=std::cos(.4f);turned[1]=std::sin(.4f);turned[4]=-std::sin(.4f);in.hands[0]=turned;editor.input(in);
        if(model.anchored(handle))require(vr_arm::position(editor.locals()[handle.bone])==vr_arm::position(entry[handle.bone]),"offset joint rotation still cannot stretch the real attachment");
        else{
            std::vector<Matrix> moved;require(vr_arm::hierarchy(editor.locals(),model.parents,model.root,moved),"free shifted handle rotates after scaling");
            require(vr_arm::length(vr_arm::sub(editor.node_point(editor.model().handles.front(),moved),vr_arm::position(hand)))<.0002f,"free weapon/torso rotation keeps the shifted node at the physical hand");
        }
        in.triggers[0]=0;editor.input(in);editor.undo();require(editor.locals()==entry,"offset handles preserve exact undo");editor.reset();require(editor.locals()==entry,"offset handles preserve exact reset");
    }
    { // The 30cm overlay gate measures the shifted nodes too.
        auto focused=model;focused.handles={model.handles.front()};const auto p=focused.handles.front().point(world);Editor editor;editor.begin(focused,entry);
        Input in;in.active=true;in.units=1;in.head=vr_arm::add(p,{-1,0,0});auto hand=vr_camera::IDENTITY;
        vr_arm::position(hand,vr_arm::add(p,{-.49f,0,0}));in.hands[0]=hand;editor.input(in);require(!editor.markers(entry).empty(),"a hand 29cm from the shifted node wakes the overlay even though 49cm from the joint");
        in.hands[0]->at(12)-=.02f;editor.input(in);require(editor.markers(entry).empty(),"a hand 31cm from the shifted node hides the overlay");
    }
}
#include "test_dreadnought_pose.h"
void breadcrumb_checks(){
    struct Buffer:std::stringbuf {unsigned flushes{};int sync()override{++flushes;return 0;}}buffer;
    std::ostream out{&buffer};PoseEditBreadcrumbs log;
    log.begin(7,9,"disabled");require(buffer.str().empty(),"disabled breadcrumbs have no output");
    log.output(&out);log.begin(7,9,"edit_begin");log.mark("before_instance_lock");log.mark("after_instance_lock");
    const auto text=buffer.str();require(buffer.flushes==3,"each native boundary is flushed before proceeding");
    require(text.find("edit_begin actor=7 generation=9")!=std::string::npos&&text.find("before_instance_lock")<text.find("after_instance_lock"),"breadcrumb order and identity retained");
    log.begin(8,10,"restore_begin");require(buffer.str().find("\n2 ")!=std::string::npos,"transaction sequence increases");
    struct Failing:std::streambuf {int overflow(int)override{throw std::runtime_error("I/O failed");}}failed;
    std::ostream bad{&failed};bad.exceptions(std::ios::badbit|std::ios::failbit);log.output(&bad);
    log.mark("failure");log.mark("still_safe"); // No exception escapes diagnostic I/O.
}
int main(int argc,char** argv){try {
    breadcrumb_checks();
    for(float units:std::array{.01f,.3f,1.45f,10.f})for(const Vector direction:std::array{Vector{1,0,0},Vector{0,1,0},Vector{0,0,-1},Vector{.6f,0,.8f}}){
        const Vector point{0,0,0},head=vr_arm::scale(direction,units);const auto shifted=headward_point(point,head,.15f*units);
        require(vr_arm::length(vr_arm::sub(shifted,vr_arm::scale(direction,.15f*units)))<.00001f,"faceward translation uses the actual head-to-node direction, independent of gaze angle and scale");
    }
    require(headward_point({0,0,0},{0,0,0},.15f)==Vector{0,0,0},"a node at the headset never divides by zero");
    require(vr_arm::length(vr_arm::sub(headward_point({0,0,.1f},{0,0,0},.15f),{0,0,.01f}))<.000001f,"nearby nodes stay in front of the headset rather than crossing through it");
    require(argc>=2,"Dreadnought fixture given");dreadnought_pose(argv[1]);
    for(int fixture=2;fixture<argc;++fixture){
        std::ifstream in{argv[fixture]};nlohmann::json captured;in>>captured;
        const auto names=captured.at("names").get<std::vector<std::string>>();
        const auto parents=captured.at("parents").get<std::vector<int32_t>>();
        const auto mapping=captured.at("mapping").get<std::vector<int16_t>>();
        const auto locals=captured.at("locals").get<std::vector<Matrix>>();
        auto model=Model::make(names,parents,mapping,locals,captured.at("world").get<Matrix>());
        require(model&&model->handles.size()==50,"authentic hangar skeleton exposes all fifty nodes");
        const auto read=[&](uint32_t slot,Matrix& out){auto it=std::find(mapping.begin(),mapping.end(),int16_t(slot));if(it==mapping.end())return false;out=captured.at("evaluated").at(size_t(it-mapping.begin())).get<Matrix>();return true;};
        const auto verified=verify_evaluated(*model,locals,captured.at("slots").get<int32_t>(),read);
        require(verified.valid&&verified.error<.001f,"authentic 5927-slot hangar C0 buffer passes native world verification");
        anchored_gestures(*model,locals);bone_length_gestures(*model,locals);native_driven_entry(*model,locals);
        face_offset_gestures(*model,locals);
        if(captured.contains("entity_world_at_entry")){
            auto wrong=*model;wrong.root=captured.at("entity_world_at_entry").get<Matrix>();
            require(!verify_evaluated(wrong,locals,captured.at("slots").get<int32_t>(),read).valid,"final actor guard cannot replace the native cached skeleton root");
        }
    }
    std::vector<std::string> names(body_fixture::names.begin(),body_fixture::names.end());
    std::vector<int32_t> parents(body_fixture::parents.begin(),body_fixture::parents.end());
    std::vector<int16_t> mapping(body_fixture::mapping.begin(),body_fixture::mapping.end());
    std::vector<Matrix> locals(body_fixture::locals.begin(),body_fixture::locals.end());
    for(int hand=0;hand<2;++hand)for(int branch=0;branch<(hand?2:1);++branch)for(int digit=1;digit<=5;++digit) {
        int32_t parent=hand?(branch?27:23):12;
        for(int joint=1;joint<=3;++joint){names.push_back(std::string{hand?"R":"L"}+std::to_string(digit)+"_fing"+std::to_string(joint)+(branch?"_glove":""));
            parents.push_back(parent);parent=int32_t(names.size()-1);mapping.push_back(int16_t(500+names.size()));
            auto local=vr_camera::IDENTITY;local[12]=.025f;local[13]=joint==1?.025f*digit:0;locals.push_back(local);}
    }
    const auto made=Model::make(names,parents,mapping,locals,vr_camera::IDENTITY);require(bool(made),"captured native humanoid and parallel glove accepted");const auto& m=*made;
    require(m.handles.size()==49,"nineteen body joints plus thirty finger joints exposed");
    auto bad=parents;bad[40]=1;require(!Model::make(names,bad,mapping,locals,vr_camera::IDENTITY),"unexpected camera root refused");
    auto bad_map=mapping;bad_map[31]=mapping[30];require(!Model::make(names,parents,bad_map,locals,vr_camera::IDENTITY),"aliased skin writes refused");
    bad_map=mapping;bad_map[31]=-1;std::string refusal;
    require(!Model::make(names,parents,bad_map,locals,vr_camera::IDENTITY,&refusal)&&refusal=="required_node:LEG2L","missing body joint reports the exact initialization refusal");
    std::vector<Matrix> before;require(vr_arm::hierarchy(locals,parents,m.root,before),"captured hierarchy evaluates");
    anchored_gestures(m,locals);bone_length_gestures(m,locals);
    face_offset_gestures(m,locals);
    unsigned evaluated_reads{};
    const auto read_evaluated=[&](uint32_t slot,Matrix& out){++evaluated_reads;auto it=std::find(mapping.begin(),mapping.end(),int16_t(slot));if(it==mapping.end())return false;out=before[size_t(it-mapping.begin())];return true;};
    require(verify_evaluated(m,locals,5927,read_evaluated).valid&&evaluated_reads>0,"hangar capacity 5927 verifies bounded mapped slots without rejecting unrelated attachments");
    evaluated_reads=0;require(!verify_evaluated(m,locals,0,read_evaluated).valid&&evaluated_reads==0,"empty native evaluated buffer refused before reads");
    require(!verify_evaluated(m,locals,1,read_evaluated).valid,"mapped index beyond actual native capacity refused");
    auto unsafe=m;unsafe.mapping[1]=4096;evaluated_reads=0;
    require(!verify_evaluated(unsafe,locals,5927,read_evaluated).valid&&evaluated_reads==0,"large capacity never authorizes an unbounded mapped index");
    require(!verify_evaluated(m,locals,5927,[](uint32_t,Matrix& out){out=vr_camera::IDENTITY;out[0]=NAN;return true;}).valid,"nonfinite evaluated bone refused");
    require(!verify_evaluated(m,locals,5927,[](uint32_t,Matrix&){return false;}).valid,"unreadable evaluated bone refused");
    require(!verify_evaluated(m,locals,5927,[&](uint32_t slot,Matrix& out){const bool ok=read_evaluated(slot,out);out[12]+=.01f;return ok;}).valid,"native evaluated pose mismatch still refuses");
    auto delta=vr_camera::IDENTITY;delta[12]=.2f;delta[13]=.1f;
    auto rotate=vr_camera::IDENTITY;rotate[0]=rotate[5]=std::cos(.4f);rotate[1]=std::sin(.4f);rotate[4]=-std::sin(.4f);
    for(size_t bone:std::array<size_t,10>{1,4,6,9,10,18,21,30,31,35}) {
        const auto changed=move(m,locals,bone,vr_camera::multiply(rotate,delta));require(bool(changed),"all major nodes translate and rotate");
        std::vector<Matrix> after;require(vr_arm::hierarchy(*changed,parents,m.root,after),"edited hierarchy evaluates");
        const auto glove=m.find(names[bone]+"_glove");
        for(size_t i=0;i<locals.size();++i) {
            if(i!=bone&&(!glove||i!=*glove))require((*changed)[i]==locals[i],"upstream and unrelated locals remain exact");
            if(!m.descendant(i,bone)&&(!glove||!m.descendant(i,*glove)))require(after[i]==before[i],"world changes stay in selected visual subtree");
        }
        require(error(after[bone],vr_camera::multiply(before[bone],vr_camera::multiply(rotate,delta)))<.0001f,"selected bone follows controller delta in world");
    }
    for(const char* name:std::array{"HANDL","HANDR","R2_fing2","L5_fing1"}) {
        const auto bone=*m.find(name);const auto changed=move(m,locals,bone,delta);require(bool(changed),"wrist/finger edit accepted");
        const auto glove=m.find(std::string{name}+"_glove");
        std::vector<Matrix> after;vr_arm::hierarchy(*changed,parents,m.root,after);
        if(glove)require(error(after[*glove],vr_camera::multiply(before[*glove],delta))<.0001f,"parallel glove follows same world delta");
        if(std::string{name}.starts_with("HAND")) {
            const size_t armour=std::string{name}=="HANDL"?11:22;
            require(error(after[armour],vr_camera::multiply(before[armour],delta))<.0001f,"wrist slide carries bracer endpoint");
            const auto wrist_roll=move(m,locals,bone,vr_camera::multiply(vr_camera::multiply(vr_camera::inverse(before[bone]),rotate),before[bone]));
            require(bool(wrist_roll),"wrist roll accepted");
            for(int i=0;i<12;++i)require((*wrist_roll)[armour][i]==locals[armour][i],"bracer rotation stays byte-exact during wrist edit");
        }
    }
    // Real input path: hover, release-to-arm, trigger, no-snap grab, move, release, undo, reset.
    Editor editor;Input waiting;waiting.active=true;waiting.triggers={1,1};
    require(editor.input(waiting).consumed==std::array{true,true}&&!editor.input(waiting).grabbing,"posing reserves triggers before a native pose is ready");
    waiting.active=false;require(editor.input(waiting).consumed==std::array{false,false},"inactive posing does not reserve camera controls");
    require(editor.begin(m,locals),"editor begins");Input input;input.active=true;input.units=1;input.hands[0]=before[31];input.triggers[0]=1;
    editor.input(input);require(!editor.selected(),"held trigger cannot grab on entry");input.triggers[0]=0;editor.input(input);
    input.triggers[0]=1;const auto route=editor.input(input);require(editor.selected()==31&&route.grabbing&&route.consumed[0],"left trigger grabs nearest knee and reports an active gesture");
    editor.input(input);require(editor.locals()==locals,"holding still never snaps or renormalizes initial pose");
    input.hands[0]=vr_camera::multiply(before[31],vr_camera::multiply(rotate,delta));editor.input(input);require(editor.locals()!=locals,"actual trigger rotation changes pose");
    const auto dragged=editor.locals();input.triggers[0]=0;editor.input(input);require(!editor.selected()&&editor.locals()==dragged,"release keeps pose");
    input.undo=true;input.seconds=.2;editor.input(input);input.undo=false;input.seconds=.3;editor.input(input);require(editor.locals()==locals,"B tap undoes full gesture");
    // Right trigger uses the same mechanic and never leaks into viewer scale preset.
    input.hands[0].reset();input.hands[1]=before[35];input.triggers[1]=0;editor.input(input);input.triggers[1]=1;
    require(editor.input(input).consumed[1]&&editor.selected()==35,"right trigger consumed when grabbing");
    input.hands[1]=vr_camera::multiply(before[35],vr_camera::multiply(rotate,delta));editor.input(input);input.triggers[1]=0;editor.input(input);
    input.undo=true;input.seconds=1;editor.input(input);input.seconds=2.1;editor.input(input);require(editor.locals()==locals,"one second B hold resets entry");
    input.undo=false;input.seconds=2.2;editor.input(input);require(editor.locals()==locals,"long reset release does not also undo");
    input.triggers[1]=0;input.hands[1]=before[35];editor.input(input);input.triggers[1]=1;editor.input(input);input.hands[1].reset();editor.input(input);
    require(!editor.selected(),"tracking loss releases grab");input.hands[1]=before[35];editor.input(input);require(!editor.selected(),"tracking recovery requires trigger release");
    input.active=false;editor.input(input);require(editor.markers(locals).empty(),"focus/play loss hides markers");
    // Every live knob affects the actual marker/picking path, with physical viewer scaling.
    input={};input.active=true;input.units=1;input.hands[0]=before[31];input.hands[0]->at(12)+=.07f;editor.input(input);
    input.triggers[0]=1;require(!editor.input(input).grabbing,"outside default pick radius");
    auto settings=editor.settings();settings.values.values[Settings::PICK]=.1f;require(editor.settings(settings),"live pick setting accepted");
    input.triggers[0]=0;editor.input(input);input.triggers[0]=1;require(editor.input(input).grabbing,"live pick change affects real grab");editor.undo();
    input.triggers[0]=0;input.units=2;editor.input(input);input.triggers[0]=1;settings.values.values[Settings::PICK]=.055f;editor.settings(settings);
    require(editor.input(input).grabbing,"pick radius scales with viewer metres");editor.undo();
    input.hands[0].reset();input.triggers[0]=0;editor.input(input);require(editor.markers(locals).empty(),"no tracked hands hides nodes and pointers");
    input.hands[0]=before[31];editor.input(input);auto markers=editor.markers(locals);require(markers.size()==20,"near a knee shows body nodes and pointer, fingers stay hidden");
    settings.values.values[Settings::RADIUS]=.03f;settings.values.values[Settings::OPACITY]=.4f;editor.settings(settings);markers=editor.markers(locals);
    require(markers[0].radius==.06f&&markers[0].colour[3]==.4f,"live physical radius and opacity reach marker output");
    input.units=1;input.hands[0]=before[12];input.hands[0]->at(12)+=.29f;editor.input(input);const auto hidden=editor.markers(locals).size();
    settings.values.values[Settings::REVEAL]=.6f;settings.values.values[Settings::FINGER_RADIUS]=.01f;editor.settings(settings);markers=editor.markers(locals);
    require(markers.size()>hidden&&std::ranges::any_of(markers,[](const auto& mark){return mark.radius==.01f;}),"live reveal and finger radius affect actual markers");
    // Finger pick radius independent from body pick, choose an isolated fingertip at 1cm.
    auto fingers=locals;const size_t tip=*m.find("L2_fing3");fingers[tip][12]=.5f;Editor finger;finger.begin(m,fingers);settings=Settings{};settings.values.values[Settings::REVEAL]=.6f;finger.settings(settings);
    std::vector<Matrix> finger_world;vr_arm::hierarchy(fingers,parents,m.root,finger_world);input.hands[0]=finger_world[tip];input.hands[0]->at(12)+=.025f;input.triggers[0]=0;finger.input(input);input.triggers[0]=1;
    require(!finger.input(input).grabbing,"outside finger pick radius");settings.values.values[Settings::FINGER_PICK]=.04f;finger.settings(settings);input.triggers[0]=0;finger.input(input);input.triggers[0]=1;
    require(finger.input(input).grabbing&&finger.selected()==tip,"live finger pick affects actual finger grab");
    // Whole-overlay proximity is in player metres, relative to ANY node. Use
    // the rightmost node so an outward reach cannot accidentally approach another.
    auto edge=before[m.handles[0].display];
    for(const auto& h:m.handles)if(before[h.display][12]>edge[12])edge=before[h.display];
    for(float units:std::array{.01f,.3f,1.f,1.477951f,3.f,10.f})for(size_t hand=0;hand<2;++hand){
        Editor viewing;require(viewing.begin(m,locals),"proximity editor begins");Input reach;reach.active=true;reach.units=units;
        const auto revision=viewing.revision();const auto pose=viewing.locals();
        reach.hands[hand]=edge;reach.hands[hand]->at(12)+=.301f*units;viewing.input(reach);
        require(viewing.markers(locals).empty(),"30.1cm player reach hides all nodes and both pointers at every scale");
        reach.hands[hand]=edge;reach.hands[hand]->at(12)+=.299f*units;viewing.input(reach);
        require(!viewing.markers(locals).empty(),"29.9cm player reach reveals overlay with either hand at every scale");
        reach.hands[1-hand]=vr_camera::IDENTITY;reach.hands[1-hand]->at(12)=1000;viewing.input(reach);
        const auto shown=viewing.markers(locals);
        require(std::ranges::count_if(shown,[](const auto& mark){return mark.colour[0]==1&&mark.colour[1]==1&&mark.colour[2]==1;})==2,"either nearby hand reveals both tracked pointers");
        reach.hands[hand]=edge;reach.hands[hand]->at(12)+=.301f*units;
        const auto route=viewing.input(reach);require(viewing.markers(locals).empty(),"moving both hands away hides overlay again without leaving photo mode");
        require(viewing.active()&&viewing.locals()==pose&&viewing.revision()==revision&&!route.grabbing,"view-only proximity changes preserve pose, history and camera navigation");
        require(route.consumed==std::array{true,true},"hidden overlay still reserves pose triggers against zoom presets");
    }
    {Editor wake;wake.begin(m,fingers);Input reach;reach.active=true;reach.units=1;reach.hands[0]=finger_world[tip];wake.input(reach);
     require(!wake.markers(fingers).empty(),"an individually hidden finger node can wake the whole overlay");}
    {Editor artwork;artwork.begin(m,locals);Input reach;reach.active=true;reach.units=1;reach.hands[0]=before[31];artwork.input(reach);
     reach.triggers[0]=1;artwork.input(reach);reach.hands[0]=vr_camera::multiply(*reach.hands[0],vr_camera::multiply(rotate,delta));artwork.input(reach);reach.triggers[0]=0;artwork.input(reach);
     const auto edited=artwork.locals();const auto revision=artwork.revision();require(edited!=locals,"artwork fixture has a real released edit");
     reach.hands[0]->at(12)=1000;artwork.input(reach);require(artwork.markers(edited).empty()&&artwork.locals()==edited&&artwork.revision()==revision,"stepping out keeps the edited artwork exactly");
     std::vector<Matrix> edited_world;vr_arm::hierarchy(edited,parents,m.root,edited_world);reach.hands[0]=edited_world[31];artwork.input(reach);
     require(!artwork.markers(edited).empty()&&artwork.locals()==edited,"stepping back in reveals nodes at the edited pose");
     reach.undo=true;reach.seconds=1;artwork.input(reach);reach.undo=false;reach.seconds=1.1;artwork.input(reach);
     require(artwork.locals()==locals,"undo history survives hiding and revealing the artwork");}
    {Editor tuned;tuned.begin(m,locals);Input reach;reach.active=true;reach.units=3;reach.hands[0]=edge;reach.hands[0]->at(12)+=.35f*reach.units;tuned.input(reach);
     require(tuned.markers(locals).empty(),"35cm starts outside default reveal distance");
     auto s=tuned.settings();s.values.values[Settings::OVERLAY_REVEAL]=.4f;require(tuned.settings(s)&&!tuned.markers(locals).empty(),"live reveal knob changes actual marker output immediately");
     s.values.values[Settings::OVERLAY_REVEAL]=.2f;require(tuned.settings(s)&&tuned.markers(locals).empty(),"live smaller reveal distance hides nodes and pointers immediately");
     s.values.values[Settings::PICK]=.06f;s.values.values[Settings::OVERLAY_REVEAL]=.05f;require(!tuned.settings(s),"overlay cannot hide within the configured pick radius");}
    {Editor precise;precise.begin(m,locals);Input reach;reach.active=true;reach.units=1;reach.hands[0]=before[31];reach.hands[0]->at(12)+=.05f;precise.input(reach);reach.triggers[0]=1;
     require(!precise.input(reach).grabbing,"a pointer 5cm beyond a visible body ball cannot grab through it with the new default");
     reach.triggers[0]=0;reach.hands[0]=before[31];reach.hands[0]->at(12)+=.024f;precise.input(reach);reach.triggers[0]=1;
     require(precise.input(reach).grabbing,"a pointer within 2.5cm still grabs the visible body ball");}
    {   // Production viewer math + actual editor: hold the torso while flying,
        // dragging, scaling and turning. Contact offset stays in player metres.
        Editor carried;carried.begin(m,locals);VrViewerRig rig;auto anchor=vr_camera::IDENTITY;anchor[10]=-1;rig.begin(anchor,1);
        VrViewerRig::Input nav;nav.head[13]=1.7f;
        const auto target=vr_arm::position(before[m.handles[0].display]);
        nav.hands[0]=vr_arm::add(target,{0,0,.02f});nav.hands[1]=vr_arm::add(*nav.hands[0],{.5f,0,0});
        Input reach;reach.active=true;
        const auto poll=[&]{const auto view=rig.snapshot();reach.units=view.units_per_metre;reach.viewer_anchor=view.anchor;
            for(size_t hand=0;hand<2;++hand){auto room=vr_camera::IDENTITY;vr_arm::position(room,*nav.hands[hand]);reach.hands[hand]=vr_arm::wrist_world(view.anchor,room,vr_camera::IDENTITY,view.units_per_metre);}
            return carried.input(reach);};
        poll();reach.triggers[0]=1;require(poll().grabbing&&carried.selected()==m.centre,"torso grab begins through the real hand mapping");
        const auto check_contact=[&]{require(poll().grabbing&&carried.selected()==m.centre,"world navigation retains the torso grab");
            std::vector<Matrix> moved;vr_arm::hierarchy(carried.locals(),parents,m.root,moved);
            const float metres=vr_arm::length(vr_arm::sub(vr_arm::position(moved[m.handles[0].display]),vr_arm::position(*reach.hands[0])))/reach.units;
            require(std::abs(metres-.02f)<.0001f,"held node keeps its no-snap contact offset in physical metres while travelling and scaling");
            for(size_t bone=0;bone<locals.size();++bone)if(bone!=m.centre)require(carried.locals()[bone]==locals[bone],"carrying the torso keeps the rest of the pose exact");};
        nav.move_y=1;nav.turn_y=1;for(int i=0;i<10;++i){rig.update(nav,.02f);check_contact();}nav.move_y=nav.turn_y=0;
        nav.right_grip=1;rig.update(nav,.02f);(*nav.hands[1])[0]+=.3f;rig.update(nav,.02f);check_contact();
        nav.left_grip=1;rig.update(nav,.02f);const auto original_left=*nav.hands[0],original_right=*nav.hands[1];
        for(float factor:std::array{2.f,4.f,1.f,.5f}){nav.hands[0]=vr_arm::add(original_left,{-factor*.2f,0,0});nav.hands[1]=vr_arm::add(original_right,{factor*.2f,0,0});rig.update(nav,.02f);check_contact();}
        nav.left_grip=nav.right_grip=0;nav.turn_x=0;rig.update(nav,.02f);nav.turn_x=1;rig.update(nav,.02f);check_contact();
        require(carried.locals()!=locals,"navigation really carries the posed Marine to another world placement");
        reach.triggers[0]=0;poll();require(!carried.selected(),"trigger release leaves the travelling pose in place");carried.undo();require(carried.locals()==locals,"one undo returns the whole carried gesture to its entry pose");}
    {std::istringstream old{"node_radius_metres=.03\nfinger_radius_metres=.007\npick_radius_metres=.06\nfinger_pick_metres=.018\nfinger_reveal_metres=.22\nopacity=.4\n"};
     const auto migrated=Settings::read(old);require(migrated&&migrated->values.values[Settings::RADIUS]==.03f&&migrated->values.values[Settings::OPACITY]==.4f&&migrated->values.values[Settings::OVERLAY_REVEAL]==.3f,"complete old presets retain custom values and gain default 30cm reveal");
     require(migrated->values.values[Settings::FACE_OFFSET]==.20f,"six-setting presets gain the requested 20cm default");
     std::istringstream seven{"node_radius_metres=.03\nfinger_radius_metres=.007\npick_radius_metres=.06\nfinger_pick_metres=.018\nfinger_reveal_metres=.22\nopacity=.4\noverlay_reveal_metres=.45\n"};
     const auto previous=Settings::read(seven);require(previous&&previous->values.values[Settings::OVERLAY_REVEAL]==.45f&&previous->values.values[Settings::FACE_OFFSET]==.20f,"complete seven-setting presets preserve reveal tuning and gain the offset");
     std::ostringstream out;migrated->values.write(out,Settings::PARAMETERS);std::istringstream current{out.str()};require(Settings::read(current)==migrated,"eight settings round-trip through the production parser");
     std::istringstream bad{out.str()+"overlay_reveal_metres=.5\n"};require(!Settings::read(bad),"duplicate reveal key rejects entire preset");
     std::istringstream partial{"opacity=.4\n"};require(!Settings::read(partial),"partial presets still reject");}
    // Native batch path: partial write rollback, no overwrite on replacement and poison recovery.
    auto actual=locals;auto desired=*move(m,locals,21,delta);size_t writes{},evaluations{};bool valid=true,fail_write=false,fail_eval=false;
    const auto commit_batch=[&]{return commit(m,locals,desired,[&]{return valid;},[&](size_t i,auto& v){v=actual[i];return true;},
        [&](size_t i,const auto& v){++writes;if(fail_write&&writes==2)return false;actual[i]=v;return true;},
        [&](std::span<const Matrix> pose){++evaluations;return actual==std::vector<Matrix>(pose.begin(),pose.end())&&(!fail_eval||evaluations!=1);});};
    auto receipt=commit_batch();require(receipt.committed&&receipt.changed==2&&actual==desired&&evaluations==1,"both forearm/glove locals commit with one native evaluation");
    actual=locals;writes=evaluations=0;fail_write=true;receipt=commit_batch();require(!receipt.committed&&receipt.rolled_back&&!receipt.poisoned&&actual==locals,"partial batch write restores all locals");
    fail_write=false;fail_eval=true;writes=evaluations=0;receipt=commit_batch();require(receipt.rolled_back&&actual==locals&&evaluations==2,"failed world evaluation restores and reevaluates baseline");
    fail_eval=false;valid=false;writes=0;require(!commit_batch().committed&&writes==0,"lost owner cannot write");valid=true;actual[6]=desired[21];require(!commit_batch().committed&&writes==0,"unrelated native replacement refuses whole batch");
    actual=locals;auto poisoned=commit(m,locals,desired,[]{return true;},[&](size_t i,auto& v){v=actual[i];return true;},[&](size_t i,const auto& v){actual[i]=v;return true;},[](auto){return false;});require(poisoned.poisoned,"failed rollback evaluation poisons native session");
    {   // A held gun is a virtual child of its hand, while native rig parents
        // remain intact for evaluation. Its own handle moves the gun alone.
        auto armed=m;const auto gun=*m.find("Gun_pose"),wrist=*m.find("HANDR");
        require(armed.attach_weapon(gun,wrist,{.5f,.1f,0})&&!armed.attach_weapon(gun,wrist),"one authenticated weapon adds one offset handle");
        face_offset_gestures(armed,locals);
        require(!armed.anchored(armed.handles.front())&&!armed.anchored(armed.handles.back()),"torso and weapon handles remain free to translate and rotate");
        const auto fit=vr_camera::multiply(before[gun],vr_camera::inverse(before[wrist]));
        for(bool anchored:{false,true})for(const auto name:{"CENTRE","ARM1R","ARM2R","HANDR","LEG2L"}){
            const auto bone=*m.find(name);const auto changed=move(armed,locals,bone,vr_camera::multiply(rotate,delta),anchored&&bone!=m.centre);require(bool(changed),"armed body edit accepted");
            std::vector<Matrix> after;vr_arm::hierarchy(*changed,parents,m.root,after);
            require(error(after[gun],vr_camera::multiply(fit,after[wrist]))<.0002f,"gun keeps its authored grip through torso, shoulder, elbow and wrist edits");
            require((*changed)[*m.find("Trajectory")]==locals[*m.find("Trajectory")],"weapon following never moves the actor trajectory");
        }
        const auto direct=move(armed,locals,gun,delta);require(direct&&(*direct)[wrist]==locals[wrist],"moving a weapon handle never moves the hand or parent");
        Editor e;e.begin(armed,locals);Input in;in.active=true;in.units=1;auto at=vr_camera::IDENTITY;vr_arm::position(at,armed.handles.back().point(before));in.hands[1]=at;e.input(in);in.triggers[1]=1;e.input(in);
        require(e.selected()==gun&&e.locals()==locals,"weapon handle picks its displayed offset point without snapping");
        in.hands[1]=vr_camera::multiply(at,delta);e.input(in);require(e.locals()!=locals,"actual weapon trigger drag edits its native local");
        in.triggers[1]=0;e.input(in);e.undo();require(e.locals()==locals,"one undo restores an independently moved weapon exactly");
        require(armed.parents==parents,"virtual weapon parenting never rewrites the native hierarchy");
    }
    // A thousand separate gestures keep native numerical tolerance and exact unaffected locals.
    auto repeated=locals;for(int i=0;i<1000;++i){auto next=move(m,repeated,31,rotate);require(bool(next),"repeated rotations stay rigid");repeated=std::move(*next);}require(repeated[30]==locals[30],"repeated editing never drifts thigh");
    std::cout<<"pose editor: hierarchy, body/fingers/glove, trigger routing, undo/reset, loss, live settings, batch rollback and drift passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
