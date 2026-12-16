#pragma once
#include <chrono>
#include <cstdint>
#include <ostream>
#include <string_view>

// Opt-in process-exit diagnostics, not crash recovery. Every record is flushed to
// the OS before the next native boundary; this is not a power-loss durability promise.
// Caller serializes access. Failed diagnostic I/O disables itself and never throws.
class PoseEditBreadcrumbs {
public:
    void output(std::ostream* stream) noexcept { m_stream=stream; }
    void begin(uintptr_t actor,uint64_t generation,std::string_view kind) noexcept {
        if(!m_stream)return;
        ++m_sequence;m_actor=actor;m_generation=generation;mark(kind);
    }
    void mark(std::string_view stage) noexcept {
        if(!m_stream)return;
        try {
            const auto ns=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
            *m_stream << m_sequence << ' ' << ns << ' ' << stage << " actor=" << m_actor << " generation=" << m_generation << '\n';
            m_stream->flush();
            if(!*m_stream)m_stream=nullptr;
        } catch(...) {m_stream=nullptr;}
    }
private:
    std::ostream* m_stream{};
    uint64_t m_sequence{},m_generation{};
    uintptr_t m_actor{};
};
