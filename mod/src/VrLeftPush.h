#pragma once
#include "VrBodyFrame.h"
#include <algorithm>
#include <chrono>
#include <deque>
#include <optional>

// Left-arm push: knockback. Joe, 21 Oct evening (20:39): "I don't have knockback ...
// knockback should just be a push with the left arm".
//
// The game has no separate shove/knockback command for this loadout: the gameplay
// controller's melee commands are MeleeLight, the VR held strike (VrSwordPower, D-pad up,
// native LIGHT_HOLD), MeleeParry/Block, CounterAttack (finisher), GunStrike (contextual,
// after a perfect parry/dodge) and Finisher (ssl/actions/action_controller_project.sso,
// ssl/input/keymap_layer_game.sso). The chainsword's knockback attack is the held strike,
// so a push sends that: the caller pulses D-pad up, like a power swing.
//
// A push is a left hand thrust straight out, open hand or closed fist (Joe, 22 Oct: a left
// punch is a push too; this replaces the 20 Oct "a left punch does nothing"). The wrist moves
// at least TRAVEL forward (gaze yaw, measured in room space so a head turn is not a thrust)
// within WINDOW, at least SPEED forward between samples, and ends with the arm out
// (END_FORWARD) at chest height in front of the body. Not a push: a grenade held (the
// grenade owns the grip), the left trigger pulled now or within TRIGGER_QUIET (the pistol),
// the guard raised, or the right wrist moving faster than RIGHT_STILL (both arms flailing; the
// right controller twists along with a left punch, so its virtual blade tip is not used).
// After a push the arm must come back REARM_BACK before another, and COOLDOWN applies.
//
// Combos (28 Dec, docs/MELEE_SCHEMES_2026-12-28.md): the held strike after one, two or three swings is the
// weapon's combo finisher (chainsword: kick, shoulder bash, stomp). Measured in the test room, the game takes
// it 0.30-0.85 s after the last strike starts (VrStrikeChain). So within COMBO of that:
// - an early punch's press waits until CHAIN_DELAY after the strike's start;
// - the sword hand may move (a body turns into a punch), but no faster than the punch (COMBO_RIGHT) over RIGHT_WINDOW.
//   Two October bolter swings threw both arms across the chest, the right 1.6 times as fast: not punches;
// - it works with the bolter out too, as the swings do. A lone punch still needs the sword out.
//
// Joe's evening trace has one clean push, right after the remark (1447.0 s: 0.54 m forward in
// 0.17 s, peak 3.7 m/s, ending 0.63 m out, 0.35 m below the eyes, grip open, right hand still).
//
// When the native strike of the latest swing starts. A strike takes about STRIKE before the next can start, so quick
// swings queue: with presses 0.47 s apart the third starts near 1.1 s, and a finisher at 1.44 s was lost while one at
// 1.50 s was taken. Measured with the chainsword. The queue is short, so the lag is capped.
class VrStrikeChain {
public:
    using Clock=std::chrono::steady_clock;
    static constexpr auto STRIKE=std::chrono::milliseconds(550),MAX_LAG=std::chrono::milliseconds(250);
    void swing(Clock::time_point now) { m_start=m_start?std::clamp<Clock::time_point>(*m_start+STRIKE,now,now+MAX_LAG):now; }
    std::optional<Clock::time_point> start() const { return m_start; }
private:
    std::optional<Clock::time_point> m_start;
};

