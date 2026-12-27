#pragma once
#include "VrArmPose.h"
#include "VrBodyFrame.h"
#include <deque>
#include <functional>
#include <optional>
#include <string_view>

// Frozen visual skeleton only. All coordinates below are game world; picking lengths are
// physical metres at the current viewer scale. No actor, camera, IK or animation ticks.
namespace vr_pose {
using Matrix=vr_arm::Matrix;
using Vector=vr_arm::Vector;
struct Settings {
    using Values=vr_body::Parameters<8>;
    enum Index:size_t {RADIUS,FINGER_RADIUS,PICK,FINGER_PICK,REVEAL,OPACITY,OVERLAY_REVEAL,FACE_OFFSET};
    inline static constexpr std::array<Values::Parameter,8> PARAMETERS{{
        {"node_radius_metres",.022f,.006f,.08f},{"finger_radius_metres",.007f,.002f,.03f},
        {"pick_radius_metres",.025f,.01f,.15f},{"finger_pick_metres",.018f,.003f,.06f},
        {"finger_reveal_metres",.22f,.06f,.6f},{"opacity",.8f,.15f,1},
        {"overlay_reveal_metres",.3f,.05f,1},{"node_face_offset_metres",.20f,0,.3f}}};
    Values values=Values::defaults(PARAMETERS);
    bool valid()const{return values.in_range(PARAMETERS)&&values.values[PICK]>=values.values[RADIUS]&&values.values[FINGER_PICK]>=values.values[FINGER_RADIUS]&&
        values.values[OVERLAY_REVEAL]>=std::max(values.values[PICK],values.values[FINGER_PICK]);}
    static std::optional<Settings> read(std::istream& in){
        const std::string text{std::istreambuf_iterator<char>{in},{}};if(in.bad())return {};
        std::istringstream current{text};auto values=Values::read(current,PARAMETERS);
        const auto migrate=[&]<size_t N>()->std::optional<Values>{
            using Legacy=vr_body::Parameters<N>;std::array<typename Legacy::Parameter,N> table;
            for(size_t i=0;i<N;++i){const auto& p=PARAMETERS[i];table[i]={p.name,p.initial,p.minimum,p.maximum};}
            std::istringstream old{text};const auto legacy=Legacy::read(old,table);if(!legacy)return {};
            auto merged=Values::defaults(PARAMETERS);std::copy(legacy->values.begin(),legacy->values.end(),merged.values.begin());return merged;
        };
        if(!values)values=migrate.template operator()<7>();
        if(!values)values=migrate.template operator()<6>();
        if(!values)return {};
        Settings s{*values};return s.valid()?std::optional{s}:std::nullopt;
    }
    static std::optional<Settings> load(const std::filesystem::path& path){std::ifstream in{path};return read(in);}
    bool operator==(const Settings&)const=default;
};
// Separate visual instances that follow a Marine bone in photo mode: equipped and holstered
// weapons, and the Bulwark shield on the arm (shield_pos, which already has its own node) or
// on the back (shield_spine_pose, which gets a green handle like a holstered weapon).
// machinegun_big_tip is where a Dreadnought's equipped gun hangs from its right forearm; its melee
// weapon hangs from the fist (L_hand, or HUMMER_ADD on the Helbrute), which already has its own node.
inline bool attachment_locator(std::string_view name) {
    for(const std::string_view locator:{"Gun_pose","GUN_R","GUN_L","second_weapon_pivot","melee_weapon_pivot","shield_pos","shield_spine_pose","machinegun_big_tip","L_hand","HUMMER_ADD"})
        if(name==locator)return true;
    return false;
}
struct Handle {size_t bone{},display{};int hand{-1};bool finger{},weapon{};Vector offset{};bool optional{}; // optional: hidden, never a refusal, when the engine drives it.
    Vector point(std::span<const Matrix> world)const{return vr_arm::add(vr_arm::position(world[display]),vr_arm::rotate(offset,world[display]));}
};
struct Model {
    std::vector<std::string> names;
    std::vector<int32_t> parents;
    std::vector<int16_t> mapping;
    std::vector<Handle> handles;
    Matrix root{vr_camera::IDENTITY};
    size_t centre{};
    std::array<std::optional<size_t>,2> wrists; // Left, right: what the fingers and a held weapon hang from.
    float finger_length{}; // World units a walker's fingers reach from the wrist; 0 for a marine, whose hand is player sized.
    struct Weapon {size_t bone{};std::optional<size_t> wrist;};std::vector<Weapon> weapons;
    bool anchored(const Handle& handle)const{return handle.bone!=centre&&!handle.weapon&&names[handle.bone]!="shield_pos";}
    std::optional<size_t> find(const std::string& name)const {
        auto it=std::find(names.begin(),names.end(),name);
        return it==names.end()?std::nullopt:std::optional{size_t(it-names.begin())};
    }
    bool descendant(size_t child,size_t ancestor)const {
        for(int32_t i=int32_t(child);i>=0;i=parents[i])if(size_t(i)==ancestor)return true;
        return false;
    }
    bool attach_weapon(size_t bone,std::optional<size_t> wrist={},Vector offset={}){
        if(bone>=names.size()||mapping[bone]<0||!descendant(bone,centre)||!vr_arm::finite(offset)||
           (wrist&&(*wrist>=names.size()||mapping[*wrist]<0||!descendant(*wrist,centre)||descendant(*wrist,bone))))return false;
        if(std::ranges::any_of(handles,[&](const Handle& h){return h.bone==bone;}))return false;
        handles.push_back({bone,bone,-1,false,true,offset});weapons.push_back({bone,wrist});return true;
    }
    static std::optional<Model> make(std::span<const std::string> names,std::span<const int32_t> parents,
        std::span<const int16_t> mapping,std::span<const Matrix> locals,const Matrix& root,std::string* refusal=nullptr) {
        const auto reject=[&](std::string reason)->std::optional<Model>{if(refusal)*refusal=std::move(reason);return {};};
        if(refusal)refusal->clear();
        if(names.empty()||names.size()!=parents.size()||names.size()!=mapping.size()||names.size()!=locals.size()||names.size()>1024)return reject("layout_size");
        Model m{{names.begin(),names.end()},{parents.begin(),parents.end()},{mapping.begin(),mapping.end()},{},root};
        std::vector<Matrix> world;if(!vr_arm::hierarchy(locals,parents,root,world))return reject("hierarchy");
        for(size_t i=0;i<names.size();++i) {
            if(std::count(names.begin(),names.end(),names[i])!=1)return reject("duplicate_name:"+names[i]);
            if(mapping[i]>=0&&(mapping[i]>=4096||std::count(mapping.begin(),mapping.end(),mapping[i])!=1))return reject("mapping:"+names[i]);
        }
        const auto centre=m.find("CENTRE"),trajectory=m.find("Trajectory");
        if(names[0]!="CharacterWorldSpaceTM"||parents[0]!=-1||!centre||!trajectory||parents[*centre]!=0||parents[*trajectory]!=0)return reject("root_topology");
        for(size_t i=1;i<parents.size();++i)if(parents[i]<0||(parents[i]==0&&i!=*centre&&i!=*trajectory))return reject("root_child:"+names[i]);
        m.centre=*centre;
        if(m.find("CLAVICLE_leg_L")||m.find("CLAVICLE_legs_L")){
            if(const auto missing=m.walker(locals);!missing.empty())return reject("required_node:"+missing);
            return m;
        }
        for(const char* name:std::array{"CENTRE","BACKdown","BACKup","NECK","HEAD","ARM1L","ARM2L","HANDL","ARM1R","ARM2R","HANDR","LEG1L","LEG2L","FOOT1L","FOOT2L","LEG1R","LEG2R","FOOT1R","FOOT2R","shield_pos"}) {
            auto i=m.find(name);if(!i||mapping[*i]<0||!m.descendant(*i,*centre)){if(std::string{name}=="shield_pos")continue;return reject("required_node:"+std::string{name});}
            const auto display=std::string{name}=="CENTRE"?m.find("BACKmiddle").value_or(*i):*i;
            m.handles.push_back({*i,display});
        }
        if(m.handles.size()<19)return {}; // Complete humanoid body is required; shield is optional.
        m.wrists={m.find("HANDL"),m.find("HANDR")};
        for(int hand=0;hand<2;++hand)for(int digit=1;digit<=5;++digit) {
            auto parent=m.find(hand?"HANDR":"HANDL");std::vector<Handle> chain;
            for(int joint=1;joint<=3;++joint) {
                auto i=m.find(std::string{hand?"R":"L"}+std::to_string(digit)+"_fing"+std::to_string(joint));
                if(!parent||!i||mapping[*i]<0||parents[*i]!=int32_t(*parent)){chain.clear();break;}
                chain.push_back({*i,*i,hand,true});parent=i;
            }
            m.handles.insert(m.handles.end(),chain.begin(),chain.end());
        }
        return m;
    }
private:
    // Dreadnoughts: the loyalist's own rig (CLAVICLE_leg_L), the Helbrute's (CLAVICLE_legs_L) and
    // the loyalist mesh on the Helbrute's rig. Hips hang from leg clavicles, no Marine rig has those.
    // Torso, arms and legs are required; hands, feet, turrets and rack are whatever the mesh maps.
    // Returns the first missing required node, or empty.
    std::string walker(std::span<const Matrix> locals) {
        const auto usable=[&](const std::string& name)->std::optional<size_t>{const auto i=find(name);return i&&mapping[*i]>=0&&descendant(*i,centre)?i:std::nullopt;};
        const auto first=[&](std::initializer_list<std::string> choices)->std::optional<size_t>{for(const auto& name:choices)if(const auto i=usable(name))return i;return {};};
        const auto optional=[&](std::optional<size_t> i){if(i&&std::ranges::none_of(handles,[&](const Handle& h){return h.bone==*i;}))handles.push_back({*i,*i,-1,false,false,{},true});};
        for(const char* name:{"CENTRE","BACKdown","BACKup","ARM1L","ARM2L","ARM1R","ARM2R","LEG1L","LEG2L","LEG1R","LEG2R"}) {
            const auto i=usable(name);if(!i)return name;
            handles.push_back({*i,*i==centre?find("BACKmiddle").value_or(*i):*i});
        }
        // Only bones that carry mesh, or whose children do. HEAD, HAMMER, HANDL/R and FOOT1/FOOT2 are bare
        // helpers on both models, and the loyalist's R_hand sits at the muzzle, off the barrels' axis:
        // the right forearm carries the gun. The Helbrute's NECK holds its front plate and pilot.
        if(usable("Plate"))optional(usable("NECK"));
        for(const char* name:{"Pilot_head","L_turret_base","R_turret_base","add_up1_C","machinegun_big","ARM_jaw_1","ARM_jaw_2","ARM_jaw_3","ARM_jaw_4"})optional(usable(name));
        const auto fist=first({"L_hand","HUMMER_ADD"});optional(fist);
        wrists={fist?fist:usable("ARM2L"),usable("ARM2R")};
        for(const std::string s:{"L","R"}) {
            optional(first({"FOOT1"+s+"_base","FOOT1"+s+"_front_side"}));
            optional(first({"FOOT2"+s+"_front","FOOT2"+s+"_front_side"}));
            for(const char* toe:{"_left_side","_right_side","_back_side"})optional(usable("FOOT2"+s+toe));
        }
        if(fist)for(int digit=1;digit<=5;++digit) {
            auto parent=*fist;float reach{};
            for(int joint=1;joint<=3;++joint) {
                const auto i=usable("L_finger"+std::to_string(digit)+"_"+std::to_string(joint));
                if(!i||parents[*i]!=int32_t(parent))break; // The thumb has two joints.
                handles.push_back({*i,*i,0,true});parent=*i;
                reach+=vr_arm::length(vr_arm::position(locals[*i]));
            }
            finger_length=std::max(finger_length,reach);
        }
        return {};
    }
};
struct Evaluation {bool valid{};float error{};std::string worst,refusal;};
// Instance capacity includes other native attachments; it is not the mapped humanoid's
// bone count (the hangar Marine has 5,927 slots). Bound every index actually read.
// Every mapped bone under CENTRE, read from the native evaluated buffer.
inline bool read_evaluated(const Model& model,size_t count,int32_t slots,const std::function<bool(uint32_t,Matrix&)>& read,
    std::vector<std::optional<Matrix>>& out,std::string& refusal) {
    out.assign(count,std::nullopt);
    if(slots<=0||!read){refusal="evaluated_slots";return false;}
    for(size_t i=0;i<count;++i)if(model.mapping[i]>=0&&model.descendant(i,model.centre)){
        const auto slot=model.mapping[i];Matrix actual{};
        if(slot>=4096||slot>=slots){refusal="evaluated_index:"+model.names[i];return false;}
        if(!read(uint32_t(slot),actual)){refusal="evaluated_read:"+model.names[i];return false;}
        if(!std::ranges::all_of(actual,[](float v){return std::isfinite(v);})){refusal="evaluated_finite:"+model.names[i];return false;}
        out[i]=actual;
    }
    return true;
}
inline float difference(const Matrix& a,const Matrix& b){float e{};for(size_t k=0;k<16;++k)e=std::max(e,std::abs(a[k]-b[k]));return e;}
// Without `driven`, every bone must match the CPU hierarchy of the locals (the normal check).
// With it, bones the engine drives itself are skipped, and every other bone must equal its own
// evaluated parent times its local: the edit landed, without blaming children of driven bones.
inline Evaluation verify_evaluated(const Model& model,std::span<const Matrix> locals,int32_t slots,
    const std::function<bool(uint32_t,Matrix&)>& read,const std::vector<bool>* driven=nullptr) {
    Evaluation result;
    std::vector<Matrix> world;
    if(slots<=0||!read){result.refusal="evaluated_slots";return result;}
    if(!vr_arm::hierarchy(locals,model.parents,model.root,world)){result.refusal="evaluated_hierarchy";return result;}
    if(driven&&driven->size()!=locals.size()){result.refusal="evaluated_driven_size";return result;}
    std::vector<std::optional<Matrix>> evaluated;
    if(!read_evaluated(model,locals.size(),slots,read,evaluated,result.refusal))return result;
    for(size_t i=0;i<locals.size();++i)if(evaluated[i]&&!(driven&&(*driven)[i])){
        auto expected=world[i];
        if(driven){const auto p=model.parents[i];expected=vr_camera::multiply(locals[i],p<0?model.root:evaluated[p]?*evaluated[p]:world[p]);}
        const float error=difference(*evaluated[i],expected);
        if(error>result.error){result.error=error;result.worst=model.names[i];}
    }
    result.valid=result.error<=.005f;
    if(!result.valid)result.refusal="evaluated_mismatch:"+result.worst;
    return result;
}
// Bones whose native world is not their evaluated parent times their local at photo entry:
// physics, IK or constraints applied in the world pass. Entering photo mode mid-animation
// showed hoses, tubes and fingers like this (docs/PHOTO_REQUESTS_2026-11-08.md). Entry is
// allowed only when no body node, nor anything it hangs from, is driven.
inline constexpr size_t MAX_NATIVE_DRIVEN=64;
struct NativeDriven {std::vector<bool> driven;size_t count{};std::string first,refusal;float error{};};
inline NativeDriven native_driven(const Model& model,std::span<const Matrix> locals,int32_t slots,const std::function<bool(uint32_t,Matrix&)>& read) {
    NativeDriven result;result.driven.assign(locals.size(),false);
    std::vector<Matrix> world;std::vector<std::optional<Matrix>> evaluated;
    if(!vr_arm::hierarchy(locals,model.parents,model.root,world)){result.refusal="evaluated_hierarchy";return result;}
    if(!read_evaluated(model,locals.size(),slots,read,evaluated,result.refusal))return result;
    for(size_t i=0;i<locals.size();++i)if(evaluated[i]){
        const auto p=model.parents[i];
        const float error=difference(*evaluated[i],vr_camera::multiply(locals[i],p<0?model.root:evaluated[p]?*evaluated[p]:world[p]));
        if(error>.005f){result.driven[i]=true;++result.count;result.error=std::max(result.error,error);if(result.first.empty())result.first=model.names[i];}
    }
    for(const auto& handle:model.handles)if(!handle.finger&&!handle.weapon&&!handle.optional)
        for(int32_t a=int32_t(handle.bone);a>=0;a=model.parents[a])if(result.driven[a]){result.refusal="native_driven_body:"+model.names[handle.bone];return result;}
    if(result.count>MAX_NATIVE_DRIVEN)result.refusal="native_driven_count";
    return result;
}
// The same model without nodes on (or hanging from) engine-driven bones: their markers would be
// drawn from the locals, away from the rendered mesh, and editing them would not show.
inline Model without_native_driven(Model model,const std::vector<bool>& driven) {
    const auto hangs=[&](size_t bone){for(int32_t a=int32_t(bone);a>=0;a=model.parents[a])if(size_t(a)<driven.size()&&driven[a])return true;return false;};
    std::erase_if(model.handles,[&](const Handle& h){return hangs(h.bone);});
    std::erase_if(model.weapons,[&](const Model::Weapon& w){return hangs(w.bone);});
    return model;
}
// Normalize only changed rotations. Native parents are approximately orthonormal;
// repeatedly multiplying by their transpose would otherwise accumulate round-off.
inline Matrix normalized(Matrix m) {
    Vector x{m[0],m[1],m[2]},y{m[4],m[5],m[6]};
    x=vr_arm::scale(x,1/vr_arm::length(x));y=vr_arm::sub(y,vr_arm::scale(x,vr_arm::dot(x,y)));y=vr_arm::scale(y,1/vr_arm::length(y));
    const auto z=vr_arm::cross(x,y);
    for(int k=0;k<3;++k){m[k]=x[k];m[4+k]=y[k];m[8+k]=z[k];}return m;
}
// Anchored nodes may also lengthen or shorten their bone (parent joint to node) by up to
// this fraction of its starting length. Hand drift inside the dead zone (physical metres)
// along that line leaves the length alone, so twisting a joint doesn't stretch it.
inline constexpr float BONE_LENGTH_RANGE=.3f,BONE_LENGTH_DEAD_ZONE_METRES=.03f;
// Fraction for a hand displacement (world) along the bone from its parent joint, or 0 when the
// bone has no usable length (a joint sitting on its parent).
inline float bone_length_fraction(std::span<const Matrix> world,std::span<const int32_t> parents,size_t bone,Vector displacement,float units) {
    if(bone>=world.size()||parents[bone]<0||!vr_arm::finite(displacement))return 0;
    const auto segment=vr_arm::sub(vr_arm::position(world[bone]),vr_arm::position(world[parents[bone]]));
    const float length=vr_arm::length(segment);if(!(length>1e-4f))return 0;
    const float along=vr_arm::dot(displacement,segment)/length,dead=BONE_LENGTH_DEAD_ZONE_METRES*units;
    const float beyond=std::abs(along)>dead?along-std::copysign(dead,along):0;
    return std::clamp(beyond/length,-BONE_LENGTH_RANGE,BONE_LENGTH_RANGE);
}
inline std::optional<std::vector<Matrix>> move(const Model& m,std::span<const Matrix> before,size_t bone,const Matrix& delta,bool anchored=false,float length=0) {
    if(bone>=before.size()||m.mapping[bone]<0||!m.descendant(bone,m.centre)||!vr_camera::rigid(delta))return {};
    if(!anchored||!std::isfinite(length))length=0;
    length=std::clamp(length,-BONE_LENGTH_RANGE,BONE_LENGTH_RANGE);
    if(delta==vr_camera::IDENTITY&&length==0)return std::vector<Matrix>{before.begin(),before.end()};
    std::vector<Matrix> world;if(!vr_arm::hierarchy(before,m.parents,m.root,world))return {};
    auto motion=delta;
    if(anchored){
        // Rotate about the joint itself, independent of hand position or the
        // initial grab offset. Parallel glove chains receive this same motion.
        const auto pivot=vr_arm::position(world[bone]);
        vr_arm::position(motion,vr_arm::sub(pivot,vr_arm::rotate(pivot,motion)));
        if(motion==vr_camera::IDENTITY&&length==0)return std::vector<Matrix>{before.begin(),before.end()};
    }
    auto out=std::vector<Matrix>{before.begin(),before.end()};
    const auto set_world=[&](size_t i,const Matrix& desired){out[i]=normalized(vr_camera::multiply(desired,vr_camera::inverse(m.parents[i]<0?m.root:world[m.parents[i]])));};
    set_world(bone,vr_camera::multiply(world[bone],motion));
    // Exact attachment, without inverse-roundtrip drift; a length edit scales it along itself.
    if(anchored)vr_arm::position(out[bone],vr_arm::scale(vr_arm::position(before[bone]),1+length));
    // The right glove is a parallel skin chain. Treat its matching joint as part of
    // the same visible node, while leaving unrelated native helpers alone.
    if(auto companion=m.find(m.names[bone]+"_glove");companion&&m.mapping[*companion]>=0&&!m.descendant(*companion,bone)) {
        set_world(*companion,vr_camera::multiply(world[*companion],motion));
        if(length!=0)vr_arm::position(out[*companion],vr_arm::scale(vr_arm::position(out[*companion]),1+length));
    }
    if(!anchored&&(m.names[bone]=="HANDL"||m.names[bone]=="HANDR")) {
        if(auto armour=m.find(m.names[bone]=="HANDL"?"forearm_L":"forearm_R");armour&&m.mapping[*armour]>=0) {
            // Sliding a wrist carries its bracer endpoint; wrist roll leaves bracer rotation alone.
            auto desired=world[*armour];vr_arm::position(desired,vr_arm::add(vr_arm::position(desired),vr_arm::sub(vr_arm::position(vr_camera::multiply(world[bone],delta)),vr_arm::position(world[bone]))));
            const auto offset=vr_arm::rotate(vr_arm::sub(vr_arm::position(desired),vr_arm::position(world[*armour])),vr_camera::inverse(world[m.parents[*armour]]));
            vr_arm::position(out[*armour],vr_arm::add(vr_arm::position(before[*armour]),offset));
        }
    }
    for(const auto& weapon:m.weapons)if(weapon.wrist&&m.descendant(*weapon.wrist,bone)&&!m.descendant(weapon.bone,bone)){
        std::vector<Matrix> after;if(!vr_arm::hierarchy(out,m.parents,m.root,after))return {};
        const auto desired=vr_camera::multiply(vr_camera::multiply(world[weapon.bone],vr_camera::inverse(world[*weapon.wrist])),after[*weapon.wrist]);
        out[weapon.bone]=normalized(vr_camera::multiply(desired,vr_camera::inverse(after[m.parents[weapon.bone]])));
    }
    for(const auto& local:out)if(!vr_camera::rigid(local))return {};
    return out;
}
struct Input {
    bool active{};double seconds{};float units{1};
    Matrix tracking_reference{vr_camera::IDENTITY},room_rig{vr_camera::IDENTITY},viewer_anchor{vr_camera::IDENTITY}; // Diagnostic coordinate receipt.
    std::array<std::optional<Matrix>,2> hands;
    std::optional<Vector> head; // Cyclopean headset centre, in the same world frame as hands.
    std::array<float,2> triggers{};
    bool undo{}; // Logical interact: right B, mirrored by the existing left-handed bindings.
};
struct Routing {std::array<bool,2> consumed{};bool grabbing{};};
struct Marker {Vector point{};float radius{};std::array<float,4> colour{};bool operator==(const Marker&)const=default;};
inline Vector headward_point(Vector point,Vector head,float amount){
    if(!vr_arm::finite(head)||!std::isfinite(amount)||amount<=0)return point;
    const auto ray=vr_arm::sub(head,point);const auto distance=vr_arm::length(ray);
    if(distance<=.000001f)return point;
    // Keep very close handles between their joint and the headset, never beyond it.
    return vr_arm::add(point,vr_arm::scale(ray,std::min(amount,distance*.9f)/distance));
}
class Editor {
public:
    bool begin(Model model,std::vector<Matrix> locals) {
        std::vector<Matrix> world;if(!vr_arm::hierarchy(locals,model.parents,model.root,world))return false;
        end();m_model=std::move(model);m_entry=m_locals=std::move(locals);++m_revision;return true;
    }
    void end(){m_model.reset();m_entry.clear();m_locals.clear();m_history.clear();m_grab.reset();m_armed={};m_pressed={};m_undo_armed=false;m_undo_down=false;m_input={};m_hover={};}
    bool active()const{return m_model.has_value();}
    const Model& model()const{return *m_model;}
    const std::vector<Matrix>& locals()const{return m_locals;}
    uint64_t revision()const{return m_revision;}
    std::optional<size_t> selected()const{return m_grab?std::optional{m_model->handles[m_grab->handle].bone}:std::nullopt;}
    std::optional<size_t> grab_hand()const{return m_grab?std::optional{m_grab->hand}:std::nullopt;}
    bool settings(const Settings& s){if(!s.valid())return false;m_settings=s;return true;}
    Settings settings()const{return m_settings;}
    Vector node_point(const Handle& handle,std::span<const Matrix> world)const{
        const auto point=handle.point(world);
        if(m_grab&&m_model&&handle.bone==m_model->handles[m_grab->handle].bone){
            const auto bias=m_model->anchored(handle)?m_grab->face_bias:vr_arm::rotate(m_grab->face_bias,world[handle.display]);
            return vr_arm::add(point,vr_arm::scale(bias,m_input.units/m_grab->units));
        }
        return m_input.head?headward_point(point,*m_input.head,m_settings.values.values[Settings::FACE_OFFSET]*m_input.units):point;
    }
    Routing input(const Input& in) {
        Routing route;
        const bool valid=in.active&&std::isfinite(in.seconds)&&std::isfinite(in.units)&&in.units>=.01f&&in.units<=100&&
            std::ranges::all_of(in.triggers,[](float v){return std::isfinite(v)&&v>=0&&v<=1;});
        // Photo posing owns both triggers, including while its native pose is unavailable.
        // A failed initialization or a missed node must never turn a grab into a scale preset.
        if(valid)route.consumed={true,true};
        if(!active())return route;
        if(!valid){finish();m_armed={};m_pressed={};m_undo_armed=false;m_undo_down=false;m_hover={};m_input={};return route;}
        m_input=in;
        if(m_input.head&&!vr_arm::finite(*m_input.head))m_input.head.reset();
        for(auto& hand:m_input.hands)if(hand&&!vr_camera::rigid(*hand))hand.reset();
        if(m_grab&&!m_input.hands[m_grab->hand]){finish();m_armed={};m_pressed={};}
        // Undo is deliberately armed by a release after entering/resuming photo mode.
        if(!in.undo){
            if(m_undo_down&&!m_reset_done)undo();m_undo_armed=true;m_undo_down=false;
        }else if(m_undo_armed) {
            if(!m_undo_down){m_undo_started=in.seconds;m_undo_down=true;m_reset_done=false;}
            if(!m_reset_done&&in.seconds-m_undo_started>=1){reset();m_reset_done=true;}
        }
        for(size_t hand=0;hand<2;++hand) {
            const bool held=in.triggers[hand]>.25f;
            const bool press=in.triggers[hand]>=.65f&&!m_pressed[hand]&&m_armed[hand];
            if(!held){m_armed[hand]=true;m_pressed[hand]=false;}
            if(in.triggers[hand]>=.65f)m_pressed[hand]=true;
            m_hover[hand]=m_input.hands[hand]?pick(vr_arm::position(*m_input.hands[hand])):std::nullopt;
            if(m_hover[hand])route.consumed[hand]=true;
            if(m_grab&&m_grab->hand==hand) {
                route.consumed[hand]=true;
                if(!held){finish();continue;}
                route.grabbing=true;
                // Rebuild from grab start, never compound per-frame errors or translations.
                const auto& handle=m_model->handles[m_grab->handle];const bool anchored=m_model->anchored(handle);
                auto from=m_grab->controller,to=*m_input.hands[hand];
                float length{};
                if(anchored){
                    std::vector<Matrix> start;
                    if(vr_arm::hierarchy(m_grab->before,m_model->parents,m_model->root,start))
                        length=bone_length_fraction(start,m_model->parents,handle.bone,vr_arm::sub(vr_arm::position(to),vr_arm::position(from)),m_input.units);
                    vr_arm::position(from,{});vr_arm::position(to,{});
                }
                auto delta=to==from?vr_camera::IDENTITY:normalized(vr_camera::multiply(vr_camera::inverse(from),to));
                // Retain the initial no-snap offset in PLAYER metres when the
                // viewer scale changes, rather than magnifying a world offset.
                if(!anchored&&m_input.units!=m_grab->units){
                    const auto offset=vr_arm::rotate(m_grab->offset,*m_input.hands[hand]);
                    const auto shift=vr_arm::scale(offset,m_input.units/m_grab->units-1);
                    for(int k=0;k<3;++k)delta[12+k]+=shift[k];
                }
                auto next=move(*m_model,m_grab->before,handle.bone,delta,anchored,length);
                if(next&&*next!=m_locals){m_locals=std::move(*next);++m_revision;}
            }else if(press&&m_hover[hand]&&!m_grab) {
                std::vector<Matrix> world;if(!vr_arm::hierarchy(m_locals,m_model->parents,m_model->root,world))continue;
                const auto& handle=m_model->handles[*m_hover[hand]];
                const auto point=node_point(handle,world);auto bias=vr_arm::sub(point,handle.point(world));
                if(!m_model->anchored(handle))bias=vr_arm::rotate(bias,vr_camera::inverse(world[handle.display]));
                // The true handle-to-hand lever includes the visual face offset.
                // Scaling it keeps the shifted grab point fixed in player metres.
                const auto offset=vr_arm::rotate(vr_arm::sub(handle.point(world),vr_arm::position(*m_input.hands[hand])),vr_camera::inverse(*m_input.hands[hand]));
                m_grab=Grab{hand,*m_hover[hand],*m_input.hands[hand],m_locals,in.units,offset,bias};route.consumed[hand]=route.grabbing=true;
            }
        }
        return route;
    }
    std::vector<Marker> markers(std::span<const Matrix> applied)const {
        std::vector<Marker> result;if(!active()||!m_input.active)return result;
        std::vector<Matrix> world;if(!vr_arm::hierarchy(applied,m_model->parents,m_model->root,world))return result;
        const auto& v=m_settings.values.values;
        // Distances are measured in the player's metres using the current viewer
        // scale. Hidden finger nodes also wake the overlay; pointers never do.
        const float reach=v[Settings::OVERLAY_REVEAL]*m_input.units;
        bool nearby=false;
        for(const auto& hand:m_input.hands)if(hand)for(const auto& handle:m_model->handles)
            if(vr_arm::length(vr_arm::sub(vr_arm::position(*hand),node_point(handle,world)))<=reach){nearby=true;break;}
        if(!nearby)return result;
        for(size_t h=0;h<m_model->handles.size();++h) {
            const auto& handle=m_model->handles[h];if(!visible(handle,world)&&(!m_grab||m_grab->handle!=h))continue;
            const bool grabbed=m_grab&&m_grab->handle==h,hovered=m_hover[0]==h||m_hover[1]==h;
            const std::array<float,3> rgb=grabbed?std::array{1.f,.3f,.05f}:hovered?std::array{1.f,.85f,.1f}:handle.weapon?std::array{.2f,1.f,.35f}:handle.bone==m_model->centre?std::array{.9f,.2f,1.f}:std::array{.1f,.8f,1.f};
            result.push_back({node_point(handle,world),v[handle.finger?Settings::FINGER_RADIUS:Settings::RADIUS]*m_input.units,{rgb[0],rgb[1],rgb[2],v[Settings::OPACITY]}});
        }
        for(const auto& hand:m_input.hands)if(hand)result.push_back({vr_arm::position(*hand),.004f*m_input.units,{1,1,1,v[Settings::OPACITY]}});
        return result;
    }
    void undo(){if(m_grab){m_locals=m_grab->before;m_grab.reset();++m_revision;}else if(!m_history.empty()){m_locals=std::move(m_history.back());m_history.pop_back();++m_revision;}m_armed={};}
    void reset(){m_grab.reset();if(m_locals!=m_entry){remember(m_locals);m_locals=m_entry;++m_revision;}m_armed={};}
private:
    struct Grab{size_t hand{},handle{};Matrix controller{};std::vector<Matrix> before;float units{};Vector offset{},face_bias{};};
    void remember(const std::vector<Matrix>& pose){if(m_history.size()==64)m_history.pop_front();m_history.push_back(pose);}
    void finish(){if(m_grab){if(m_locals!=m_grab->before)remember(m_grab->before);m_grab.reset();}}
    bool visible(const Handle& h,std::span<const Matrix> world)const {
        if(!h.finger)return true;
        const auto wrist=m_model->wrists[h.hand?1:0];if(!wrist)return false;
        const auto point=m_input.head?headward_point(vr_arm::position(world[*wrist]),*m_input.head,m_settings.values.values[Settings::FACE_OFFSET]*m_input.units):vr_arm::position(world[*wrist]);
        for(const auto& hand:m_input.hands)if(hand&&vr_arm::length(vr_arm::sub(vr_arm::position(*hand),point))<=m_settings.values.values[Settings::REVEAL]*m_input.units+m_model->finger_length)return true;
        return false;
    }
    std::optional<size_t> pick(Vector point)const {
        std::vector<Matrix> world;if(!vr_arm::hierarchy(m_locals,m_model->parents,m_model->root,world))return {};
        std::optional<size_t> best;float distance=INFINITY;
        for(size_t h=0;h<m_model->handles.size();++h) {
            const auto& handle=m_model->handles[h];if(!visible(handle,world))continue;
            const float d=vr_arm::length(vr_arm::sub(point,node_point(handle,world)))/m_input.units;
            if(d<=m_settings.values.values[handle.finger?Settings::FINGER_PICK:Settings::PICK]&&d<distance){best=h;distance=d;}
        }
        return best;
    }
    Settings m_settings;
    std::optional<Model> m_model;
    std::vector<Matrix> m_entry,m_locals;
    std::deque<std::vector<Matrix>> m_history;
    std::optional<Grab> m_grab;
    std::array<bool,2> m_armed{},m_pressed{};
    std::array<std::optional<size_t>,2> m_hover;
    Input m_input;
    bool m_undo_armed{},m_undo_down{},m_reset_done{};
    double m_undo_started{};
    uint64_t m_revision{};
};
// Caller owns the native lock. Verify every mapped expected local before any write;
// if one write/evaluation fails, restore the entire changed batch and evaluate it again.
struct Transaction{bool committed{},rolled_back{},poisoned{};size_t changed{};};
inline Transaction commit(const Model& model,std::span<const Matrix> expected,std::span<const Matrix> desired,
    const std::function<bool()>& current,const std::function<bool(size_t,Matrix&)>& read,
    const std::function<bool(size_t,const Matrix&)>& write,const std::function<bool(std::span<const Matrix>)>& evaluate,bool synchronize=false) {
    Transaction result;
    if(expected.size()!=model.names.size()||desired.size()!=expected.size()||!current||!read||!write||!evaluate||!current())return result;
    std::vector<size_t> changed;
    for(size_t i=0;i<expected.size();++i) {
        if(!vr_camera::rigid(desired[i]))return result;
        if(model.mapping[i]<0){if(expected[i]!=desired[i])return result;continue;}
        Matrix actual{};if(!read(i,actual)||actual!=expected[i])return result;
        if(expected[i]!=desired[i])changed.push_back(i);
    }
    result.changed=changed.size();if(changed.empty()&&!synchronize){result.committed=true;return result;}
    bool okay=true;for(auto i:changed)if(!write(i,desired[i])){okay=false;break;}
    if(okay&&evaluate(desired)){result.committed=true;return result;}
    bool restored=true;for(auto i:changed)if(!write(i,expected[i]))restored=false;
    result.rolled_back=restored&&evaluate(expected);result.poisoned=!result.rolled_back;return result;
}
}
