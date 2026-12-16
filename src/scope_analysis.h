// TBS1000B, 077-0886-02 pp. 84, 90-94. Operate on the visible acquisition,
// including a frozen record. No generator settings or nominal frequencies.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace bench {

inline std::vector<float> mathTrace(const std::array<std::vector<float>,2>& channels,
                                    const std::string& op) {
    const auto& a = channels[0];
    const auto& b = channels[1];
    if (a.size() != b.size()) return {};
    std::vector<float> out;
    auto apply = [&](auto fn) {
        out.resize(a.size());
        std::transform(a.begin(), a.end(), b.begin(), out.begin(), fn);
    };
    if (op == "CH1+CH2") apply([](float x, float y) { return x+y; });
    if (op == "CH1-CH2") apply([](float x, float y) { return x-y; });
    if (op == "CH2-CH1") apply([](float x, float y) { return y-x; });
    if (op == "CH1*CH2") apply([](float x, float y) { return x*y; }); // VV
    return out;
}

// Missing values are not zero readings. Omit them from JSON and display "--".
inline constexpr double noReading = std::numeric_limits<double>::quiet_NaN();

struct CursorReading {
    double t1 = noReading, t2 = noReading, dt = noReading, hz = noReading;
    double v1 = noReading, v2 = noReading, dv = noReading;
    double mean = noReading, rms = noReading;
};

inline CursorReading cursors(const std::vector<float>& x, const std::vector<float>& y,
                             double span, double delay, double a, double b, bool time = true) {
    CursorReading r;
    if (x.empty() || x.size() != y.size()) return r;
    if (!time) {
        r.v1 = a;
        r.v2 = b;
        r.dv = std::abs(b-a);
        return r;
    }
    // Time cursors are relative to the trigger, even away from screen centre.
    r.t1 = (a-.5)*span + delay;
    r.t2 = (b-.5)*span + delay;
    r.dt = std::abs(b-a)*span;
    if (r.dt > 0) r.hz = 1/r.dt;
    // A pair of extrema in a Peak Detect bin has no unique voltage at that time.
    // Scan also leaves a blank interval. Never interpolate across its wrap.
    double sum = 0, squares = 0;
    size_t count = 0;
    for (size_t i = 0; i < x.size(); ++i) {
        if (i && x[i] == x[i-1]) {
            r.v1 = r.v2 = noReading;
            return r;
        }
        auto sample = [&](double at, double& value) {
            if (at == x[i]) value = y[i];
            else if (i && x[i-1] < at && at < x[i])
                value = y[i-1] + (at-x[i-1])/(x[i]-x[i-1])*(y[i]-y[i-1]);
        };
        sample(a, r.v1);
        sample(b, r.v2);
        if (x[i] >= std::min(a,b) && x[i] <= std::max(a,b)) {
            sum += y[i];
            squares += double(y[i])*y[i];
            ++count;
        }
    }
    r.dv = std::abs(r.v2-r.v1);
    if (count) {
        r.mean = sum/count;
        r.rms = std::sqrt(squares/count);
    }
    return r;
}

struct TraceReading {
    double rms = noReading, area = noReading;
    double rise = noReading, fall = noReading;
    double positiveWidth = noReading, negativeWidth = noReading;
    double period = noReading, duty = noReading;
    double cycleRms = noReading, cycleMean = noReading;
};

inline TraceReading measureTrace(const std::vector<float>& x, const std::vector<float>& y,
                                 double span, double noiseRms = 0) {
    TraceReading r;
    if (x.empty() || x.size() != y.size() || !(span > 0)) return r;
    double squares = 0, area = 0;
    for (size_t i = 0; i < x.size(); ++i) {
        // Do not treat peak envelopes or a rolling scan wrap as a sampled cycle.
        if (i && x[i] <= x[i-1]) return {};
        squares += double(y[i])*y[i];
        if (i) area += .5*(y[i]+y[i-1])*(x[i]-x[i-1])*span;
    }
    r.rms = std::sqrt(squares/x.size());
    if (x.size() > 1) r.area = area;

    // Use the manual's min/max reference method. A constant input with the
    // simulator's bounded triangular noise spans less than five RMS amplitudes.
    const auto extrema = std::minmax_element(y.begin(), y.end());
    const double lo = *extrema.first, range = *extrema.second - lo;
    if (range < std::max(1e-6, 5*noiseRms)) return r;
    const double low = lo+.1*range, mid = lo+.5*range, high = lo+.9*range;
    double riseStart = noReading, fallStart = noReading;
    double first = noReading, previous = noReading;
    int lastDirection = 0;
    // Qualify midpoint crossings with a dead band but timestamp them at 50%.
    const double band = std::min(.2*range, 2.5*noiseRms);
    double candidate = noReading;
    int direction = 0;
    for (size_t i = 1; i < x.size(); ++i) {
        const double u = y[i-1], v = y[i];
        if (u == v) continue;
        auto crossing = [&](double level) {
            return (x[i-1] + (x[i]-x[i-1])*(level-u)/(v-u))*span;
        };
        if (u <= low && v > low) riseStart = crossing(low);
        if (u >= high && v < high) fallStart = crossing(high);
        if (u < high && v >= high && std::isfinite(riseStart) && !std::isfinite(r.rise))
            r.rise = crossing(high)-riseStart;
        if (u > low && v <= low && std::isfinite(fallStart) && !std::isfinite(r.fall))
            r.fall = crossing(low)-fallStart;
        if (std::isfinite(r.period)) {
            if (std::isfinite(r.rise) && std::isfinite(r.fall)) break;
            continue;
        }
        if ((u <= mid && v >= mid) || (u >= mid && v <= mid)) {
            direction = v > u ? 1 : -1;
            candidate = crossing(mid);
        }
        if (!direction || direction == lastDirection || (v-mid)*direction < band) continue;
        if (!lastDirection) first = candidate;
        else {
            (direction > 0 ? r.negativeWidth : r.positiveWidth) = candidate-previous;
            if (previous > first) {
                r.period = candidate-first;
                r.duty = 100*r.positiveWidth/r.period;
                double sum = 0, power = 0;
                size_t count = 0;
                for (size_t j = 0; j <= i; ++j) {
                    const double t = x[j]*span;
                    if (t < first || t >= candidate) continue;
                    sum += y[j];
                    power += double(y[j])*y[j];
                    ++count;
                }
                if (count) {
                    r.cycleMean = sum/count;
                    r.cycleRms = std::sqrt(power/count);
                }
            }
        }
        previous = candidate;
        lastDirection = direction;
    }
    return r;
}

}  // namespace bench
