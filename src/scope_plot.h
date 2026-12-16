#pragma once
#include "gfx.h"

namespace bench {
// Collapse dense time traces in display space only. Keep extrema in their
// original order, including both edges of a pulse narrower than a pixel.
// A rotated canvas can run along either screen axis.
inline void plotTrace(Gfx& g,std::vector<Vec2>& line,float width,uint32_t color) {
    if (line.size()<2) return;
    const auto delta=line.back()-line.front();
    const bool vertical=std::abs(delta.y)>std::abs(delta.x);
    auto column=[&](Vec2 p) {return std::floor(vertical?p.y:p.x);};
    auto amplitude=[&](Vec2 p) {return vertical?p.x:p.y;};
    if (line.size()>2*std::abs(column(line.back())-column(line.front()))) {
        size_t out=0;
        for (size_t i=0;i<line.size();) {
            size_t lo=i,hi=i,j=i+1;
            while (j<line.size() && column(line[j])==column(line[i])) {
                if (amplitude(line[j])<amplitude(line[lo])) lo=j;
                if (amplitude(line[j])>amplitude(line[hi])) hi=j;
                ++j;
            }
            if (lo>hi) std::swap(lo,hi);
            const Vec2 start=line[i],end=line[j-1],first=line[lo],second=line[hi];
            if (!i && lo!=i) line[out++]=start;
            line[out++]=first;
            if (hi!=lo) line[out++]=second;
            if (j==line.size() && hi!=j-1) line[out++]=end;
            i=j;
        }
        line.resize(out);
    }
    g.polyline(line,width,color);
}
}
