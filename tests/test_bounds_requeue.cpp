#include "synthetic_code.h"
#include "NativeArmPoseInvalidation.h"
#include <iostream>
#include <stdexcept>
#include <string>
using namespace vr_bounds_requeue;
namespace {
void require(bool value,const char* why){if(!value)throw std::runtime_error{why};}
// Instance flags the drain and the requeue touch: +0x30 (bounds changed) and +0x2c (listed).
struct Flags {
    uint32_t changed{},listed{};unsigned requeues{};bool clears{true},readable{true};
    Read read(){return [this](uintptr_t address,uint32_t& value){if(!readable)return false;value=address==0x1000+0x30?changed:address==0x1000+0x2c?listed:0;return true;};}
    Requeue requeue(){return [this](uintptr_t instance){require(instance==0x1000,"requeue gets the instance");++requeues;if(clears)listed&=~LISTED;};}
};
constexpr uint32_t ORPHANED_LISTED=0x86011262,DRAINED_LISTED=0x06011262,PENDING=0xd4611220,CLEAR=0xd4611200;
void detector() {
    {Flags f{CLEAR,DRAINED_LISTED};Watch w;
        for(double t=0;t<5000;t+=22)require(!step(w,0x1000,f.read(),f.requeue(),t),"a drained instance is never requeued");
        require(f.requeues==0&&std::string{w.status}=="drained","drained instance status");}
    // Healthy: listed during the frame it changed, drained before the next resolve; also two
    // resolves in one frame. Never long enough to look orphaned.
    {Flags f;Watch w;double t=0;
        for(int frame=0;frame<200;++frame,t+=22){
            f.changed=PENDING;f.listed=ORPHANED_LISTED;step(w,0x1000,f.read(),f.requeue(),t);step(w,0x1000,f.read(),f.requeue(),t+1);
            f.changed=CLEAR;f.listed=DRAINED_LISTED;step(w,0x1000,f.read(),f.requeue(),t+11);}
        require(f.requeues==0,"normal drain cycles never requeue");}
    // Orphaned (the 8 November hangar state): requeue once after ORPHAN_MS, then drained.
    {Flags f{PENDING,ORPHANED_LISTED};Watch w;
        require(!step(w,0x1000,f.read(),f.requeue(),0)&&!step(w,0x1000,f.read(),f.requeue(),ORPHAN_MS-1),"waits ORPHAN_MS before deciding");
        require(step(w,0x1000,f.read(),f.requeue(),ORPHAN_MS)&&f.requeues==1&&w.requeued==1&&!(f.listed&LISTED),"orphan requeued once, listed bit cleared");
        f.changed=CLEAR;require(!step(w,0x1000,f.read(),f.requeue(),ORPHAN_MS+20)&&f.requeues==1,"engine drains after the requeue");}
    // A requeue that leaves the bit set is counted and retried only after RETRY_MS.
    {Flags f{PENDING,ORPHANED_LISTED};f.clears=false;Watch w;
        step(w,0x1000,f.read(),f.requeue(),0);require(!step(w,0x1000,f.read(),f.requeue(),ORPHAN_MS)&&w.failed==1,"failed requeue reported");
        require(!step(w,0x1000,f.read(),f.requeue(),ORPHAN_MS+RETRY_MS-1)&&f.requeues==1,"no retry inside RETRY_MS");
        step(w,0x1000,f.read(),f.requeue(),ORPHAN_MS+RETRY_MS);require(f.requeues==2,"retry after RETRY_MS");}
    {Flags f{PENDING,ORPHANED_LISTED|DRAIN_SKIPS_ENQUEUE};Watch w;step(w,0x1000,f.read(),f.requeue(),0);step(w,0x1000,f.read(),f.requeue(),ORPHAN_MS);
        require(f.requeues==0&&w.refused==1,"the drain's own non-enqueue branch is left alone");}
    {Flags f{PENDING,ORPHANED_LISTED};f.readable=false;Watch w;step(w,0x1000,f.read(),f.requeue(),0);step(w,0x1000,f.read(),f.requeue(),ORPHAN_MS);
        require(f.requeues==0,"unreadable flags never requeue");}
    {Flags f{PENDING,ORPHANED_LISTED};Watch w;step(w,0x1000,f.read(),{},0);require(!step(w,0x1000,f.read(),{},ORPHAN_MS)&&w.failed==1,"no bound enqueue is a reported failure");}
}
// resolve() requeues before invalidating, so the same flush lists the instance again.
void resolve_order() {
    for(const std::string mode:{"orphan","bounds_off","healthy"}) {
        Flags f{PENDING,ORPHANED_LISTED};if(mode=="healthy"){f.changed=CLEAR;f.listed=DRAINED_LISTED;}
        Watch w;double now=0;std::string order;uint32_t dirty=0;
        const vr_arm_cache::ReadWord read=[&](uintptr_t address,uint32_t& value){if(address==0x1000+0x2f0){value=dirty;return true;}return f.read()(address,value);};
        const vr_arm_cache::RequeueOrphan orphan=[&](uintptr_t instance){const bool done=step(w,instance,f.read(),[&](uintptr_t i){order+="q";f.requeue()(i);},now);return done;};
        const auto invalidate=[&](uintptr_t,uint32_t mask){order+="i";dirty|=mask;};
        const auto flush=[&](uintptr_t,uint32_t mask){order+="f";dirty&=~mask;if(!(f.listed&LISTED)){f.listed|=LISTED;order+="L";}};
        vr_arm_cache::resolve(0x1000,read,invalidate,flush,mode!="bounds_off",false,orphan);
        now=ORPHAN_MS;order+="|";
        const auto receipt=vr_arm_cache::resolve(0x1000,read,invalidate,flush,mode!="bounds_off",false,orphan);
        require(receipt.valid,"photo bounds resolution still resolves");
        if(mode=="orphan")require(order=="if|qifL"&&receipt.requeued,"orphan requeued before invalidation; the flush lists it again");
        else require(order.find('q')==std::string::npos&&!receipt.requeued,"no requeue without bounds or for a drained instance");
    }
}
void signature() {
    const auto sig=synthetic_at<17>(0x1d92f20);
    require(matches(0x6ac3e716,sig),"exact native enqueue signature accepted");
    auto bad=sig;bad[5]^=1;require(!matches(0x6ac3e716,bad),"different native enqueue refused");
    require(!matches(0,sig),"unknown build refused");
}
}
int main(){try{detector();resolve_order();signature();std::cout<<"bounds_requeue tests passed\n";return 0;}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