class VrLeftPush {
public:
    using Clock=std::chrono::steady_clock;
    static constexpr float SPEED=2.0f,TRAVEL=0.30f,END_FORWARD=0.40f,MIN_HEIGHT=-0.75f,MAX_HEIGHT=-0.05f,MIN_LATERAL=-0.6f,MAX_LATERAL=0.3f;
    static constexpr float TRIGGER=0.05f,RIGHT_STILL=1.5f,COMBO_RIGHT=1.0f,REARM_BACK=0.15f;
    static constexpr auto WINDOW=std::chrono::milliseconds(300),TRIGGER_QUIET=std::chrono::milliseconds(300),
        PULSE=std::chrono::milliseconds(140),COOLDOWN=std::chrono::milliseconds(800),
        CHAIN_DELAY=std::chrono::milliseconds(420),COMBO=std::chrono::milliseconds(1000),RIGHT_WINDOW=std::chrono::milliseconds(150);
    struct Snapshot { uint64_t pushes{},combos{}; bool pressed{},ready{}; float forward{},height{},lateral{},travel{},peak{}; };
    struct Input {
        std::optional<vr_camera::Matrix> head,hand; // Raw standing-space matrices.
        float trigger{};                            // Left trigger.
        bool grenade{};                             // A grenade owns the left grip (VrGrenadeThrow).
        float right_speed{};                        // Right wrist speed (VrSwingMelee::Snapshot::wrist_speed).
        bool guard{};                               // VrGuard pose raised.
        bool walker{};
        std::optional<Clock::time_point> strike_at; // VrStrikeChain: may be a little ahead of now.
        bool combo_only{};                          // The bolter is out: only a punch that follows a swing.
        bool busy{};                                // A swing's press is still down, or both hands hold the sword: a thrust now is part of it.
        bool allowed{};                             // Sword or bolter out, focus, armed, gestures on.
    };
    void reset() { m_points.clear();m_right.clear();m_state.pressed=false;m_state.ready=false;m_pulse_from=m_pulse_until={}; }
    Snapshot snapshot() const { return m_state; }
    bool update(const Input& in,Clock::time_point now) {
        if(!in.allowed || !in.head || !in.hand || !vr_camera::rigid(*in.head) || !vr_camera::rigid(*in.hand) || !std::isfinite(in.trigger)) { reset();return false; }
        const auto forward=vr_body::yaw_forward(*in.head);
        if(!forward) { reset();return false; }
        if(in.trigger>TRIGGER) m_trigger_at=now;
        const std::array<float,3> d{(*in.hand)[12]-(*in.head)[12],(*in.hand)[13]-(*in.head)[13],(*in.hand)[14]-(*in.head)[14]};
        if(!m_points.empty() && (now<=m_points.back().time || now-m_points.back().time>std::chrono::milliseconds(100))) m_points.clear();
        m_points.push_back({d,now});
        while(now-m_points.front().time>WINDOW) m_points.pop_front();
        const auto here=vr_body::direction(*forward,d[0],d[1],d[2]);
        m_state.forward=here.forward;m_state.height=here.height;m_state.lateral=here.lateral;
        const auto along=[&](const std::array<float,3>& a,const std::array<float,3>& b){return (a[0]-b[0])*(*forward)[0]+(a[2]-b[2])*(*forward)[1];};
        float travel{},peak{};
        for(size_t i=0;i<m_points.size();++i) {
            travel=(std::max)(travel,along(d,m_points[i].wrist));
            if(i+1<m_points.size()) {
                const float dt=std::chrono::duration<float>(m_points[i+1].time-m_points[i].time).count();
                if(dt>0) peak=(std::max)(peak,along(m_points[i+1].wrist,m_points[i].wrist)/dt);
            }
        }
        m_state.travel=travel;m_state.peak=peak;
        m_right.push_back({in.right_speed,now});
        while(now-m_right.front().second>RIGHT_WINDOW) m_right.pop_front();
        float right_peak{};for(const auto& r:m_right) right_peak=(std::max)(right_peak,r.first);
        const bool combo=!in.walker && in.strike_at && now<=*in.strike_at+COMBO;
        const float reach=in.walker?.32f:END_FORWARD;
        if(here.forward<(in.walker?.22f:END_FORWARD-REARM_BACK)) m_state.ready=true;
        m_state.pressed=now>=m_pulse_from && now<m_pulse_until;
        const bool quiet_trigger=m_trigger_at==Clock::time_point{} || now-m_trigger_at>=TRIGGER_QUIET;
        const bool pose=here.forward>=reach && here.height>=MIN_HEIGHT && here.height<=MAX_HEIGHT && here.lateral>=MIN_LATERAL && here.lateral<=MAX_LATERAL;
        if(m_state.ready && now>=m_cooldown_until && pose && travel>=(in.walker?.22f:TRAVEL) && peak>=(in.walker?1.4f:SPEED) &&
           !in.grenade && (in.walker || (quiet_trigger && (combo?right_peak<=(std::max)(RIGHT_STILL,COMBO_RIGHT*peak):in.right_speed<=RIGHT_STILL) && !in.guard && (combo || !in.combo_only)))) {
            m_state.ready=false;
            if(!in.busy) {
                ++m_state.pushes;if(combo) ++m_state.combos;
                m_pulse_from=combo?(std::max)(now,*in.strike_at+CHAIN_DELAY):now;
                m_pulse_until=m_pulse_from+PULSE;m_cooldown_until=m_pulse_from+COOLDOWN;
                m_state.pressed=now>=m_pulse_from;
            }
        }
        return m_state.pressed;
    }
private:
    struct Point { std::array<float,3> wrist; Clock::time_point time; };
    std::deque<Point> m_points;
    std::deque<std::pair<float,Clock::time_point>> m_right;
    Snapshot m_state;
    Clock::time_point m_pulse_from{},m_pulse_until{},m_cooldown_until{},m_trigger_at{};
};
