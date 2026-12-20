#pragma once
// Structured flatscreen-fallback diagnostic tracker & formatter.
// Always on with zero hot-path overhead during normal stereo: only formats when
// VrFlatFallback enters, shifts blockers, stays stuck (2 s cadence), or exits.
// Setting SM2VR_DIAG_FALLBACK_LOG=1 (launcher "Diagnostic logging" checkbox)
// also logs brief pre-fallback gate changes (rate-limited) and raises the line cap.
#include "OrdinaryStereoRecovery.h"
#include "OwnedStereoReadiness.h"
#include "SceneMode.h"
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace flat_fallback_diag {

using Clock = std::chrono::steady_clock;

struct Snapshot {
    OrdinaryStereoRecovery::Fallback fallback{OrdinaryStereoRecovery::Fallback::none};
    bool menu_active{};
    uint64_t submitted_pairs{};
    uint64_t fallback_frames{};

    OwnedStereoReadiness::Reason readiness{OwnedStereoReadiness::Reason::disabled};
    unsigned readiness_consecutive{};
    uint64_t readiness_blocked{};
    uint64_t readiness_resumes{};

    bool dlss_held{};
    bool foreign_held{};
    int32_t foreign_slot{-1};
    uint64_t foreign_holds{};

    bool bloom_suspended{};
    bool bloom_stopped{};
    bool bloom_transition{};
    bool bloom_cutscene{};
    bool bloom_renewing{};
    uint64_t bloom_episodes{};
    uint64_t bloom_refused_attempts{};
    uint32_t bloom_probe_diff{};
    uint32_t pair_generation{};
    uint32_t pair_cap{};

    bool cinematic_available{};
    bool cinematic_scripted{};
    bool cinematic_paused{};
    scene_mode::Mode scene_mode{scene_mode::Mode::unavailable};
    uint32_t scene_mask{};
    uint32_t scene_unknown_bits{};

    bool rearm_pending{};
    uint64_t rearms{};
    uint64_t cold_restarts{};
    bool producer_armed{};
    bool producer_stopped{};
    bool producer_suspended{};

    std::string xr_summary{"unknown"};
};

// Compact, single-token summary of VrSession::status() for structured logs.
inline std::string summarize_xr_status(std::string_view status) {
    if (status.empty()) return "none";
    const auto state_pos = status.find("session state=");
    std::string state_part;
    if (state_pos != std::string_view::npos) {
        size_t p = state_pos + 14;
        while (p < status.size() && status[p] >= '0' && status[p] <= '9') state_part.push_back(status[p++]);
    }
    if (status.find("tracking active") != std::string_view::npos)
        return state_part.empty() ? "active" : ("active(state=" + state_part + ")");
    if (status.find("waiting for session readiness") != std::string_view::npos)
        return state_part.empty() ? "waiting_xr" : ("waiting_xr(state=" + state_part + ")");
    if (status.find("not ready") != std::string_view::npos || status.find("unavailable") != std::string_view::npos)
        return "unavailable";
    if (!state_part.empty()) return "state=" + state_part;
    // Sanitize first 24 chars into a single safe token.
    std::string out;
    for (char c : status) {
        if (out.size() >= 24) break;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')
            out.push_back(c);
        else if (c == ' ' && !out.empty() && out.back() != '_')
            out.push_back('_');
    }
    return out.empty() ? "other" : out;
}

inline std::vector<std::string> active_blockers(const Snapshot& s) {
    std::vector<std::string> out;
    if (s.dlss_held) out.emplace_back("dlss_held");
    if (s.foreign_held) {
        out.push_back(s.foreign_slot >= 0 ? ("foreign(slot=" + std::to_string(s.foreign_slot) + ")") : "foreign");
    }
    if (s.rearm_pending) out.emplace_back("rearm_pending");
    if (s.bloom_stopped) out.emplace_back("bloom_stopped");
    else if (s.bloom_suspended) {
        std::ostringstream os;
        os << "bloom_suspended(ep=" << s.bloom_episodes;
        if (s.bloom_transition) os << ",tr=1";
        if (s.bloom_cutscene) os << ",cut=1";
        if (s.bloom_renewing) os << ",ren=1";
        if (s.bloom_probe_diff) os << ",diff=0x" << std::hex << s.bloom_probe_diff << std::dec;
        os << ")";
        out.push_back(os.str());
    }
    if (s.producer_stopped) out.emplace_back("producer_stopped");
    else if (s.producer_suspended && !s.bloom_suspended) out.emplace_back("producer_suspended");
    if (s.readiness != OwnedStereoReadiness::Reason::disabled &&
        s.readiness != OwnedStereoReadiness::Reason::ready &&
        s.readiness != OwnedStereoReadiness::Reason::viewer &&
        s.readiness != OwnedStereoReadiness::Reason::cutscene) {
        out.push_back(std::string("readiness:") + OwnedStereoReadiness::name(s.readiness));
    }
    if (s.scene_mode == scene_mode::Mode::loading || s.scene_mode == scene_mode::Mode::pause_menu ||
        s.scene_mode == scene_mode::Mode::title || s.scene_mode == scene_mode::Mode::unknown) {
        out.push_back(std::string("scene:") + scene_mode::name(s.scene_mode));
    }
    if (s.xr_summary.rfind("waiting_xr", 0) == 0 || s.xr_summary == "unavailable") {
        out.push_back("xr:" + s.xr_summary);
    }
    if (out.empty()) out.emplace_back("none_detected");
    return out;
}

inline std::string join_list(const std::vector<std::string>& items) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) out.push_back(',');
        out += items[i];
    }
    return out;
}

