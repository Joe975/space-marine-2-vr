// The alternative control scheme (VrAltControls.h, docs/ALTERNATIVE_CONTROLS.md), through to the native pad.
// VrSession drives it the same way; tests/test_vr_session.cpp covers that wiring.
#include "VrAltControls.h"
#include <functional>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace std::chrono;
using Sample=VrControllerSample;
void require(bool ok,const std::string& message) { if(!ok) throw std::runtime_error(message); }
constexpr WORD A=XINPUT_GAMEPAD_A,B=XINPUT_GAMEPAD_B,Y=XINPUT_GAMEPAD_Y,LS=XINPUT_GAMEPAD_LEFT_THUMB,
    STIM=XINPUT_GAMEPAD_DPAD_RIGHT,BOARD=XINPUT_GAMEPAD_BACK,SWAP=XINPUT_GAMEPAD_DPAD_DOWN;

struct Rig {
    VrAltControls alt;VrControllerInput input;steady_clock::time_point now{seconds(100)};bool touch{};float turned{};
    explicit Rig(bool enabled=true,bool touch_controllers=false):touch(touch_controllers) { alt.enable(enabled);input.enable(true);play();play(); }
    XINPUT_GAMEPAD send(const Sample& s,int ms=20,bool foreground=true) {
        now+=milliseconds(ms);turned+=input.update(s,0,foreground,now);return input.snapshot(now).pad.Gamepad;
    }
    XINPUT_GAMEPAD play(Sample s={},int ms=20) { s.touch_layout=touch;alt.play(s,now+milliseconds(ms));return send(s,ms); }
    XINPUT_GAMEPAD menu(Sample s={}) { s.touch_layout=touch;s.menu_navigation=true;s.menu_x=s.recenter;s.sprint=s.recenter=s.finisher=false;alt.standard(s);return send(s); }
    XINPUT_GAMEPAD cutscene(Sample s={}) { s.touch_layout=touch;s.cinematic=true;alt.standard(s);return send(s); }
    // Every button sent over this many polls.
    WORD buttons(const Sample& s,int polls) { WORD out{};for(int i=0;i<polls;++i) out|=play(s).wButtons;return out; }
    void rest(int polls=1) { for(int i=0;i<polls;++i) play(); }
};
Sample with(const std::function<void(Sample&)>& f) { Sample s;f(s);return s; }
Sample stick(float x,float y) { return with([=](Sample& s){s.turn_x=x;s.turn_y=y;}); }
Sample walking(Sample s={}) { s.move_y=1;return s; }
const Sample HELD_A=with([](Sample& s){s.confirm=true;}),CLICK=with([](Sample& s){s.sprint=true;});

