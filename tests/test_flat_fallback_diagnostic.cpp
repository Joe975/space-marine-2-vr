#include "FlatFallbackDiagnostic.h"
#include <cassert>
#include <iostream>

int main() {
    using namespace flat_fallback_diag;
    using Fallback = OrdinaryStereoRecovery::Fallback;
    using Reason = OwnedStereoReadiness::Reason;

    // 1. XR status summarizer
    assert(summarize_xr_status("OpenXR tracking active; session state=5; queue=own") == "active(state=5)");
    assert(summarize_xr_status("OpenXR runtime: SteamVR/OpenXR; waiting for session readiness epoch=5") == "waiting_xr");
    assert(summarize_xr_status("") == "none");

    // 2. Default (always-on) mode: zero output while stereo is healthy
    Tracker tr;
    const auto t0 = Clock::now();
    Snapshot s{};
    s.fallback = Fallback::none;
    s.readiness = Reason::ready;
    s.producer_armed = true;
    s.scene_mode = scene_mode::Mode::gameplay;
    s.xr_summary = "active(state=5)";
    assert(!tr.observe(s, t0).has_value());
    assert(tr.lines_emitted() == 0);

    // 3. Entering fallback logs all active blockers (e.g. armory foreign view + actor_missing)
    s.fallback = Fallback::waiting;
    s.foreign_held = true;
    s.foreign_slot = 2;
    s.foreign_holds = 1;
    s.readiness = Reason::actor_missing;
    s.submitted_pairs = 1234;
    auto line = tr.observe(s, t0 + std::chrono::milliseconds(500));
    assert(line.has_value());
    assert(line->find("event=enter") != std::string::npos);
    assert(line->find("fallback=waiting") != std::string::npos);
    assert(line->find("foreign(slot=2)") != std::string::npos);
    assert(line->find("readiness:actor_missing") != std::string::npos);
    assert(tr.episodes() == 1 && tr.in_fallback());

    // 4. Before 2 s stuck cadence with unchanged blockers -> silent
    assert(!tr.observe(s, t0 + std::chrono::milliseconds(1200)).has_value());

    // 5. Blocker shift (foreign view clears, bloom suspends) -> emits event=shift immediately
    s.foreign_held = false;
    s.bloom_suspended = true;
    s.bloom_transition = true;
    s.bloom_episodes = 2;
    s.bloom_probe_diff = 0x14;
    s.fallback = Fallback::suspended;
    line = tr.observe(s, t0 + std::chrono::milliseconds(1500));
    assert(line.has_value());
    assert(line->find("event=shift") != std::string::npos);
    assert(line->find("bloom_suspended(ep=2,tr=1,diff=0x14)") != std::string::npos);

    // 6. Still stuck after 2 s -> emits event=stuck with held_ms
    line = tr.observe(s, t0 + std::chrono::milliseconds(3600));
    assert(line.has_value());
    assert(line->find("event=stuck") != std::string::npos);
    assert(line->find("held_ms=3100") != std::string::npos);

    // 7. Exit fallback -> emits event=exit with cleared blockers and total held_ms
    s.fallback = Fallback::none;
    s.bloom_suspended = false;
    s.readiness = Reason::ready;
    line = tr.observe(s, t0 + std::chrono::milliseconds(5500));
    assert(line.has_value());
    assert(line->find("event=exit") != std::string::npos);
    assert(line->find("held_ms=5000") != std::string::npos);
    assert(line->find("cleared=[") != std::string::npos);
    assert(line->find("readiness:actor_missing") != std::string::npos);
    assert(!tr.in_fallback());

    // 8. Verbose mode (SM2VR_DIAG_FALLBACK_LOG=1) catches brief pre-fallback gate changes
    Tracker::Settings vs{};
    vs.verbose = true;
    vs.verbose_max_lines = 4;
    Tracker vtr{vs};
    Snapshot g{};
    g.fallback = Fallback::none;
    g.readiness = Reason::ready;
    g.scene_mode = scene_mode::Mode::gameplay;
    assert(!vtr.observe(g, t0).has_value()); // seeds initial signature
    g.dlss_held = true;
    line = vtr.observe(g, t0 + std::chrono::milliseconds(200));
    assert(line.has_value());
    assert(line->find("event=gate") != std::string::npos);
    assert(line->find("dlss_held") != std::string::npos);

    // 9. Session cap emits one capped marker and then stays silent
    for (int i = 1; i <= 6; ++i) {
        g.dlss_held = !g.dlss_held;
        vtr.observe(g, t0 + std::chrono::milliseconds(200 + i * 200));
    }
    assert(vtr.lines_emitted() == 4);
    g.dlss_held = !g.dlss_held;
    assert(!vtr.observe(g, t0 + std::chrono::milliseconds(5000)).has_value());

    std::cout << "flat_fallback_diagnostic_tests passed\n";
    return 0;
}