inline std::vector<std::string> diff_cleared(const std::vector<std::string>& before, const std::vector<std::string>& after) {
    std::vector<std::string> cleared;
    for (const auto& b : before) {
        if (b == "none_detected") continue;
        bool still = false;
        for (const auto& a : after) {
            if (a == b) { still = true; break; }
        }
        if (!still) cleared.push_back(b);
    }
    return cleared;
}

class Tracker {
public:
    struct Settings {
        bool verbose{};
        std::chrono::milliseconds stuck_interval{2000};
        std::chrono::milliseconds verbose_stuck_interval{1000};
        std::chrono::milliseconds verbose_gate_min_interval{100};
        uint64_t max_lines{60};
        uint64_t verbose_max_lines{500};
    };

    Tracker() = default;
    explicit Tracker(Settings settings) : m_settings(settings) {}

    void set_verbose(bool enabled) noexcept { m_settings.verbose = enabled; }
    bool verbose() const noexcept { return m_settings.verbose; }
    uint64_t lines_emitted() const noexcept { return m_lines; }
    uint64_t episodes() const noexcept { return m_episodes; }
    bool in_fallback() const noexcept { return m_in_fallback; }

    // Fast path: returns nullopt without formatting when stereo is healthy and
    // verbose gate tracking is off.
    std::optional<std::string> observe(const Snapshot& s, Clock::time_point now) {
        const bool active = s.fallback != OrdinaryStereoRecovery::Fallback::none;
        if (!m_in_fallback && !active && !m_settings.verbose) {
            return std::nullopt;
        }

        const uint64_t cap = m_settings.verbose ? m_settings.verbose_max_lines : m_settings.max_lines;
        const auto stuck_period = m_settings.verbose ? m_settings.verbose_stuck_interval : m_settings.stuck_interval;

        // 1. Entering flat fallback
        if (!m_in_fallback && active) {
            m_in_fallback = true;
            m_entered_at = now;
            m_last_log = now;
            m_last_fallback = s.fallback;
            ++m_episodes;
            m_last_blockers = active_blockers(s);
            m_last_gate_sig = gate_signature(s);
            return emit_if_under_cap("enter", s, 0, m_last_blockers, {}, cap);
        }

        // 2. Exiting flat fallback
        if (m_in_fallback && !active) {
            const auto held_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                now >= m_entered_at ? (now - m_entered_at) : Clock::duration::zero()).count();
            const auto now_blockers = active_blockers(s);
            const auto cleared = diff_cleared(m_last_blockers, now_blockers);
            m_in_fallback = false;
            m_last_fallback = OrdinaryStereoRecovery::Fallback::none;
            m_last_blockers = now_blockers;
            m_last_gate_sig = gate_signature(s);
            m_last_log = now;
            return emit_if_under_cap("exit", s, held_ms, now_blockers, cleared, cap);
        }

        // 3. Remaining in flat fallback: log on blocker/fallback shift or periodic stuck cadence
        if (m_in_fallback && active) {
            const auto held_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                now >= m_entered_at ? (now - m_entered_at) : Clock::duration::zero()).count();
            const auto blockers = active_blockers(s);
            const bool shifted = (s.fallback != m_last_fallback) || (blockers != m_last_blockers);
            if (shifted && (now - m_last_log >= m_settings.verbose_gate_min_interval)) {
                m_last_fallback = s.fallback;
                m_last_blockers = blockers;
                m_last_gate_sig = gate_signature(s);
                m_last_log = now;
                return emit_if_under_cap("shift", s, held_ms, blockers, {}, cap);
            }
            if (now - m_last_log >= stuck_period) {
                m_last_fallback = s.fallback;
                m_last_blockers = blockers;
                m_last_gate_sig = gate_signature(s);
                m_last_log = now;
                return emit_if_under_cap("stuck", s, held_ms, blockers, {}, cap);
            }
            return std::nullopt;
        }

        // 4. Verbose mode outside fallback: catch brief pre-fallback gate hiccups (rate-limited)
        const auto sig = gate_signature(s);
        if (!m_has_gate_sig) {
            m_has_gate_sig = true;
            m_last_gate_sig = sig;
            return std::nullopt;
        }
        if (sig != m_last_gate_sig && (now - m_last_log >= m_settings.verbose_gate_min_interval)) {
            m_last_gate_sig = sig;
            m_last_log = now;
            const auto blockers = active_blockers(s);
            return emit_if_under_cap("gate", s, 0, blockers, {}, cap);
        }
        return std::nullopt;
    }

