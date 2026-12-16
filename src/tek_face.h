#pragma once
#include "ui.h"
#include <array>
#include <cmath>

namespace tek {
// Pixel landmarks in the 720 x 458 front photograph on the cover of
// Tektronix 3GW-30004-6. Crop [58,32]..[662,414]. Only the model plate
// and speed markings vary here. See docs/TBS1052B-panel.md.
struct Face {
    Gfx& g;
    UI& ui;
    Input& in;
    float s, left, top;
    static constexpr auto ink = rgba(41,41,41), plastic = rgba(222,221,213),
        rim = rgba(126,126,119), pale = rgba(247,246,236), dark = rgba(60,61,62),
        yellow = rgba(255,238,139), cyan = rgba(165,224,250), lime = rgba(173,255,96);
    Face(Gfx& gfx,UI& widgets,Input& input,Rect body) : g(gfx),ui(widgets),in(input) {
        s = std::min(body.w/604,body.h/382);
        left = body.center().x-360*s;
        top = body.center().y-223*s;
    }
    Vec2 pt(float x,float y) const { return {left+x*s,top+y*s}; }
    Rect rect(float x,float y,float w,float h) const { return {left+x*s,top+y*s,w*s,h*s}; }
    void slab(float x,float y,float w,float h,float radius,uint32_t color) {
        auto a=pt(x,y), b=pt(x+w,y+h);
        // Snap the four tangencies together on the SDL software rasterizer.
        g.fillRoundRect({std::round(a.x),std::round(a.y),std::round(b.x)-std::round(a.x),
                         std::round(b.y)-std::round(a.y)},std::round(radius*s),color);
    }
    void label(float x,float y,const std::string& text,float size=6,uint32_t color=ink,int align=1) {
        g.text(pt(x,y),text,size*s,color,align);
    }
    void disc(float x,float y,float r,uint32_t c) { g.fillCircle(pt(x,y),r*s,c); }
    void mark(float x,float y,float a,float b,float w,uint32_t c) { g.line(pt(x,y),pt(a,b),w*s,c); }

