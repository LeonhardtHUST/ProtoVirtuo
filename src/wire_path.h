#pragma once

#include "doc.h"

inline bool supportsFreehand(int view) { return view == BB || view == SCH; }

// The starting terminal decides the default. Connecting the other end to
// an instrument must not change a route already drawn from a component.
inline bool defaultFreehand(const PartInst& start) {
    return start.benchInstrument() || start.type == "test_probe" || start.virtualElectrical();
}

// World units (mil). The two terminal positions are exact, even for a
// stationary pointer. An empty result indicates invalid coordinates.
inline std::vector<Vec2> smoothWirePath(const std::vector<Vec2>& samples, float tolerance = 6.f) {
    // Space samples by arc length rather than pointer-event frequency.
    // Capping the intermediate path at 128 keeps the two passes below
    // bounded even for long, noisy gestures. Neither pass moves the ends.
    if (samples.size()<2 || !std::isfinite(tolerance)) return {};
    double length = 0;
    for (size_t i=1; i<samples.size(); ++i) length += dist(samples[i-1],samples[i]);
    if (!std::isfinite(length)) return {};
    if (length<.01) return {samples.front(),samples.back()};
    tolerance = std::max(.01f,tolerance);
    int intervals = int(std::clamp(std::ceil(length/(6*tolerance)),8.,127.));
    std::vector<Vec2> path{samples.front()};
    double covered = 0;
    int next = 1;
    for (size_t i=1; i<samples.size() && next<intervals; ++i) {
        Vec2 a=samples[i-1], b=samples[i];
        double segment = dist(a,b);
        if (segment==0) continue;
        while (next<intervals && next*length/intervals<=covered+segment) {
            float t = float((next*length/intervals-covered)/segment);
            path.push_back(lerp(a,b,t));
            ++next;
        }
        covered += segment;
    }
    path.push_back(samples.back());
    // Low-pass the evenly spaced controls before subdivision. Four
    // binomial passes suppress hand jitter over about 13 screen pixels,
    // while the minimum of eight intervals keeps short arcs recognizable.
    std::vector<Vec2> filtered = path;
    for (int pass=0; pass<4; ++pass) {
        for (size_t i=1; i+1<path.size(); ++i)
            filtered[i] = lerp(path[i],lerp(path[i-1],path[i+1],.5f),.5f);
        path.swap(filtered);
    }
    // Cubic B-spline subdivision. Pin the two end controls so snapping
    // remains exact and the curve stays within the original stroke hull.
    for (int pass=0; pass<2; ++pass) {
        std::vector<Vec2> refined{path.front()};
        refined.reserve(2*path.size()-1);
        for (size_t i=1; i<path.size(); ++i) {
            refined.push_back(lerp(path[i-1],path[i],.5f));
            if (i+1<path.size())
                refined.push_back(lerp(path[i],lerp(path[i-1],path[i+1],.5f),.25f));
        }
        refined.push_back(path.back());
        path.swap(refined);
    }
    // Douglas-Peucker removes redundant samples on long straight runs.
    std::vector<Vec2> result{path.front()};
    auto simplify = [&](auto&& self, size_t a, size_t b) -> void {
        size_t farthest = a;
        float error = tolerance*.04f;
        for (size_t i=a+1; i<b; ++i) {
            float d = distPointSeg(path[i],path[a],path[b]);
            if (d>error) { error=d; farthest=i; }
        }
        if (farthest!=a) {
            self(self,a,farthest);
            self(self,farthest,b);
        } else result.push_back(path[b]);
    };
    simplify(simplify,0,path.size()-1);
    return result;
}

// Changes geometry and style only. The caller owns the transaction, undo,
// and document revision. Returns false for a no-op or unsupported request.
bool setWireFreehand(const Document& doc, Wire& wire, bool freehand);

// A newly connected end takes precedence over earlier leads on that terminal.
bool defaultFreehand(const Document& doc, const WireEnd& end, int view = -1);
void markWireAttached(Document& doc, Wire& wire, int end);

// Two-click and ratsnest connections have no stroke to sample.
inline void initializeWireStyle(Document& doc, Wire& wire) {
    if (!supportsFreehand(wire.view)) return;
    if (defaultFreehand(doc, wire.ends[0], wire.view)) setWireFreehand(doc, wire, true);
    markWireAttached(doc, wire, 0);
    markWireAttached(doc, wire, 1);
}
