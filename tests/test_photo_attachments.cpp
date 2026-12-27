#include "NativePhotoAttachments.h"
#include <chrono>
#include <future>
#include <iostream>
#include <map>
#include <stdexcept>
using namespace vr_photo_attachment;
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
int main(){try{
    for(bool attachment:{false,true}){
        uint32_t dirty=2;unsigned flushes{};
        const auto receipt=vr_arm_cache::resolve(0x20000,[&](uintptr_t p,uint32_t& v){v=p==0x202f0?dirty:0;return true;},
            [&](uintptr_t,uint32_t mask){dirty|=mask;},[&](uintptr_t,uint32_t mask){++flushes;require(mask==0x101,"child flush requests native world and bounds");dirty&=~(mask|2);},true,attachment);
        require(attachment?(receipt.valid&&receipt.resolved&&flushes==1):(!receipt.valid&&flushes==0),"only a separately authenticated attachment can service its own pending animation");
    }
    std::map<uintptr_t,std::vector<uint8_t>> memory;
    for(uintptr_t p=0x10000;p<=0x1c000;p+=0x1000)memory[p].resize(0x600);
    const auto put=[&](uintptr_t address,const auto& value){for(auto& [base,data]:memory)if(address>=base&&address+sizeof(value)<=base+data.size()){std::memcpy(data.data()+address-base,&value,sizeof(value));return;}throw std::runtime_error("fixture write");};
    unsigned reads{};const Read read=[&](uintptr_t address,void* out,size_t size){++reads;for(auto& [base,data]:memory)if(address>=base&&address+size<=base+data.size()){std::memcpy(out,data.data()+address-base,size);return true;}return false;};
    const Owner owner{0x10000,0x11000,0x12000};const uintptr_t actor=0x13000,entity=0x14000,instance=0x15000,props=0x16000,tracker=0x17000,table=0x18000,worlds=0x19000;
    const auto pointer=[&](uintptr_t p,uintptr_t value){put(p,value);};
    pointer(owner.actor+0xd8,owner.instance);pointer(owner.actor+0x38,owner.entity);pointer(owner.actor+0x20,0x1a000);pointer(owner.instance+0x58,0x1a000);
    pointer(actor+0x38,entity);pointer(actor+0xd8,instance);pointer(actor+0x20,props);pointer(instance+0x58,props);
    auto identity=vr_camera::IDENTITY;put(entity+0x98,identity);put(instance+0x340,identity);
    pointer(entity+0x20,tracker);pointer(tracker,table);pointer(table+0x48,0x71000);put(tracker+0xd8,uint64_t(owner.instance)|(uint64_t(2)<<48));
    put(owner.instance+0xa8,int32_t(3));pointer(owner.instance+0xc0,worlds);put(worlds+2*sizeof(Matrix),identity);
    // Every identify() below also checks the lock-free prefilter: it must pass whatever identify() accepts.
    const auto attached=[&]{return maybe_attached(owner,actor,0x70000,0x71000,read);};
    const auto identify_actor=[&]{const auto result=identify(owner,actor,0x70000,0x71000,read);require(!result||attached(),"the prefilter passes every actor identify accepts");return result;};
    const auto binding=identify_actor();require(binding&&binding->bone==2&&binding->instance==instance&&reads<72,"actual bone tracker proves a separate visual instance belongs to the exact Marine");
    bool switched{};const Read replaced=[&](uintptr_t address,void* out,size_t size){const bool ok=read(address,out,size);if(address==instance+0x340&&!switched){switched=true;pointer(actor+0x38,0x1b000);}return ok;};
    require(!identify(owner,actor,0x70000,0x71000,replaced),"mid-read actor replacement rejects an otherwise valid attachment snapshot");pointer(actor+0x38,entity);
    require(!identify(owner,owner.actor,0x70000,0x71000,read),"the Marine itself is not an attachment");
    put(tracker+0xd8,uint64_t(0x1b000)|(uint64_t(2)<<48));require(!identify_actor(),"a neighbouring NPC's attachment never qualifies");require(!attached(),"the prefilter turns away a neighbour's attachment");put(tracker+0xd8,uint64_t(owner.instance)|(uint64_t(2)<<48));
    put(owner.instance+0xa8,int32_t(2));require(!identify_actor(),"bone outside native capacity refuses");put(owner.instance+0xa8,int32_t(3));
    pointer(instance+0x58,0x1b000);require(!identify_actor(),"recycled child geometry refuses");pointer(instance+0x58,props);
    pointer(owner.actor+0xd8,0x1b000);require(!identify_actor(),"replaced Marine refuses");pointer(owner.actor+0xd8,owner.instance);
    auto moved=identity;moved[12]=1;put(entity+0x98,moved);require(!same(*binding,*identify_actor()),"native entity motion invalidates a frozen attachment binding");put(entity+0x98,identity);
    // One SceneTransform parent before the bone tracker, as weapon helpers use.
    pointer(entity+0x20,0x1b000);pointer(0x1b000,0x1c000);pointer(0x1c000+0x48,0x70000);pointer(0x1b000+0xd0,0x1c100);pointer(0x1c100,0x1b200);pointer(0x1b200+0x20,tracker);
    require(identify_actor()&&identify_actor()->links.size()==2,"verified scene parent chains reach the owned bone");
    pointer(0x1c100,entity);require(!identify_actor(),"cycles refuse within the fixed parent walk bound");require(!attached(),"the prefilter's parent walk is bounded too");
    pointer(0x1c100,0x1b200);pointer(0x1c000+0x48,0x72000);require(!identify_actor(),"unknown tracker methods do not establish ownership");
    {   // The hook runs on every job worker for every actor: one that isn't attached must cost no exact
        // (system call) read and must not wait for a worker that is identifying another actor.
        Candidates candidates;unsigned exact_reads{};
        const Read exact=[&](uintptr_t address,void* out,size_t size){++exact_reads;return read(address,out,size);};
        candidates.observe(actor,0x70000,0x71000,read,exact);require(exact_reads==0,"without an owner nothing is read exactly");
        candidates.owner(owner);candidates.observe(actor,0x70000,0x71000,read,exact);
        require(exact_reads==0&&candidates.actors(owner).empty(),"an unattached actor makes no exact read and is not kept");
        pointer(0x1c000+0x48,0x70000);std::future<void> other;bool waited=true;
        const auto absent=[](uintptr_t,void*,size_t){return false;};
        const Read during=[&](uintptr_t address,void* out,size_t size){
            if(!other.valid()){other=std::async(std::launch::async,[&]{candidates.observe(0x90000,0x70000,0x71000,absent,exact);});waited=other.wait_for(std::chrono::seconds(5))!=std::future_status::ready;}
            return read(address,out,size);};
        candidates.observe(actor,0x70000,0x71000,read,during);
        require(other.valid()&&!waited,"another worker's unattached actor does not wait for an identification");
        require(candidates.actors(owner)==std::vector<uintptr_t>{actor},"an attached actor is kept");
        candidates.observe(actor,0x70000,0x71000,read,exact);require(exact_reads==0&&candidates.actors(owner).size()==1,"a kept actor is not identified again");
        auto next=owner;next.instance+=0x10;require(candidates.actors(next).empty(),"another owner sees no candidates");
        candidates.owner(next);require(candidates.actors(owner).empty()&&candidates.actors(next).empty(),"a new owner starts empty");
        // A full list makes room by dropping what has come off, so a weapon picked up late is still seen.
        Candidates full;full.owner(owner);bool on=true;
        const Read any=[&](uintptr_t address,void* out,size_t size){ // Every actor is `actor`, at another address.
            for(size_t i=0;i<=Candidates::LIMIT;++i){const auto at=0x100000+i*0x1000;if(address>=at&&address<at+0x600)return (on||i==Candidates::LIMIT)&&read(actor+(address-at),out,size);}
            return read(address,out,size);};
        const auto late=0x100000+Candidates::LIMIT*0x1000;
        for(size_t i=0;i<Candidates::LIMIT;++i)full.observe(0x100000+i*0x1000,0x70000,0x71000,any,any);
        full.observe(late,0x70000,0x71000,any,any);require(full.actors(owner).size()==Candidates::LIMIT,"the list is bounded");
        on=false;full.observe(late,0x70000,0x71000,any,any);require(full.actors(owner)==std::vector<uintptr_t>{late},"a full list drops actors that have come off");
        pointer(0x1c000+0x48,0x72000);
    }
    {
        const char text[32]="replicated_hgun_bolt_pistol\x01 x";pointer(props+0x48,0x1a100);put(0x1a100,text);
        require(object_name(actor,read)=="replicated_hgun_bolt_pistol","the object name ends at the first character that isn't part of one");
        pointer(props+0x48,0);require(object_name(actor,read).empty(),"no name pointer, no name");
    }
    for(const std::string mode:{"commit","stale","partial","throw","poison"}){
        std::vector<Binding> bindings{*binding,*binding};bindings[1].instance+=0x100;bindings[1].bone=1;
        std::map<uintptr_t,Matrix> roots{{bindings[0].instance,identity},{bindings[1].instance,identity}};
        auto parent=identity;parent[12]=12;unsigned writes{};
        const auto current=[&](const Binding& b,const Matrix& expected){return mode!="stale"&&roots[b.instance]==expected;};
        const auto write=[&](const Binding& b,const Matrix& expected,const Matrix& desired){
            require(roots[b.instance]==expected,"native transform write always compares its expected root");++writes;roots[b.instance]=desired;
            if(mode=="throw"&&writes==2)throw std::runtime_error("native failure after mutation");
            return !((mode=="partial"||mode=="poison")&&writes==2)&&!(mode=="poison"&&writes>2);
        };
        const auto result=apply(bindings,current,[&](const auto&){return std::optional{parent};},write);
        if(mode=="commit"){
            require(result.committed&&result.changed==2&&roots[bindings[0].instance]==parent,"separate native weapon instances travel with evaluated bone parents");
            parent=identity;require(apply(bindings,current,[&](const auto&){return std::optional{parent};},write).committed&&roots[bindings[0].instance]==identity&&bindings[0].applied==identity,"entry bone restores the exact original weapon transform");
        }else if(mode=="stale")require(!result.committed&&writes==0,"stale ownership refuses the whole attachment batch before mutation");
        else if(mode=="poison")require(!result.committed&&result.poisoned,"failed native rollback poisons the attachment batch");
        else require(!result.committed&&!result.poisoned&&roots[bindings[0].instance]==identity&&roots[bindings[1].instance]==identity&&bindings[0].applied==identity,"partial or throwing native writes restore every touched weapon exactly");
    }
    std::cout<<"photo attachments: exact actor/geometry/bone ownership, replacements, scene parents and cycles passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