    void body() {
        const auto blue = rgba(71,112,132);
        for (int i=0;i<2;++i) {
            float x = i?458:229;
            slab(x,39,34,91,3,blue);
            slab(x+2,42,29,85,2,rgba(87,130,152));
            x = i?575:71;
            slab(x,385,74,27,3,rim);
            slab(x+1,388,72,22,3,plastic);
            slab(x+(i?19:28),397,17,16,2,dark);
        }
        g.fillConvex({pt(229,39),pt(265,35),pt(320,33),pt(403,33),pt(459,35),pt(492,39),
                      pt(492,68),pt(229,68)},rgba(93,136,158));
        for (int x : {263,458}) mark(x,36,x,106,.9,blue);
        for (int j=0;j<23;++j) {
            float w=96+j*1.4f;
            mark(360-w,36+j,360+w,36+j,1,withAlpha(pale,32-j));
        }
        label(361,51,"Tektronix",17,blue);
        slab(59,122,602,277,10,rgba(173,173,165));
        slab(60,122,600,274,10,rgba(199,199,192));
        slab(62,123,596,270,9,pale);
        slab(64,125,592,266,9,plastic);
        slab(67,128,586,243,8,rgba(229,228,220));
        slab(80,134,293,20,2,rgba(209,209,202));
        slab(81,135,291,18,2,rgba(223,223,216));
        label(122,144,"Tektronix",10,rgba(38,44,91));
        mark(135,151,142,145,1,rgba(173,76,95));
        label(181,144,"TBS 1052B",8);
        label(251,144,"Digital Oscilloscope",7.7,rim);
        g.fillConvex({pt(327,153),pt(344,135),pt(371,135),pt(371,153)},rgba(67,65,115));
        label(356,141,"50 MHz",5.5,pale);
        label(356,148,"1 GS/s",5.5,pale);
        slab(81,168,291,178,3,rgba(185,184,176));
        slab(83,170,287,174,1,ink);
        slab(84,171,285,172,1,rgba(7,5,10));
        label(218,373,"Enabling Efficiency",9,rim);
        slab(269,362,102,21,1,rgba(155,155,149));
        label(272,369,"Rich set of automated measurements",5,pale,0);
        label(272,376,"and analysis functions",5,pale,0);
        slab(389,367,24,10,0,ink);
        slab(391,369,20,4,0,rgba(8,9,8));
        slab(393,372,16,1.4,0,rim);
        slab(417,131,232,262,5,rgba(211,211,203));
        slab(420,133,227,84,4,plastic);
        for (int i=0;i<9;++i) {
            mark(70,124+i,649,124+i,1,withAlpha(pale,125-i*14));
            mark(68,397-i,650,397-i,1,withAlpha(rim,100-i*11));
        }
        slab(420,219,227,118,3,rgba(204,204,196));
        slab(420,337,227,54,3,rgba(218,218,210));
        for (auto x : {563,606})
            mark(x,219,x,336,1,rgba(235,235,229));
        for (auto box : {rect(420,219,142,8),rect(564,219,41,8),rect(607,219,40,8)})
            g.fillRoundRect(box,s,rgba(155,155,146));
        label(491,223,"Vertical",6.5,pale);
        label(584,223,"Horizontal",5.8,pale);
        label(627,223,"Trigger",6,pale);
        label(452,148,"Multipurpose");
        label(452,205,"Press to Select",5,rim);
        label(627,214,"Hold for Autorange",4.6,rim);
        for (int i=0;i<2;++i) {
            float x = i?526:468;
            auto c = i?cyan:yellow;
            slab(x-3,245,6,66,1,c);
            disc(x,245,14,c);
            disc(x,310,19,c);
            slab(x-14,265,28,20,10,c);
        }
        label(434,234,"Math");
        label(434,299,"Ref");
        label(497,245,"Position");
        label(497,275,"Menu");
        label(497,309,"Scale");
        label(585,231,"Position",5.3);
        label(585,261,"Push to Set Zero",4.5,rim);
        label(585,290,"Scale",5.5);
        label(628,232,"Hold for View",4.8,rim);
        label(628,261,"Level",5.7);
        label(628,293,"Push to Set 50%",4.6,rim);
        label(521,341,"300 V     CAT II",5.4,rim);
        label(585,347,"Ext Trig",5.7);
        label(627,342,"PROBE COMP",5.2);
        label(627,348,"~5 V @ 1 kHz",4.4,rim);
        for (int y : {355,372}) {
            disc(626,y,3,rim);
            mark(624,y+6,626,y,2.3,dark);
            mark(625,y+6,627,y,1,pale);
        }
        for (int i=0;i<3;++i) {
            float x = i==0?468:i==1?526:584;
            if (i<2) disc(x,365,16.5,i?cyan:yellow);
            disc(x-1,367,11.6,rim);
            disc(x,365,11.1,dark);
            disc(x,365,10.2,pale);
            disc(x,365,9.1,rgba(166,163,152));
            disc(x,365,8,ink);
            disc(x,365,6.8,rgba(103,98,86));
            disc(x,365,4.2,rgba(221,211,187));
            disc(x,365,2,ink);
            mark(x-10,364,x-8,364,2,pale);
            mark(x+8,366,x+10,366,2,pale);
            for (int j=-3;j<=3;++j) disc(x+j,356+.09f*j*j,.7,pale);
        }
    }
    bool button(float x,float y,float w,float h,const std::string& name,
                uint32_t color=plastic,const std::string& second="",float size=6,float radius=8) {
        auto hit = rect(x-w/2-1,y-h/2-1,w+2,h+2);
        bool hot = ui.hotRect(hit), pressed = hot && in.down && hit.contains(in.pressPos);
        const bool activated = hot && in.released && hit.contains(in.pressPos);
        float dy = pressed?1:0;
        float r = std::min({radius,w*.5f,h*.5f});
        slab(x-w/2-1,y-h/2-.6f,w+2,h+2,r+1,rgba(97,96,88));
        slab(x-w/2-1.25,y-h/2+2,w+1,h+2,r,withAlpha(ink,55));
        slab(x-w/2,y-h/2,w,h+1,r,ink);
        slab(x-w/2,y-h/2+dy,w,h,r,pressed?rim:mixColor(color,ink,.3f));
        slab(x-w/2+.5,y-h/2+dy,w-1,h-2,r,mixColor(color,pale,hot?.28f:.06f));
        if (!pressed) for (int j=1;j<=4;++j) {
            float y0=y-h/2+h*(.08f+j*.095f);
            mark(x-w*.29f,y0,x+w*.29f,y0,1.4f,withAlpha(pale,88-j*19));
        }
        mark(x-w*.26f,y-h*.38f+dy,x+w*.26f,y-h*.38f+dy,.7,withAlpha(pale,155));
        auto fg = color==dark ? pale : ink;
        label(x,y+dy-(second.empty()?0:3),name,size,fg);
        if (!second.empty()) label(x,y+dy+3,second,size,fg);
        return activated;
    }
    void knob(float x,float y,float radius,double angle,bool active) {
        for (int j=6;j>0;--j) disc(x-j*.65f,y+j,radius+.5f*j,withAlpha(ink,17));
        disc(x-1.2,y+2,radius+1,rgba(157,156,145));
        disc(x,y,radius,rgba(201,200,190));
        disc(x,y,radius*.95f,pale);
        for (int i=0;i<28;++i) {
            const double a = angle+i*6.28318530718/28;
            const float dx=radius*std::sin(a),dy=radius*std::cos(a);
            mark(x+dx*.8f,y+dy*.8f,x+dx*.95f,y+dy*.95f,.85,
                 mixColor(rim,plastic,.42f-.28f*std::cos(a)));
        }
        disc(x,y,radius*.8,rgba(191,190,183));
        disc(x,y-.5,radius*.76,pale);
        disc(x+.25,y,radius*.72,active?rgba(237,236,226):plastic);
        for (int i=0;i<9;++i) disc(x+i*radius*.014f,y-i*radius*.025f,radius*(.69f-i*.042f),withAlpha(pale,21));
    }
};
} // namespace tek
