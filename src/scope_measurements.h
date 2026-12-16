// TBS1000B 077-0886-02 pp. 91-95. Indices follow the measurement tables,
// while the multipurpose knob visits items in the firmware's menu order.
#pragma once
#include "scope_analysis.h"

namespace bench {

inline constexpr int measurementCount = 34;
using Measurements = std::array<double,measurementCount>;

// TBS1KB.TEK V4.06, /root/tekapp: N_MEASURE_CH1_* (0x1f3e1c-0x1f4290)
// and STR.STR_CHL_* (0x295258-0x29553c). The other two sources use the same list.
inline constexpr std::array<int,measurementCount> measurementOrder{
    0,1,16,2,4,5,3,13,21,20,6,7,28,29,27,26,22,25,10,11,24,33,8,9,17,23,32,12,14,15,30,31,18,19
};

inline constexpr const char* measurementName(int i) {
    constexpr const char* names[] = {
        "Period","Frequency","DelayRR","DelayFF","DelayRF","DelayFR","Rise Time","Fall Time",
        "Pos Duty","Neg Duty","Pos Width","Neg Width","Burst Width","Phase","Pos Overshoot","Neg Overshoot",
        "Peak-Peak","Amplitude","High","Low","Maximum","Minimum","Mean","Cycle Mean","RMS","Cycle RMS",
        "Rise Edge Cnt","Fall Edge Cnt","Pos Pulse Cnt","Neg Pulse Cnt","Area","Cycle Area","Cursor Mean","Cursor RMS"
    };
    static_assert(sizeof(names)/sizeof(*names)==measurementCount);
    return i>=0 && i<measurementCount ? names[i] : "";
}

inline constexpr const char* measurementUnit(int i) {
    constexpr const char* units[] = {
        "s","Hz","s","s","s","s","s","s","%","%","s","s","s","°","%","%",
        "V","V","V","V","V","V","V","V","V","V","","","","","Vs","Vs","V","V"
    };
    static_assert(sizeof(units)/sizeof(*units)==measurementCount);
    return i>=0 && i<measurementCount ? units[i] : "";
}

namespace scope_detail {
struct Edges {
    double up = noReading, down = noReading;
};

// Estimate the most frequent level on either side of mid. Average the samples
// in that bin so flat pulses keep their exact levels.
inline double modalLevel(const std::vector<float>& y, double min, double max, bool top) {
    constexpr int bins = 64;
    std::array<int,bins> count{};
    std::array<double,bins> sum{};
    int best = top ? bins-1 : 0;
    const double mid = (min+max)*.5;
    for (double v : y) {
        if (top ? v<=mid : v>=mid) continue;
        int bin = std::min(bins-1,int(bins*(v-min)/(max-min)));
        ++count[bin];
        sum[bin] += v;
        if (count[bin]>count[best]) best = bin;
    }
    return count[best] ? sum[best]/count[best] : (top ? max : min);
}

// A cycle begins at the first qualified midpoint crossing and ends at the
// next crossing in the same direction. Its voltage statistics are arithmetic
// over record points. Its area includes interpolated boundary samples.
inline void cycle(const std::vector<float>& x, const std::vector<float>& y, double span,
                  double begin, double end, Measurements& m) {
    if (!(end>begin)) return;
    m[0] = end-begin;
    m[1] = 1/m[0];
    m[8] = 100*m[10]/m[0];
    m[9] = 100*m[11]/m[0];
    double sum = 0, squares = 0, area = 0;
    size_t count = 0;
    for (size_t i=0;i<x.size();++i) {
        double t = x[i]*span, v = y[i];
        if (t>=begin && t<end) {
            ++count;
            sum += v;
            squares += v*v;
        }
        if (!i || t<=begin) continue;
        double prev = x[i-1]*span;
        if (prev>=end) break;
        double a = std::max(prev,begin), b = std::min(t,end);
        double slope = (v-y[i-1])/(t-prev);
        area += (b-a)*(y[i-1]+slope*((a-prev)+(b-prev))*.5);
    }
    m[31] = area;
    if (count) {
        m[23] = sum/count;
        m[25] = std::sqrt(squares/count);
    }
}

inline Edges analyze(const std::vector<float>& x, const std::vector<float>& y, double span,
                     double noise, bool histogram, Measurements& m) {
    Edges edges;
    if (y.empty() || y.size()!=x.size()) return edges;
    double sum = 0, squared = 0, area = 0;
    for (size_t i=0;i<y.size();++i) {
        double v = y[i];
        if (!std::isfinite(v)) return edges;
        sum += v;
        squared += v*v;
        if (i) area += (double(x[i])-x[i-1])*span*(v+y[i-1])*.5;
    }
    auto limits = std::minmax_element(y.begin(),y.end());
    const double min = *limits.first, max = *limits.second;
    const bool useModes = histogram && max>min;
    const double lo = useModes ? modalLevel(y,min,max,false) : min;
    const double hi = useModes ? modalLevel(y,min,max,true) : max;
    const double amplitude = hi-lo;
    m[16] = max-min;
    m[17] = amplitude;
    m[18] = hi;
    m[19] = lo;
    m[20] = max;
    m[21] = min;
    m[22] = sum/y.size();
    m[24] = std::sqrt(squared/y.size());
    if (y.size()<2) return edges;
    m[30] = area;
    m[26] = m[27] = m[28] = m[29] = 0;
    if (amplitude<std::max(1e-6,5*noise)) return edges;
    m[14] = (max-hi)*100/amplitude;
    m[15] = (lo-min)*100/amplitude;
    const double low = lo+.1*amplitude, mid = lo+.5*amplitude, high = lo+.9*amplitude;
    const double band = std::min(.2*amplitude,2.5*noise);
    double rise = noReading, fall = noReading;
    double first = noReading, previous = noReading, candidate = noReading;
    int direction = 0, last = 0;
    for (size_t i=1;i<x.size();++i) {
        const double a = y[i-1], b = y[i];
        if (b==a) continue;
        auto cross = [&](double value) {
            return (x[i-1]+(double(x[i])-x[i-1])*(value-a)/(b-a))*span;
        };
        if (a<=low && b>low) rise = cross(low);
        if (a>=high && b<high) fall = cross(high);
        if (a<high && b>=high && std::isfinite(rise)) {
            if (m[26]==0) m[6] = cross(high)-rise;
            ++m[26];
            rise = noReading;
        }
        if (a>low && b<=low && std::isfinite(fall)) {
            if (m[27]==0) m[7] = cross(low)-fall;
            ++m[27];
            fall = noReading;
        }
        if ((a<=mid && b>=mid) || (a>=mid && b<=mid)) {
            direction = b>a ? 1 : -1;
            candidate = cross(mid);
        }
        if (!direction || direction==last || (b-mid)*direction<band) continue;
        double& edge = direction>0 ? edges.up : edges.down;
        if (!std::isfinite(edge)) edge = candidate;
        ++m[direction>0?28:29];
        if (!last) first = candidate;
        else {
            double& width = direction>0 ? m[11] : m[10];
            if (!std::isfinite(width)) width = candidate-previous;
            if (previous>first && !std::isfinite(m[0])) cycle(x,y,span,first,candidate,m);
        }
        previous = candidate;
        last = direction;
    }
    if (previous>first) m[12] = previous-first;
    return edges;
}
} // namespace scope_detail

inline Measurements measurements(const std::vector<float>& xs,
                                  const std::array<std::vector<float>,2>& channels,
                                  int ch, double span, double cursorA=.25, double cursorB=.75,
                                  bool gated=false, std::array<double,2> noiseRms={}, bool histogram=false) {
    Measurements m;
    m.fill(noReading);
    if (ch<0 || ch>1 || xs.empty() || channels[ch].size()!=xs.size() ||
        !(span>0) || !std::isfinite(span)) return m;
    // Repeated X values are peak envelopes. A decreasing X marks the scan gap.
    for (size_t i=0;i<xs.size();++i)
        if (!std::isfinite(xs[i]) || (i && xs[i]<=xs[i-1])) return m;
    const auto cursor = cursors(xs,channels[ch],span,0,cursorA,cursorB);
    m[32] = cursor.mean;
    m[33] = cursor.rms;
    if (gated && (!std::isfinite(cursorA) || !std::isfinite(cursorB))) return m;
    const auto first = gated ? std::lower_bound(xs.begin(),xs.end(),std::min(cursorA,cursorB)) : xs.begin();
    const auto last = gated ? std::upper_bound(xs.begin(),xs.end(),std::max(cursorA,cursorB)) : xs.end();
    if (first==last) return m;
    const std::vector<float> cut = gated ? std::vector<float>(first,last) : std::vector<float>{};
    const auto& x = gated ? cut : xs;
    auto trace = [&](int index, Measurements& values) -> scope_detail::Edges {
        const auto& y = channels[index];
        if (y.size()!=xs.size()) return {};
        if (!gated) return scope_detail::analyze(x,y,span,noiseRms[index],histogram,values);
        const auto begin = y.begin()+(first-xs.begin());
        return scope_detail::analyze(x,{begin,begin+(last-first)},span,noiseRms[index],histogram,values);
    };
    auto a = trace(ch,m);
    if (!std::isfinite(a.up) && !std::isfinite(a.down)) return m;
    Measurements other;
    other.fill(noReading);
    auto b = trace(1-ch,other);
    m[2] = b.up-a.up;
    m[3] = b.down-a.down;
    m[4] = b.down-a.up;
    m[5] = b.up-a.down;
    if (m[0]>0) m[13] = std::remainder(m[2],m[0])*360/m[0];
    return m;
}

} // namespace bench