private:
    struct GateSig {
        uint32_t readiness{};
        bool dlss{};
        bool foreign{};
        bool bloom_susp{};
        bool bloom_stop{};
        uint32_t scene{};
        uint32_t mask{};
        bool rearm{};
        bool menu{};
        bool operator==(const GateSig&) const = default;
    };

    static GateSig gate_signature(const Snapshot& s) noexcept {
        return {
            static_cast<uint32_t>(s.readiness),
            s.dlss_held,
            s.foreign_held,
            s.bloom_suspended,
            s.bloom_stopped,
            static_cast<uint32_t>(s.scene_mode),
            s.scene_mask,
            s.rearm_pending,
            s.menu_active
        };
    }

    std::optional<std::string> emit_if_under_cap(
        const char* event,
        const Snapshot& s,
        int64_t held_ms,
        const std::vector<std::string>& blockers,
        const std::vector<std::string>& cleared,
        uint64_t cap)
    {
        if (m_lines >= cap) {
            if (!m_capped_logged) {
                m_capped_logged = true;
                return "VrFlatFallbackDiag: event=capped lines=" + std::to_string(m_lines) +
                       " episodes=" + std::to_string(m_episodes) +
                       " verbose=" + std::string(m_settings.verbose ? "true" : "false");
            }
            return std::nullopt;
        }
        ++m_lines;
        std::ostringstream os;
        os << "VrFlatFallbackDiag: event=" << event
           << " ep=" << m_episodes
           << " fallback=" << OrdinaryStereoRecovery::name(s.fallback)
           << " held_ms=" << held_ms
           << " frames=" << s.fallback_frames
           << " submitted=" << s.submitted_pairs
           << " blockers=[" << join_list(blockers) << "]";
        if (!cleared.empty()) os << " cleared=[" << join_list(cleared) << "]";
        os << " readiness=" << OwnedStereoReadiness::name(s.readiness)
           << "(c=" << s.readiness_consecutive
           << ",blk=" << s.readiness_blocked
           << ",res=" << s.readiness_resumes << ")"
           << " dlss_held=" << (s.dlss_held ? "true" : "false")
           << " foreign=" << (s.foreign_held ? "true" : "false")
           << "(slot=" << s.foreign_slot << ",holds=" << s.foreign_holds << ")"
           << " bloom=" << (s.bloom_stopped ? "stopped" : (s.bloom_suspended ? "suspended" : "ok"))
           << "(ep=" << s.bloom_episodes
           << ",tr=" << (s.bloom_transition ? 1 : 0)
           << ",cut=" << (s.bloom_cutscene ? 1 : 0)
           << ",ren=" << (s.bloom_renewing ? 1 : 0)
           << ",ref=" << s.bloom_refused_attempts
           << ",diff=0x" << std::hex << s.bloom_probe_diff << std::dec
           << ",gen=" << s.pair_generation << "/" << s.pair_cap << ")"
           << " scene=" << scene_mode::name(s.scene_mode)
           << "(mask=0x" << std::hex << s.scene_mask
           << ",unk=0x" << s.scene_unknown_bits << std::dec
           << ",scr=" << (s.cinematic_scripted ? 1 : 0)
           << ",pau=" << (s.cinematic_paused ? 1 : 0)
           << ",menu=" << (s.menu_active ? 1 : 0) << ")"
           << " rearm=" << (s.rearm_pending ? 1 : 0) << "/" << s.rearms
           << " cold=" << s.cold_restarts
           << " prod=a" << (s.producer_armed ? 1 : 0)
           << "s" << (s.producer_stopped ? 1 : 0)
           << "u" << (s.producer_suspended ? 1 : 0)
           << " xr=" << s.xr_summary;
        return os.str();
    }

    Settings m_settings;
    bool m_in_fallback{};
    bool m_has_gate_sig{};
    bool m_capped_logged{};
    uint64_t m_lines{};
    uint64_t m_episodes{};
    Clock::time_point m_entered_at{};
    Clock::time_point m_last_log{};
    OrdinaryStereoRecovery::Fallback m_last_fallback{OrdinaryStereoRecovery::Fallback::none};
    std::vector<std::string> m_last_blockers;
    GateSig m_last_gate_sig{};
};

} // namespace flat_fallback_diag