void sprint() {
    for(bool touch:{false,true}) {
        Rig r{true,touch};
        r.play(walking());
        require(r.play(walking(stick(0,1))).wButtons&LS,"right stick up starts the sprint");
        require(!(r.buttons(walking(stick(0,1)),60)&STIM),"and is no stim, on either controller");
        require(r.play(walking()).wButtons&LS,"it goes on after the stick is let go");
        // The game flips sprint on every new press, so stopping is a gap and one more click.
        require(!(r.play(walking(stick(0,1))).wButtons&LS),"a second push lets the sprint button go");
        const auto presses=[&](Sample s,int polls){int n=0,held=0;bool down=false;for(int i=0;i<polls;++i){const bool on=r.play(s).wButtons&LS;n+=on && !down;held+=on;down=on;}return std::pair{n,held};};
        const auto [clicks,polls]=presses(walking(),50);
        require(clicks==1 && polls>=4 && polls<=6,"and clicks it once for 0.1 s, which is what stops the game's sprint");
        require(r.play(walking(stick(0,1))).wButtons&LS,"the next push sprints again");
        r.play(walking());r.play(walking(stick(0,1)));
        require(!(r.buttons({},20)&LS),"no click once the walking stick is let go: the game has stopped by itself");
        r.play(walking());r.play(walking(stick(0,1)));r.play(walking());r.play(walking(stick(0,1)));
        {Sample fire=walking();fire.fire=1;require(!(r.buttons(fire,20)&LS),"nor once a shot has stopped it");}
        r.play(walking());r.play(walking(stick(0,1)));
        require(!(r.play().wButtons&LS),"letting go of the walking stick ends it");
        require(!(r.play(walking()).wButtons&LS),"and it stays ended");
        require(!(r.buttons(walking(CLICK),20)&LS),"the walking stick's click no longer sprints");
    }
}
void dodge() {
    Rig r;
    auto p=r.play(stick(0,-1));
    require((p.wButtons&A) && p.sThumbLY==-32767 && p.sThumbLX==0,"right stick down with the walking stick at rest dodges backwards");
    require(!(r.buttons(stick(0,-1),40)&LS),"it never sprints");
    require(!(r.play(stick(0,-1)).wButtons&A),"held, native A lets go as the button does (a held A sprints)");
    r.rest();
    Sample side=stick(0,-1);side.move_x=1;p=r.play(side);
    require((p.wButtons&A) && p.sThumbLX==32767 && std::abs(p.sThumbLY)<=1,"with the walking stick over, the dodge goes that way");
    r.rest(30);
    r.play(stick(0,-1));int held=1;while(r.play().wButtons&A) ++held;
    require(held>=4 && held<=6,"a flick shorter than 100 ms still presses A for 100 ms");
    r.play(walking());r.play(walking(stick(0,1)));r.play(walking());
    require(!(r.play(walking(stick(0,-1))).wButtons&LS),"a dodge ends the sprint, as in the standard scheme");
}
void stim_and_old_routes() {
    for(bool touch:{false,true}) {
        Rig r{true,touch};
        const auto p=r.play(HELD_A);
        require((p.wButtons&STIM) && !(p.wButtons&A) && !p.sThumbLY,"A is the stim and not a dodge");
        int held=1;while(r.play().wButtons&STIM) ++held;
        require(held>=7 && held<=9,"a quick press holds it for 150 ms");
        require(r.buttons(HELD_A,50)&STIM,"a second press is a second stim");
        r.rest(10);
        const auto pad=[&](float x,float y){r.play();return r.buttons(with([=](Sample& s){s.utility_press=1;s.utility_x=x;s.utility_y=y;}),3);};
        require(!pad(1,0),"the left trackpad's right side does nothing in play");
        require(pad(0,1)==Y && pad(0,-1)==SWAP && pad(-1,0)==BOARD,"its other sides still do ability, swap and scoreboard");
    }
}
void scoreboard() {
    Rig r{true,true};
    require(!(r.buttons(CLICK,45)&BOARD),"Touch: a short click opens nothing");
    require((r.buttons(CLICK,10)&BOARD) && (r.play(CLICK).wButtons&BOARD),"held for a second it is the scoreboard");
    require(!r.play().wButtons,"until it is let go");
    r.play(walking(stick(0,1)));r.play(walking());r.buttons(walking(CLICK),60);
    require(!(r.play(walking(CLICK)).wButtons&LS),"the scoreboard ends a sprint, as before");
    Rig index;require(!index.buttons(CLICK,80),"Index has its scoreboard on the pad, so the click does nothing");
}
void other_actions() {
    // Everything but the four moved controls reaches the game the same way in both schemes.
    const std::pair<const char*,std::function<void(Sample&)>> same[]{
        {"fire",[](Sample& s){s.fire=1;}},{"aim",[](Sample& s){s.aim=1;}},{"interact",[](Sample& s){s.interact=true;}},
        {"finisher and detonate",[](Sample& s){s.finisher=true;}},{"finisher with the stick tilted",[](Sample& s){s.finisher=true;s.turn_y=.6f;}},
        {"ability",[](Sample& s){s.ability=true;}},{"pause",[](Sample& s){s.menu=true;}},{"grenade",[](Sample& s){s.grenade=1;}},
        {"guard",[](Sample& s){s.guard=true;}},{"throw",[](Sample& s){s.grenade_throw=true;}},{"swing",[](Sample& s){s.swing_melee=true;}},
        {"power swing",[](Sample& s){s.swing_melee=s.swing_power=true;}},{"left push",[](Sample& s){s.left_push=true;}},
        {"draw",[](Sample& s){s.select_primary=true;}},{"salute",[](Sample& s){s.salute=true;}},{"walk",[](Sample& s){s.move_x=.5f;s.move_y=.8f;}},
        {"turn",[](Sample& s){s.turn_x=1;}},{"turn a little off level",[](Sample& s){s.turn_x=-.9f;s.turn_y=.4f;}}};
    for(bool touch:{false,true}) for(const auto& [name,press]:same) {
        Rig standard{false,touch},alternative{true,touch};
        for(int i=0;i<40;++i) {
            const auto s=i<35?with(press):Sample{};
            const auto a=standard.play(s),b=alternative.play(s);
            require(a.wButtons==b.wButtons && a.sThumbLX==b.sThumbLX && a.sThumbLY==b.sThumbLY && a.bLeftTrigger==b.bLeftTrigger && a.bRightTrigger==b.bRightTrigger,
                std::string{name}+" is the same in both schemes");
        }
        require(standard.turned==alternative.turned,std::string{name}+" turns the same");
    }
}
void turning_never_sprints_or_dodges() {
    constexpr WORD VERTICAL=LS|A|STIM;
    for(bool smooth:{false,true}) {
        Rig r;r.input.set_smooth_turn(smooth);
        const auto quiet=[&](std::initializer_list<std::pair<float,float>> path,const char* what){
            for(const auto& [x,y]:path) require(!(r.play(walking(stick(x,y))).wButtons&VERTICAL),what);
            for(int i=0;i<10;++i) require(!(r.play(walking()).wButtons&VERTICAL),what);};
        quiet({{.7f,.7f},{.7f,.72f}},"a diagonal push is not a sprint");
        quiet({{-.7f,-.7f},{-.6f,-.8f}},"nor a dodge");
        quiet({{.3f,0.f},{.8f,.2f},{.7f,.7f},{.4f,.9f},{0.f,1.f},{-.4f,.9f},{0.f,.6f}},"rolling out of a turn to the top");
        quiet({{-.9f,0.f},{-.7f,-.7f},{0.f,-1.f},{.1f,-1.f}},"rolling out of a turn to the bottom");
        quiet({{0.f,.5f},{0.f,.69f},{.1f,.6f}},"a push that doesn't get far enough");
        const float before=r.turned;const auto snaps=r.input.snapshot(r.now).snaps;
        require(r.play(walking(stick(.3f,.95f))).wButtons&LS,"a push up that leans a little is a sprint");
        for(float x:{.6f,.9f,.75f}) r.play(walking(stick(x,.6f)));
        require(r.turned==before && r.input.snapshot(r.now).snaps==snaps,"and never turns, wherever the stick wanders before it is let go");
        r.play(walking());
        for(int i=0;i<10;++i) r.play(walking(stick(1.f,0)));
        require(r.turned>before,"the next sideways push turns");
    }
}
void one_push_is_one_action() {
    Rig r;r.play(walking());
    require(r.play(walking(stick(0,.75f))).wButtons&LS,"past the press point it sprints");
    for(float y:{.65f,.75f,.5f,.8f,.45f,.9f}) require(r.play(walking(stick(0,y))).wButtons&LS,"wavering above the release point doesn't toggle it off");
    r.play(walking(stick(0,.2f)));require(!(r.play(walking(stick(0,.8f))).wButtons&LS),"letting go and pushing again does");
    r.play(walking());
    r.play(walking(stick(0,1)));require(r.play(walking(stick(0,-1))).wButtons&A,"a flick from top to bottom is a dodge");
    Rig f;f.play(walking());
    Sample pressed=walking(stick(0,-.9f));pressed.finisher=true;
    require(!(f.buttons(pressed,10)&A),"a stick tilted by its own click doesn't dodge");
    pressed.finisher=false;require(!(f.buttons(pressed,10)&A),"nor when the click comes up first");
    f.play(walking());require(f.play(walking(stick(0,-.9f))).wButtons&A,"after centring it does");
}
void menus_and_cutscenes() {
    for(bool touch:{false,true}) {
        Rig r{true,touch};
        r.menu();require(r.menu(HELD_A).wButtons==A && r.menu(HELD_A).wButtons==A,"A confirms on a menu, for as long as it is held");
        require(!(r.buttons(HELD_A,20)&(STIM|A)),"the A that closed a menu is neither a stim nor a dodge");
        r.play();require(r.play(HELD_A).wButtons&STIM,"the next press is a stim");
        require(!(r.menu(HELD_A).wButtons&(A|STIM)),"a stim held as a menu opens doesn't confirm");
        r.menu();require(r.menu(HELD_A).wButtons==A,"the next press does");r.menu();
        const auto p=r.menu(stick(0,1));require(p.sThumbRY==32767 && !p.wButtons,"the right stick moves a menu as before");
        for(float y:{1.f,-1.f}) {
            r.menu(stick(0,y));
            require(!(r.buttons(walking(stick(0,y)),20)&(LS|A)),"a stick held through the menu closing does nothing");
            r.play();require(r.play(walking(stick(0,y))).wButtons&(LS|A),"until it is pushed again");
            r.rest(20);
            r.play(stick(0,y));require(r.menu(stick(0,y)).sThumbRY==0,"a push held as a menu opens doesn't move it");
            r.menu();require(r.menu(stick(0,y)).sThumbRY!=0,"the next one does");r.menu();
        }
        r.rest(2);
        r.cutscene();require(r.cutscene(HELD_A).wButtons==A,"A is A in a cutscene");
        require(!(r.buttons(HELD_A,10)&(STIM|A)),"held to its end it is not a stim");
        r.play();r.cutscene();
        require(!(r.cutscene(stick(0,1)).wButtons&(LS|STIM)) && !(r.cutscene(stick(0,-1)).wButtons&A),"the stick does nothing in a cutscene");
        require(!(r.buttons(walking(stick(0,-1)),10)&A),"and a held one doesn't dodge when it ends");
        r.cutscene();require(r.cutscene(with([](Sample& s){s.interact=true;})).wButtons==B,"B still skips it");
    }
    Rig pad;const auto right=with([](Sample& s){s.utility_press=1;s.utility_x=1;});
    pad.menu();require(pad.menu(right).wButtons==STIM,"the trackpad's right side is still D-pad right on a menu");
    require(!(pad.buttons(right,5)&STIM),"but not a stim when the menu closes under it");
}
void interruptions() {
    // Focus lost with something held: nothing happens on return until it is let go (VrControllerInput::Rearm).
    const std::pair<Sample,WORD> each[]{{stick(0,1),LS},{stick(0,-1),A},{HELD_A,STIM}};
    for(const auto& [held,button]:each) {
        Rig r;r.play(walking());r.send({},20,false);
        require(!(r.buttons(walking(held),20)&button),"held when the game comes back, nothing is sent");
        r.play();r.play(walking());require(r.play(walking(held)).wButtons&button,"pressed again after a focus loss it is");
        // Another reader had the controllers (viewer mode).
        r.rest(30);
        r.alt.leave();require(!(r.buttons(walking(held),20)&button),"held when the viewer closes, nothing is sent");
        r.play(walking());require(r.play(walking(held)).wButtons&button,"pressed again after the viewer it is");
    }
    Rig r;r.play(walking());r.play(walking(stick(0,1)));
    require(r.play(walking(stick(0,1)),300).wButtons&LS,"a long frame neither ends the sprint nor toggles it");
    require(r.play(walking(stick(0,1))).wButtons&LS,"with the stick still up");
    Rig d;d.buttons(stick(0,-1),30);
    require(!(d.play(stick(0,-1),300).wButtons&A),"nor does it repeat a dodge");
}
void bad_readings() {
    const float inf=std::numeric_limits<float>::infinity();
    Rig r;r.play(walking());
    for(float v:{std::numeric_limits<float>::quiet_NaN(),inf,-inf}) require(!(r.play(walking(stick(0,v))).wButtons&(LS|A|STIM)),"an unreadable stick is a stick at rest");
}
void standard_is_untouched() {
    VrAltControls off;const auto now=steady_clock::time_point{seconds(5)};
    Sample s;s.confirm=s.sprint=s.finisher=true;s.turn_x=.2f;s.turn_y=1;
    off.play(s,now);off.standard(s);
    require(s.confirm && s.sprint && s.turn_x==.2f && s.turn_y==1 && !s.alternative && !s.stim && !s.scoreboard,"off, a sample passes through as it is");
    Rig index{false},touch{false,true};
    require(index.play(HELD_A).wButtons==A && touch.play(HELD_A).wButtons==A,"standard: A dodges");
    index.play();touch.play();index.play(walking());touch.play(walking());
    require((index.play(walking(CLICK)).wButtons&LS) && (touch.play(walking(CLICK)).wButtons&LS),"standard: the left stick click sprints");
    index.rest();touch.rest();
    require(!index.play(stick(0,1)).wButtons && touch.play(stick(0,1)).wButtons==STIM,"standard: right stick up is a stim on Touch only");
    index.rest(10);touch.rest(10);
    require(!index.play(stick(0,-1)).wButtons && !touch.play(stick(0,-1)).wButtons,"standard: right stick down does nothing");
    require(index.play(with([](Sample& v){v.utility_press=1;v.utility_x=1;})).wButtons==STIM,"standard: left trackpad right is the stim");
}
}
int main() {
    try {
        sprint();dodge();stim_and_old_routes();scoreboard();other_actions();turning_never_sprints_or_dodges();one_push_is_one_action();
        menus_and_cutscenes();interruptions();bad_readings();standard_is_untouched();
        std::cout<<"vr_alt_controls passed\n";return 0;
    } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
