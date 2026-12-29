#pragma once
#include <array>
#include <optional>
#include <string>
#include <vector>

// The VR controls page over the pause menu (docs/PAUSE_CONTROLS_PAGE.md): either stick click opens it,
// any button closes it. Pure state and words; MenuPanelRenderer draws them.
//
// What the panel shows travels to the shader as one number (VrMenuPanel::controls): NONE, the one-line
// strip under the menu, or the page for this player's controllers, hands and role.
namespace vr_controls_page {

inline constexpr unsigned NONE=0,STRIP=1,FIRST_PAGE=2,PAGES=32;

struct Layout {
    bool touch{};       // Touch controllers: X and Y on the left hand, no trackpads.
    bool left_handed{}; // Weapons in the left hand (docs/LEFT_HANDED.md).
    bool keep_sticks{}; // Left-handed, but still walking on the left stick.
    bool walker{};      // The Dreadnought, whose gun is always the right arm.
    bool alternative{}; // The alternative control scheme (VrAltControls.h). The Dreadnought has none.
    bool operator==(const Layout&) const=default;
};
constexpr unsigned page(const Layout& v) { return FIRST_PAGE+(v.touch?1u:0u)+(v.left_handed?2u:0u)+(v.keep_sticks?4u:0u)+(v.walker?8u:0u)+(v.alternative?16u:0u); }
constexpr std::optional<Layout> layout(unsigned controls) {
    if(controls<FIRST_PAGE || controls>=FIRST_PAGE+PAGES) return std::nullopt;
    const unsigned bits=controls-FIRST_PAGE;
    return Layout{bool(bits&1u),bool(bits&2u),bool(bits&4u),bool(bits&8u),bool(bits&16u)};
}

// Words. "~" switches between plain text and the quieter colour used for "click:" and the like.
struct Row { std::string control,does; };
struct Page { std::string device; std::array<std::vector<Row>,2> hands; std::vector<Row> moves; }; // hands: physical left, right.
inline const std::string TITLE="VR CONTROLS",STRIP_TEXT="VR controls: click a stick",CLOSE_TEXT="Press any button to close";

inline Page words(const Layout& v) {
    const bool left=v.left_handed && !v.walker;                     // Weapons in the physical left hand.
    const bool crossed=left && !v.keep_sticks;                      // Turn on the left stick, walk on the right.
    const std::string gun=left?"left":"right",off=left?"right":"left";
    // Touch's left controller says X and Y where Index says A and B.
    const auto a=[&](bool on_left){return std::string{v.touch && on_left?"X":"A"};};
    const auto b=[&](bool on_left){return std::string{v.touch && on_left?"Y":"B"};};
    const std::string use=gun+" "+b(left);
    const bool alt=v.alternative && !v.walker;
    const Row walk{"Stick",alt?(v.touch?"Walk ~- hold click 1 s:~ scoreboard":"Walk"):v.touch?"Walk ~- click:~ sprint\n~Hold click 1 s:~ scoreboard":"Walk ~- click:~ sprint"};
    const std::string click=v.walker?"~Hold click 0.5 s:~ stomp":"~Click:~ finisher, lock ~- hold:~ detonate melta";
    const Row turn{"Stick",std::string{alt?"Turn ~- up:~ sprint ~- down:~ dodge\n":v.touch?"Turn ~- up:~ stim\n":"Turn\n"}+click};
    Page out;out.device=std::string{v.touch?"Touch":"Index"}+(v.walker?" - Dreadnought":left?" - left-handed":" - right-handed")+(alt?" - alternative controls":"");
    // The support hand: aim, ability, pause, stim.
    std::vector<Row> support,weapon;
    support.push_back({"Trigger",v.walker?"Aim":"Aim or zoom ~- pistol out:~ fire"});
    support.push_back({a(!left),v.touch?"Class ability\n~With "+b(!left)+", held 1 s:~ recenter":"Class ability ~- hold 1 s:~ recenter"});
    support.push_back({b(!left),"Pause ~- hold 1 s:~ viewer mode"});
    if(v.walker) support[1].does.replace(0,std::string{"Class ability"}.size(),"Heal");
    if(!v.touch) support.push_back({"Pad press",v.walker?"~Up:~ heal ~- left:~ scoreboard":alt?"~Down:~ swap weapon\n~Up:~ class ability ~- left:~ scoreboard":"~Right:~ stim ~- down:~ swap weapon\n~Up:~ class ability ~- left:~ scoreboard"});
    if(!v.walker) support.push_back({"Grip","~At belt:~ grenade ~- on gun:~ steady aim"});
    // The weapon hand: fire, dodge, use.
    weapon.push_back({"Trigger",v.walker?"Fire":"Fire ~- sword out:~ rev"});
    weapon.push_back({a(left),alt?"Stim":"Dodge"});
    weapon.push_back({b(left),"Reload ~- hold:~ use or pick up"});
    if(!v.touch) weapon.push_back({"Pad press",v.walker?"Stomp":"Grenade or equipment"});
    if(!v.walker) weapon.push_back({"Grip at hip","Swap weapon"});
    auto& left_hand=out.hands[0]=left?weapon:support;auto& right_hand=out.hands[1]=left?support:weapon;
    left_hand.insert(left_hand.begin(),crossed?turn:walk);right_hand.insert(right_hand.begin(),crossed?walk:turn);
    if(v.walker) out.moves={
        {"Punch","Punch forward with your left fist."},
        {"Stomp",v.touch?"Hold the right stick click for half a second.":"Press the right pad, or hold the right stick click."},
        {"Use","Look at it and hold right B."}};
    else out.moves={
        {"Swing your sword","Light attack. Hold the trigger while you swing for a power attack."},
        {"Block","Raise your "+off+" forearm across your face. Lower it to reset."},
        {"Punch","Your "+off+" fist, sword out. After 1 to 3 swings it ends the combo."},
        {"Throw a grenade","Grip at your belt with your "+off+" hand, throw, let go."},
        {"Pick up and use","Look at it and hold "+use+"."},
        {"Steady your aim","Grip the front of your gun with your "+off+" hand."}};
    return out;
}

// Which presses open and close the page, and when the game may hear the controllers again. It owns them
// while it is open, and after it closes until every button is up, so the press that closed it never
// reaches the menu underneath. A button already down when the menu came up counts only once pressed again.
class Input {
public:
    struct Press { bool click{},any{}; }; // click: either stick. any: any button, the clicks included.
    // One poll of a menu. No press: the controllers can't be read. True: the page owns the controllers.
    bool update(bool pause_menu,std::optional<Press> press) {
        if(!pause_menu && m_open) {m_open=false;m_drain=true;}
        if(!press) {m_click=m_any=true;return m_open || m_drain;}
        const bool clicked=press->click && !m_click,pressed=press->any && !m_any;
        m_click=press->click;m_any=press->any;
        if(m_open) {if(pressed || clicked) {m_open=false;m_drain=true;}return true;}
        if(m_drain) {if(!press->any) m_drain=false;return true;}
        if(pause_menu && clicked) m_open=true;
        return m_open;
    }
    bool open() const { return m_open; }
    void reset() { *this={}; }
private:
    bool m_open{},m_drain{},m_click{true},m_any{true};
};
}
