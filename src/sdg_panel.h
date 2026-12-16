#pragma once
#include "ui.h"
#include <array>
#include <cmath>

// Normalized to the 1037 × 543 front photograph, EN01J fig. 1-2.
// Coordinates refer to the physical controls and their engraved captions.
// The LCD has its own logical 480 × 272 coordinate system (fig. 1-4).
namespace sdg {
struct Face {
    UI& ui;
    Gfx& g;
    Rect body;
    float s;
    static constexpr uint32_t dark = rgba(32,33,32), plastic = rgba(224,221,217);
    static constexpr uint32_t soft = rgba(187,205,223), lit = rgba(186,241,116);
    static constexpr uint32_t white = rgba(255,255,255), black = rgba(0,0,0);
    static constexpr uint32_t green = rgba(5,182,52), yellow = rgba(255,190,0), blue = rgba(0,151,214);

    Rect r(float x,float y,float w=0,float h=0) const {
        return {body.x+x*s,body.y+y*s,w*s,h*s};
    }
    Rect lcd(float x,float y,float w=0,float h=0) const {
        return r(152+x*406/480,167+y*241/272,w*406/480,h*241/272);
    }
    void label(float x,float y,const std::string& t,float size,uint32_t c,int align=1,float maxW=0) {
        float px = s*size;
        if (maxW>0) px *= std::min(1.f,maxW*s/std::max(1.f,g.textWidth(t,px)));
        g.text(r(x,y).center(),t,px,c,align);
    }
    void txt(float x,float y,const std::string& t,float size=17,uint32_t c=white,int align=0,float maxW=0) {
        label(152+x*406/480,167+y*241/272,t,size*.88f,c,align,maxW*406/480);
    }
    void frame() {
        const uint32_t rubber = rgba(94,96,107);
        for (float x : {36.f,1000.f}) {
            g.fillRoundRect(r(x-26,190,52,155),25*s,rgba(67,65,66));
            g.fillRoundRect(r(x-20,192,38,141),18*s,rgba(100,99,103));
        }
        g.fillRoundRect(r(173,30,692,60),16*s,rgba(193,190,190));
        g.fillRoundRect(r(51,61,930,448),48*s,rgba(100,100,103));
        g.fillRoundRect(r(78,102,880,380),24*s,rgba(173,170,168));
        g.fillRoundRect(r(83,107,870,370),21*s,plastic);
        for (int i=0;i<4;++i) {
            auto point = [&](float x,float y) { return r(i%2?1037-x:x,i/2?582-y:y).center(); };
            g.fillPoly({point(40,159),point(40,111),point(49,85),point(69,68),point(95,61),
                        point(177,61),point(302,82),point(302,105),point(103,105),point(80,114),point(74,157)},rubber);
            g.fillPoly({point(44,149),point(50,103),point(74,80),point(176,76),point(282,96),point(100,96),
                        point(75,104),point(62,149)},rgba(126,129,141));
            g.fillRoundRect(r(i%2?743:172,i/2?498:7,122,i/2?31:30),10*s,rgba(139,141,152));
        }
        g.fillRoundRect(r(129,123,134,29),5*s,rgba(194,192,192));
        g.strokeCircle(r(147,137).center(),7*s,1.5f*s,rgba(143,147,158));
        g.polyline({r(139,137).center(),r(144,137).center(),r(146,132).center(),r(150,141).center(),r(152,137).center(),r(155,137).center()},1.4f*s,rgba(223,108,60));
        label(206,137,"SIGLENT",22,rgba(29,65,137),1,97);
        label(264,133,"SDG 1032X",14,dark,0);
        label(264,146,"Function/Arbitrary Waveform Generator",8,dark,0,123);
        g.polyline({r(389,138).center(),r(398,138).center(),r(402,129).center(),r(407,144).center(),r(410,138).center()},1.5f*s,rgba(222,110,78));
        label(442,137,"Easy Pulse",13,rgba(33,61,136));
        label(485,133,"30 MHz",11,dark,0);
        label(485,146,"150 MSa/s",11,dark,0);
        g.fillRoundRect(r(132,157,439,266),8*s,rgba(200,197,194));
        g.fillRoundRect(r(147,163,415,249),5*s,dark);
        g.fillRect(lcd(0,0,480,272),black);
        g.strokeRoundRect(r(579,139,365,309),11*s,1.6f*s,rgba(182,179,178));
        g.fillRoundRect(r(589,151,162,168),8*s,rgba(195,193,191));
        g.fillRoundRect(r(587,330,163,114),8*s,rgba(156,154,153));
        g.fillRoundRect(r(94,218,32,66),3*s,dark);
        g.strokeRect(r(97,221,26,60),3*s,rgba(184,170,155));
        g.fillRect(r(113,226,7,50),rgba(232,226,216));
        g.line(r(110,297).center(),r(110,327).center(),1.4f*s,rubber);
        g.fillConvex({r(110,293).center(),r(107,299).center(),r(113,299).center()},rubber);
        g.fillCircle(r(110,326).center(),3*s,rubber);
        g.polyline({r(103,303).center(),r(103,310).center(),r(110,317).center()},1.5f*s,rubber);
        g.polyline({r(117,300).center(),r(117,305).center(),r(110,312).center()},1.5f*s,rubber);
        g.fillRect(r(115,298,4,4),rubber);
        g.fillCircle(r(103,302).center(),2*s,rubber);
        label(813,266,"Backspace",10,dark);
        auto power = r(111,445).center();
        g.strokeCircle(power,9*s,1.5f*s,rgba(90,89,88));
        g.fillRect(r(107,432,8,8),plastic);
        g.fillRect(r(110,433,2,12),rgba(90,89,88));
        for (int k=0;k<2;++k) {
            float x = k?894:798;
            auto ring = k?rgba(235,209,0):rgba(58,128,14);
            label(k?929:763,362,k?"2":"1",17,dark);
            g.fillRoundRect(r(x-26,321,52,49),10*s,ring);
            const auto c = r(x,406).center();
            g.fillCircle(c,47*s,ring);
            g.fillCircle(c,43*s,rgba(198,195,190));
            g.fillCircle(c,33*s,rgba(179,176,172));
            g.fillRect(r(x-6,378,12,56),rgba(102,94,90));
            g.fillCircle(c,23*s,rgba(80,73,65));
            g.fillCircle(c,20*s,rgba(234,231,225));
            g.fillCircle(c,16*s,rgba(134,128,123));
            g.fillCircle(c,12*s,rgba(247,246,241));
            g.fillCircle(c,5*s,rgba(171,128,76));
            g.fillCircle(c,3*s,rgba(61,50,38));
        }
    }
    bool key(float x,float y,float w,float h,const std::string& t="",uint32_t color=plastic,
             float px=13,const std::string& second="") {
        const auto hit = r(x-w/2-2,y-h/2-3,w+4,h+6);
        const bool over = ui.hotRect(hit), pressed = over && hit.contains(ui.in->pressPos);
        const float d = pressed && ui.in->down ? 2 : 0;
        g.fillRoundRect(r(x-w/2+2,y-h/2-1,w+8,h+6),8*s,rgba(28,26,28,42));
        g.fillRoundRect(r(x-w/2-2,y-h/2-2,w+6,h+5),7*s,rgba(103,99,96));
        g.fillRoundRect(r(x-w/2,y-h/2+d,w,h),6*s,over?mixColor(color,white,.23f):color);
        g.strokeRoundRect(r(x-w/2+1,y-h/2+d+1,w-2,h-2),5*s,s,mixColor(color,white,.48f));
        label(x,y+d-(second.empty()?0:5),t,px,dark,1,w-4);
        if (!second.empty()) label(x,y+d+5,second,px,dark,1,w-4);
        return pressed && ui.in->released;
    }
    void screenTest(int index) {
        constexpr uint32_t colors[]={rgba(0,0,255),rgba(255,0,0),rgba(0,255,0),white,black};
        g.fillRect(lcd(0,0,480,272),colors[index]);
        const auto fg=index==4?white:black;
        txt(0,128,"Screen Test:",18,fg);
        txt(0,157,"Please press '7' key to continue,press '8' key to exit.",18,fg,0,478);
    }
    void keyTest(bool leds,int selected,int count) {
        g.fillRect(lcd(0,0,480,272),black);
        txt(6,8,leds?"LED test: Please press '7' key to continue,press '8' key to exit.":
            "Keytest: Please press '8' key three times to exit.",18,rgba(255,255,0),0,471);
        auto color=[&](int key){return key==selected?blue:white;};
        auto button=[&](int key,float x,float y,float w) {
            const float a=x-w/2, b=x+w/2;
            g.fillConvex({lcd(a+4,y-10).center(),lcd(b-4,y-10).center(),lcd(b,y-6).center(),
                          lcd(b,y+6).center(),lcd(b-4,y+10).center(),lcd(a+4,y+10).center(),
                          lcd(a,y+6).center(),lcd(a,y-6).center()},color(key));
        };
        for (int i=0;i<18;++i) button(i,50+76*(i%3),32+28*(i/3),i<12?36:46);
        button(18,50,201,46); button(19,201,201,46);
        button(22,308,210,46); button(23,394,210,46);
        for (int i=0;i<6;++i) button(i+24,34+81*i,262,46);
        for (int i=0;i<4;++i) {
            float x=i<2?(i?400:305):(i==3?425:280);
            float y=i<2?160:86;
            g.fillConvex({lcd(x,y).center(),lcd(x+(i%2?-25:25),y-18).center(),
                          lcd(x+(i%2?-25:25),y+18).center()},color(i<2?20+i:28+i));
        }
        g.fillCircle(lcd(354,86).center(),31*s,color(32));
        if (!leds) txt(354,86,std::to_string(count),17,rgba(255,0,0),1,55);
    }
    void dial(float rotation) {
        auto c = r(847,205).center();
        g.fillCircle(r(853,208).center(),59*s,rgba(60,54,50,45));
        g.fillCircle(c,57*s,rgba(170,168,166));
        g.fillCircle(c,55*s,rgba(201,199,196));
        g.fillCircle(c,50*s,rgba(228,225,220));
        for (int j=0;j<16;++j) {
            const auto a = rotation+j*.3926991f;
            Vec2 v(std::sin(a),-std::cos(a));
            g.line(c+v*(39*s),c+v*(52*s),4*s,rgba(182,180,175));
            g.line(c+v*(40*s),c+v*(48*s),1.4f*s,white);
        }
        for (int j=-4;j<=4;++j) {
            const auto a = j*.21f;
            g.fillCircle(c+Vec2(std::cos(a),std::sin(a))*(64*s),3*s,rgba(113,113,114));
            g.fillCircle(c+Vec2(-std::cos(a),std::sin(a))*(64*s),3*s,rgba(113,113,114));
        }
    }
};
} // namespace sdg
