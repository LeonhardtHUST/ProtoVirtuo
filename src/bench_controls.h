#pragma once
#include "ui.h"
#include <cmath>

namespace bench {
// The bezel stays fixed. Only the cap and its legend travel into the recess.
inline float keycap(Gfx& g, Rect face, float radius, uint32_t color, bool hot, bool down) {
    const auto shadow = rgba(15,16,18), light = rgba(255,255,250);
    float bevel = face.h*.075f, travel = down ? 1.6f*bevel : 0;
    // Align adjacent straight edges and quarter circles to the same pixels.
    auto layer = [&](Rect r, float rad, uint32_t fill) {
        float x=std::round(r.x), y=std::round(r.y);
        g.fillRoundRect({x,y,std::round(r.r())-x,std::round(r.b())-y},std::round(rad),fill);
    };
    Rect shade = face.inset(-bevel);
    shade.y += down ? bevel*.4f : bevel*2;
    layer(shade,radius+bevel,withAlpha(shadow,down?32:65));
    Rect socket = face.inset(-bevel);
    socket.h += bevel;
    layer(socket,radius+bevel,mixColor(color,shadow,.74f));
    Rect side = face;
    side.y += bevel*1.55f;
    layer(side,radius,mixColor(color,shadow,.46f));
    face.y += travel;
    auto tint = down ? mixColor(color,shadow,.22f) : mixColor(color,light,hot?.20f:.035f);
    layer(face,radius,mixColor(tint,down?shadow:light,down?.38f:.36f));
    Rect top = face.inset(bevel*.54f);
    top.y += down ? bevel*.48f : bevel*.22f;
    layer(top,radius-bevel*.5f,tint);
    if (!down) {
        // A soft reflection along the shoulder leaves the legend unobstructed.
        float x=face.center().x, y=face.y+bevel;
        g.line({x-face.w*.23f,y},{x+face.w*.23f,y},bevel*.65f,withAlpha(light,90));
    }
    return travel;
}

inline constexpr double revolution=6.283185307179586;

// Choose the gesture on press. The rim follows clockwise screen angles;
// a vertical drag in the center stays usable on small panels.
struct DialDrag {
    bool circular=false, moved=false;
    int previous=0;
    double travel=0, last=0;
    void begin(Vec2 offset, float rim) {
        circular=len(offset)>=rim;
        moved=false;
        previous=0;
        travel=0;
        last=std::atan2(offset.y,offset.x);
    }
    int steps(const Input& in, Vec2 center, float radius, float pitch, int detents) {
        int total;
        if (circular) {
            auto p=in.mouse-center;
            double angle=std::atan2(p.y,p.x);
            if (len(p)>radius*.3f) travel+=std::remainder(angle-last,revolution);
            last=angle;
            total=int(std::round(travel*detents/revolution));
        } else total=int((in.pressPos.y-in.mouse.y)/pitch);
        if (total) moved=true;
        return total;
    }
    int delta(const Input& in, Rect hit, float pitch, int detents) {
        int total=steps(in,hit.center(),hit.w/2,pitch,detents);
        int ticks=total-previous;
        previous=total;
        return ticks;
    }
};

// Encoder angle is independent of the edited value (digit, range or menu).
// Animate wheel detents briefly while keeping drag and reduced motion exact.
struct Rotor {
    double angle=0, lag=0;
    Uint64 changed=0;
    double turn(double delta, bool animate) {
        auto now=SDL_GetTicks();
        double t=std::max(0.,1.-double(now-changed)/95.);
        if (!animate) lag=0;
        if (delta) {
            lag=animate ? lag*t*t+delta : 0;
            changed=now;
            t=1;
            angle=std::remainder(angle+delta,revolution);
        }
        return angle-lag*t*t;
    }
};

// A recessed finger mark breaks the rotational symmetry of the fluting.
inline void dimple(Gfx& g, Vec2 center, float radius, double angle, bool dark, bool pressed) {
    Vec2 p=center+Vec2{float(std::sin(angle)),float(-std::cos(angle))}*(radius*.51f);
    float r=std::max(1.6f,radius*.138f);
    g.fillCircle(p+Vec2{0,r*.25f},r*1.12f,rgba(255,255,255,150));
    g.fillCircle(p,r,rgba(36,36,38));
    g.fillCircle(p+Vec2{0,r*.17f},r*.73f,dark?rgba(218,217,210):rgba(100,99,96));
    if (pressed) {
        g.fillCircle(center,radius,rgba(17,21,25,52));
        g.strokeCircle(center,radius*.94f,std::max(1.4f,radius*.095f),rgba(36,39,42,190));
    }
}
} // namespace bench
