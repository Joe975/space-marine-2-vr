// The VR controls page over the pause menu (VrControlsPage.h, ControlsPageRaster.h).
// With a folder as the argument it also writes every image there as a PPM, to look at.
#include "ControlsPageRaster.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>

using namespace vr_controls_page;
namespace {
void require(bool ok,const std::string& message) { if(!ok) throw std::runtime_error(message); }
using Press=Input::Press;
constexpr Press NOTHING{},CLICK{true,true},BUTTON{false,true};

void opening_and_closing() {
    Input input;
    require(!input.update(true,CLICK) && !input.open(),"a click already down when the menu came up opens nothing");
    require(!input.update(true,NOTHING) && input.update(true,CLICK) && input.open(),"a fresh stick click opens the page");
    require(input.update(true,CLICK) && input.open(),"holding the click keeps it open");
    require(input.update(true,NOTHING) && input.open(),"the page stays after the click is released, and still owns the controllers");
    require(input.update(true,BUTTON) && !input.open(),"any button closes it");
    require(input.update(true,BUTTON) && !input.open(),"that press stays with the page while it is held");
    require(input.update(true,NOTHING),"its release too");
    require(!input.update(true,NOTHING) && !input.update(true,BUTTON),"then the menu hears buttons again");
    input.update(true,NOTHING);input.update(true,CLICK);input.update(true,NOTHING);
    require(input.update(true,CLICK) && !input.open(),"a second click closes it");
    require(input.update(true,CLICK) && !input.open(),"and doesn't open it again while held");
}
void only_on_the_pause_menu() {
    Input input;input.update(false,NOTHING);
    require(!input.update(false,CLICK) && !input.open(),"a click on another menu opens nothing");
    require(!input.update(true,CLICK),"nor does that click carry over to the pause menu");
    input.update(true,NOTHING);input.update(true,CLICK);
    require(input.update(false,CLICK) && !input.open(),"the pause ending closes the page but keeps the held button from the game");
    input.update(false,NOTHING);require(!input.update(false,NOTHING),"released, the page is out of the way");
}
void lost_controllers() {
    Input input;input.update(true,NOTHING);input.update(true,CLICK);input.update(true,NOTHING);
    require(input.update(true,std::nullopt) && input.open(),"the page waits while the controllers can't be read");
    require(input.update(true,BUTTON) && input.open(),"a button down when they come back is not a new press");
    input.update(true,NOTHING);require(input.update(true,BUTTON) && !input.open(),"the next press is");
    input.reset();require(!input.open() && !input.update(true,CLICK),"a reset forgets everything");
}
std::string all(const std::vector<Row>& rows) { std::string out;for(const auto& row:rows) out+=row.control+": "+row.does+"\n";return out; }
bool has(const std::vector<Row>& rows,const char* text) { auto s=all(rows);std::erase(s,'~');return s.find(text)!=std::string::npos; }

void words_follow_the_player() {
    std::set<unsigned> seen;
    for(unsigned n=FIRST_PAGE;n<FIRST_PAGE+PAGES;++n) {const auto v=layout(n);require(v && page(*v)==n,"each page number round trips");seen.insert(n);}
    require(seen.size()==PAGES && !layout(NONE) && !layout(STRIP) && !layout(FIRST_PAGE+PAGES),"the strip and unknown numbers are not pages");
    const auto index=words({});
    require(has(index.hands[0],"Stick: Walk") && has(index.hands[0],"Right: stim") && has(index.hands[0],"B: Pause") && has(index.hands[1],"A: Dodge") &&
        has(index.hands[1],"hold: use or pick up") && has(index.hands[1],"hold: detonate melta") && has(index.moves,"Punch: Your left fist") && has(index.moves,"ends the combo"),"Index, right-handed");
    const auto touch=words({true});
    require(has(touch.hands[0],"X: Class ability") && has(touch.hands[0],"Y: Pause") && has(touch.hands[0],"With Y, held 1 s: recenter") && has(touch.hands[1],"up: stim") &&
        !has(touch.hands[0],"Pad") && !has(touch.hands[1],"Pad"),"Touch has X and Y on the left, stim on the stick and no pads");
    const auto left=words({false,true});
    require(has(left.hands[0],"Stick: Turn") && has(left.hands[0],"Trigger: Fire") && has(left.hands[1],"Stick: Walk") && has(left.hands[1],"B: Pause") &&
        has(left.moves,"hold left B") && has(left.moves,"right forearm") && has(left.moves,"right fist"),"left-handed swaps the hands");
    const auto left_touch=words({true,true});
    require(has(left_touch.hands[0],"X: Dodge") && has(left_touch.hands[1],"A: Class ability") && has(left_touch.hands[1],"With B, held 1 s: recenter") && has(left_touch.moves,"hold left Y"),"left-handed Touch names its own buttons");
    const auto kept=words({false,true,true});
    require(has(kept.hands[0],"Stick: Walk") && has(kept.hands[0],"Trigger: Fire") && has(kept.hands[1],"Stick: Turn"),"the sticks can stay put");
    const auto walker=words({false,true,false,true});
    require(has(walker.hands[1],"Trigger: Fire") && has(walker.hands[0],"A: Heal") && has(walker.hands[1],"stomp") && !has(walker.hands[1],"melta"),"the Dreadnought ignores the main hand");
    // The alternative scheme moves sprint, dodge and stim, and nothing else.
    const auto stem=[](const Layout& v){return words(v).device;};
    for(const bool touch_pads:{false,true}) for(const bool lefty:{false,true}) {
        const Layout v{touch_pads,lefty,false,false,true};const auto alt=words(v);
        const auto& support=alt.hands[lefty?1:0];const auto& weapon=alt.hands[lefty?0:1];
        require(has(weapon,"up: sprint - down: dodge") && has(weapon,"Click: finisher, lock"),"the turning stick sprints and dodges, and still finishes");
        require(has(weapon,touch_pads && lefty?"X: Stim":"A: Stim") && !has(weapon,"Dodge") && !has(weapon,"up: stim"),"A is the stim");
        require(has(support,"Stick: Walk") && !has(support,"sprint") && !has(support,"stim"),"the old sprint and stim are not listed");
        require(has(support,touch_pads?"hold click 1 s: scoreboard":"left: scoreboard") && has(support,"Class ability") && has(support,"Pause"),"scoreboard, ability and pause stay");
        require(all(alt.moves)==all(words({touch_pads,lefty}).moves),"the gestures are the same");
        require(alt.device==stem({touch_pads,lefty})+" - alternative controls","the page says which scheme it shows");
        const Layout dreadnought{touch_pads,lefty,false,true,true};
        require(all(words(dreadnought).hands[0])==all(words({touch_pads,lefty,false,true}).hands[0]) && words(dreadnought).device==stem({touch_pads,lefty,false,true}),
            "the Dreadnought has one scheme");
    }
}
void every_image_fits(const char* folder) {
    for(unsigned n=STRIP;n<FIRST_PAGE+PAGES;++n) {
        const auto image=controls_page_raster::draw(n);
        require(image && image->pixels.size()==size_t(image->size.width)*image->size.height,"image "+std::to_string(n)+" is drawn");
        if(folder) {
            std::ofstream out{std::filesystem::path{folder}/("page_"+std::to_string(n)+".ppm"),std::ios::binary};
            out<<"P6\n"<<image->size.width<<' '<<image->size.height<<"\n255\n";
            for(const auto p:image->pixels) {const char rgb[]{char(p>>16),char(p>>8),char(p)};out.write(rgb,3);}
        }
        require(image->fits,"every line of image "+std::to_string(n)+" has room");
        require(std::ranges::count_if(image->pixels,[](uint32_t p){return ((p>>16)&255)>200;})>200,"image "+std::to_string(n)+" has light text on it");
    }
    require(!controls_page_raster::draw(NONE) && !controls_page_raster::draw(FIRST_PAGE+PAGES),"nothing else draws");
}
}
int main(int argc,char** argv) {
    try {
        opening_and_closing();only_on_the_pause_menu();lost_controllers();words_follow_the_player();every_image_fits(argc>1?argv[1]:nullptr);
        std::cout<<"vr_controls_page passed\n";return 0;
    } catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
