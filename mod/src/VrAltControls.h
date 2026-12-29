#pragma once
#include <chrono>
#include <cmath>
#include "VrControllerInput.h"

// The alternative control scheme (docs/ALTERNATIVE_CONTROLS.md; SM2VR_ALT_CONTROLS, the app's
// "Alternative control scheme" box). Off by default, and then every sample passes through untouched.
//
// In play the turning stick pushed up is the sprint toggle, pushed down it is the dodge, and the weapon
// hand's A is the stim. This rewrites the sample before anything reads it, so the dodge and sprint rules in
// VrControllerInput and the gun strike window in VrCombatRouting apply to the new controls unchanged:
// confirm means "dodge" and sprint means "sprint toggle" from here on. The old sprint (walking stick click)
// and stim (left trackpad right, Touch right stick up) do nothing in play. Touch's held click is still the
// scoreboard.
//
// Menus and cutscenes keep the standard buttons. So does A in the hub and while the game is paused
// (keep_a): the Battle Barge's small pop-ups want native A, and the mod can't see that one is up.
// A control held while the game goes from one to the other
// waits for its release: the A that closed a menu is not a stim, and a stim held as a menu opens is not a
// confirm. After a stall or a focus loss VrControllerInput's own rules hold (Rearm).
class VrAltControls {
public:
    using Time=std::chrono::steady_clock::time_point;
    // A push counts from PRESS until it falls below RELEASE, and only within about 27 degrees of straight
    // up or down (WEDGE: sideways over vertical). TURN or more sideways first makes it a turn until the
    // stick is centred, so rolling out of a turn never sprints or dodges. A vertical push doesn't turn.
    static constexpr float PRESS=.7f,RELEASE=.4f,WEDGE=.5f,TURN=.5f,CENTRE=.3f;
    // A quick flick still reaches the game (its dodge fires on the release of a short press).
    static constexpr auto DODGE_MIN_HOLD=std::chrono::milliseconds(100);

    void enable(bool value) { *this={};m_enabled=value; }
    bool enabled() const { return m_enabled; }
    // Something else has the controllers (viewer mode): whatever is held when they come back waits.
    void leave() { m_mode=Mode::none; }
    // A menu or a cutscene.
    void standard(VrControllerSample& s) {
        if(!m_enabled) return;
        enter(Mode::standard,s);
        settle(s);
        s.alternative=true;s.scoreboard=s.sprint && !m_wait_click;s.sprint=false;
        if(m_wait_a) s.confirm=false;
        if(m_wait_stick) s.turn_y=0;
    }
    void play(VrControllerSample& s,Time now,bool keep_a=false) {
        if(!m_enabled) return;
        enter(Mode::play,s);
        if(keep_a!=m_keep_a) {m_keep_a=keep_a;m_wait_a=s.confirm;}
        settle(s);
        const float x=std::abs(finite(s.turn_x)),y=finite(s.turn_y),height=std::abs(y);
        const auto pushed=[&]{return height>=PRESS && x<=WEDGE*height;};
        if(centred(s)) m_axis=Axis::none;
        else if(m_wait_stick) m_axis=Axis::turn;
        // Clicking the stick in tilts it: no push starts during a finisher or a held detonate.
        else if(m_axis==Axis::none) {if(s.finisher || x>=TURN) m_axis=Axis::turn;else if(pushed()) m_axis=y>0?Axis::up:Axis::down;}
        // A flick from one end to the other can skip the centre between two samples.
        else if(m_axis!=Axis::turn && (m_axis==Axis::up?y:-y)<RELEASE) m_axis=pushed()?(y>0?Axis::up:Axis::down):Axis::turn;
        const bool down=m_axis==Axis::down;
        if(down && !m_down) m_dodge_until=now+DODGE_MIN_HOLD;
        m_down=down;
        s.alternative=true;
        const bool a=s.confirm && !m_wait_a;
        s.stim=a && !keep_a;
        s.scoreboard=s.sprint && !m_wait_click;
        s.confirm=down || now<m_dodge_until || (a && keep_a);
        s.sprint=m_axis==Axis::up;
        if(m_axis==Axis::up || down) s.turn_x=0;
    }
private:
    enum class Mode {none,standard,play};
    enum class Axis {none,turn,up,down};
    static float finite(float v) { return std::isfinite(v)?v:0.f; }
    static bool centred(const VrControllerSample& s) { return std::abs(finite(s.turn_x))<=CENTRE && std::abs(finite(s.turn_y))<RELEASE; }
    void enter(Mode mode,const VrControllerSample& s) {
        if(mode==m_mode) return;
        m_mode=mode;m_wait_a=s.confirm;m_wait_click=s.sprint;m_wait_stick=!centred(s);
        m_axis=Axis::none;m_down=false;m_dodge_until={};
    }
    void settle(const VrControllerSample& s) {
        m_wait_a=m_wait_a && s.confirm;m_wait_click=m_wait_click && s.sprint;m_wait_stick=m_wait_stick && !centred(s);
    }
    bool m_enabled{},m_wait_a{},m_wait_click{},m_wait_stick{},m_down{},m_keep_a{};
    Mode m_mode{Mode::none};Axis m_axis{Axis::none};Time m_dodge_until{};
};
