#pragma once
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>
#include "VrControlsPage.h"
#pragma comment(lib,"gdi32.lib")

// Draws the VR controls strip and page (VrControlsPage.h) into plain pixels with GDI, 0x00RRGGBB.
// Positions are in the game's own 1920 x 1080 canvas, at one raster pixel per canvas pixel, so the
// text comes out about as sharp as the menu around it.
namespace controls_page_raster {

struct Size { int width{},height{}; };
struct Box { float x{},y{},width{},height{}; }; // Canvas uv.
inline constexpr Size PAGE_SIZE{1660,890},STRIP_SIZE{900,72};
inline constexpr Box PAGE_BOX{130/1920.f,95/1080.f,1660/1920.f,890/1080.f},STRIP_BOX{510/1920.f,1.01f,900/1920.f,72/1080.f};
struct Image { Size size; std::vector<uint32_t> pixels; bool fits{true}; }; // fits: no line ran out of its space.

class Canvas {
public:
    explicit Canvas(Size size):m_size(size) {
        BITMAPINFO info{};auto& h=info.bmiHeader;h.biSize=sizeof(h);h.biWidth=size.width;h.biHeight=-size.height;h.biPlanes=1;h.biBitCount=32;
        m_dc=CreateCompatibleDC(nullptr);
        if(m_dc) m_bitmap=CreateDIBSection(m_dc,&info,DIB_RGB_COLORS,&m_pixels,nullptr,0);
        if(m_bitmap) {m_old=SelectObject(m_dc,m_bitmap);SetBkMode(m_dc,TRANSPARENT);}
    }
    ~Canvas() { if(m_old) SelectObject(m_dc,m_old);if(m_bitmap) DeleteObject(m_bitmap);if(m_dc) DeleteDC(m_dc); }
    Canvas(const Canvas&)=delete;Canvas& operator=(const Canvas&)=delete;
    bool valid() const { return m_old && m_pixels; }
    void fill(int x,int y,int width,int height,COLORREF colour) {
        const auto old=SelectObject(m_dc,GetStockObject(DC_BRUSH));SetDCBrushColor(m_dc,colour);PatBlt(m_dc,x,y,width,height,PATCOPY);SelectObject(m_dc,old);
    }
    // One line, "~" switching to the quiet colour and back. Returns its width; draws nothing when measuring.
    int line(int x,int y,int height,bool bold,const std::string& text,COLORREF plain,COLORREF quiet,bool draw=true) {
        const auto font=CreateFontW(-height,0,0,0,bold?FW_BOLD:FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,0,0,ANTIALIASED_QUALITY,0,L"Segoe UI");
        const auto old=SelectObject(m_dc,font);bool soft{};int at=x;size_t from{};
        while(from<=text.size()) {
            const auto to=std::min(text.find('~',from),text.size());const auto part=text.substr(from,to-from);SIZE size{};
            if(!part.empty()) {
                GetTextExtentPoint32A(m_dc,part.data(),int(part.size()),&size);
                if(draw) {SetTextColor(m_dc,soft?quiet:plain);TextOutA(m_dc,at,y,part.data(),int(part.size()));}
            }
            at+=size.cx;soft=!soft;from=to+1;
        }
        SelectObject(m_dc,old);DeleteObject(font);
        return at-x;
    }
    // Words wrapped to a width, "\n" for a break. Returns the y below the last line.
    int text(int x,int y,int width,int height,int step,bool bold,const std::string& words,COLORREF plain,COLORREF quiet) {
        size_t from{};
        while(from<=words.size()) {
            const auto end=std::min(words.find('\n',from),words.size());std::string row;size_t at=from;
            const auto flush=[&]{if(line(x,y,height,bold,row,plain,quiet)>width) m_fits=false;y+=step;row.clear();};
            while(at<end) {
                const auto space=std::min(words.find(' ',at),end);const auto word=words.substr(at,space-at);
                const auto longer=row.empty()?word:row+" "+word;
                if(!row.empty() && line(x,y,height,bold,longer,plain,quiet,false)>width) {
                    // Carry the colour over the break: an odd number of switches means the row ended quiet.
                    const bool soft=std::ranges::count(row,'~')%2;flush();row=(soft?"~":"")+word;
                } else row=longer;
                at=space+1;
            }
            flush();from=end+1;
        }
        return y;
    }
    void below(int y,int limit) { if(y>limit) m_fits=false; }
    Image image() {
        GdiFlush();const auto* from=static_cast<const uint32_t*>(m_pixels);
        Image out{m_size,{from,from+size_t(m_size.width)*m_size.height},m_fits};
        for(auto& p:out.pixels) p&=0xffffffu;
        return out;
    }
private:
    Size m_size;HDC m_dc{};HBITMAP m_bitmap{};HGDIOBJ m_old{};void* m_pixels{};bool m_fits{true};
};

inline constexpr COLORREF PAPER=RGB(7,13,18),CARD=RGB(15,27,35),EDGE=RGB(109,90,60),GOLD=RGB(255,194,82),WHITE=RGB(240,247,255),QUIET=RGB(143,166,181);

inline std::optional<Image> draw(unsigned controls) {
    if(controls==vr_controls_page::STRIP) {
        Canvas canvas{STRIP_SIZE};if(!canvas.valid()) return std::nullopt;
        canvas.fill(0,0,STRIP_SIZE.width,STRIP_SIZE.height,PAPER);
        const auto& text=vr_controls_page::STRIP_TEXT;const int width=canvas.line(0,0,40,false,text,GOLD,GOLD,false);
        if(width>STRIP_SIZE.width-40) canvas.below(1,0);
        canvas.line((STRIP_SIZE.width-width)/2,8,40,false,text,GOLD,GOLD);
        return canvas.image();
    }
    const auto layout=vr_controls_page::layout(controls);if(!layout) return std::nullopt;
    const auto words=vr_controls_page::words(*layout);
    Canvas canvas{PAGE_SIZE};if(!canvas.valid()) return std::nullopt;
    constexpr int W=PAGE_SIZE.width,H=PAGE_SIZE.height,MARGIN=44,GAP=44,COLUMN=(W-2*MARGIN-GAP)/2,KEY=170;
    canvas.fill(0,0,W,H,EDGE);canvas.fill(2,2,W-4,H-4,PAPER);
    canvas.line(MARGIN,20,42,true,vr_controls_page::TITLE,GOLD,GOLD);
    const int device=canvas.line(0,0,27,false,words.device,QUIET,QUIET,false);
    canvas.line(W-MARGIN-device,34,27,false,words.device,QUIET,QUIET);
    int bottom{};
    for(int hand=0;hand<2;++hand) {
        const int x=MARGIN+hand*(COLUMN+GAP);int y=88;
        canvas.line(x,y,29,true,hand?"RIGHT HAND":"LEFT HAND",GOLD,GOLD);canvas.fill(x,y+42,COLUMN,2,EDGE);y+=52;
        for(const auto& row:words.hands[hand]) {
            if(canvas.line(x,y,29,true,row.control,WHITE,WHITE)>KEY-10) canvas.below(1,0);
            y=canvas.text(x+KEY,y,COLUMN-KEY,29,38,false,row.does,WHITE,QUIET)+9;
        }
        bottom=std::max(bottom,y);
    }
    // The moves: three cards to a row.
    int y=bottom+6;canvas.line(MARGIN,y,29,true,"MOVES",GOLD,GOLD);canvas.fill(MARGIN,y+42,W-2*MARGIN,2,EDGE);y+=56;
    constexpr int SPACE=16,CARD_WIDTH=(W-2*MARGIN-2*SPACE)/3,CARD_HEIGHT=126;
    for(size_t i=0;i<words.moves.size();++i) {
        const int x=MARGIN+int(i%3)*(CARD_WIDTH+SPACE),top=y+int(i/3)*(CARD_HEIGHT+12);
        canvas.fill(x,top,CARD_WIDTH,CARD_HEIGHT,CARD);canvas.fill(x,top,4,CARD_HEIGHT,GOLD);
        canvas.line(x+18,top+7,28,true,words.moves[i].control,WHITE,WHITE);
        canvas.below(canvas.text(x+18,top+45,CARD_WIDTH-30,26,35,false,words.moves[i].does,WHITE,QUIET),top+CARD_HEIGHT);
        bottom=top+CARD_HEIGHT;
    }
    canvas.below(bottom,H-52);
    canvas.line(MARGIN,H-46,26,false,vr_controls_page::CLOSE_TEXT,QUIET,QUIET);
    return canvas.image();
}
}
