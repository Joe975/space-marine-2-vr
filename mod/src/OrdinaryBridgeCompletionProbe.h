#pragma once
#include "EyeTextureCapture.h"
#include "PerformanceTrace.h"

// Read the two bridge fences on the existing OpenXR worker's normal wakes.
// No image lease, additional wake, queue operation, or submission decision.
class OrdinaryBridgeCompletionProbe {
public:
    static OrdinaryBridgeCompletionProbe& get(){
        static auto* probe = new OrdinaryBridgeCompletionProbe;
        return *probe;
    }
    static bool enabled(){
        static const bool requested = []{
            wchar_t value[2]{};
            return GetEnvironmentVariableW(L"SM2VR_DIAG_XR_READY_TIMING",value,2)==1 && value[0]==L'1';
        }();
        return requested && PerformanceTrace::get().probes();
    }
    void offer(const EyeTextureCapture::Image& left,const EyeTextureCapture::Image& right){
        if(!left.fence || !right.fence || !left.fence_value || !right.fence_value ||
           left.metadata.eye!=0 || right.metadata.eye!=1 ||
           left.metadata.render_id!=right.metadata.render_id ||
           left.metadata.tracking_epoch!=right.metadata.tracking_epoch ||
           !left.metadata.native_hud || !right.metadata.native_hud ||
           left.metadata.screen_menu || right.metadata.screen_menu)return;
        std::lock_guard lock{m_mutex};
        if(m_pending)PerformanceTrace::get().record("ordinary_bridge_watch_replaced",PerformanceTrace::now_ms(),0,double(m_pending->render));
        m_pending=Ticket{{left.fence,right.fence},{left.fence_value,right.fence_value},left.metadata.render_id};
    }
    void poll(){
        std::lock_guard lock{m_mutex};
        if(!m_pending)return;
        const auto left=m_pending->fences[0]->GetCompletedValue();
        const auto right=m_pending->fences[1]->GetCompletedValue();
        if(left==UINT64_MAX || right==UINT64_MAX){
            m_pending.reset();
            return;
        }
        if(left<m_pending->values[0] || right<m_pending->values[1])return;
        PerformanceTrace::get().record("ordinary_bridge_worker_ready",PerformanceTrace::now_ms(),0,double(m_pending->render));
        m_pending.reset();
    }
    void reset(){
        std::lock_guard lock{m_mutex};
        m_pending.reset();
    }
private:
    struct Ticket {
        std::array<Microsoft::WRL::ComPtr<ID3D12Fence>,2> fences;
        std::array<uint64_t,2> values;
        uint64_t render;
    };
    std::mutex m_mutex;
    std::optional<Ticket> m_pending;
};
