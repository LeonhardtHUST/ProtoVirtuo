#pragma once
#include "partlib.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace bench {
inline double setting(const Props& props, const std::string& key, double fallback, double low, double high) {
    auto it = props.find(key);
    double value = it == props.end() ? fallback : parseSI(it->second, fallback);
    return std::isfinite(value) ? std::clamp(value, low, high) : fallback;
}

struct Channel {
    std::string wave;
    double hz, peak, offset, phase, duty, symmetry, load;
    std::vector<double> points;
    bool enabled = false, invalidArb = false, inverted = false;

    // Load is a readout calibration. The solver always sees a 50 Ω source.
    double loadFactor() const { return load > 0 ? load / (load + 50) : 1; }
    double voltageLimit() const { return hz > 1e7 ? 5 : 10; }

    Channel(const Props& p, int index) {
        std::string suffix = std::to_string(index + 1);
        auto get = [&](std::string key) {
            auto it = p.find(key + suffix);
            return it == p.end() ? std::string() : it->second;
        };
        wave = get("wave");
        hz = setting(p, "hz"+suffix, 1000, 1e-6, wave == "Triangle" ? 500e3 : wave == "Arb" ? 6e6 : 30e6);
        double limit = voltageLimit();
        load = setting(p,"load"+suffix,0,0,100000);
        if (load > 0) load = std::max(load,50.);
        inverted = get("polarity") == "Invert";
        symmetry = setting(p,"symmetry"+suffix,50,0,100) / 100;
        peak = setting(p, "vpp"+suffix, 4, .002, limit * 2) / 2;
        offset = setting(p, "offset"+suffix, 0, peak-limit, limit-peak);
        phase = setting(p, "phase"+suffix, 0, -360, 360) / 360;
        duty = setting(p, "duty"+suffix, 50, .1, 99.9) / 100;
        // Conservative interpolation between published SDG1000X square
        // duty limits (1, 10, 20 and 30 MHz), not a measured edge model.
        if (wave == "Square") {
            double minimum = hz <= 10e6 ? std::max(.001,3.26e-8*hz)
                                        : .326 + .084*std::min(1.,(hz-10e6)/10e6);
            duty = std::clamp(duty,minimum,1-minimum);
        }
        enabled = wave == "Sine" || wave == "Square" || wave == "Triangle";
        if (get("enable") != "On") enabled = false;
        if (wave != "Arb") return;
        invalidArb = true;
        std::string data = get("arb");
        const char* s = data.c_str();
        while (*s) {
            char* end;
            double v = std::strtod(s, &end);
            if (s == end || !std::isfinite(v) || std::abs(v) > 1 || points.size() >= 16384) return;
            points.push_back(v);
            if (!*end) break;
            if (*end != ',' || !end[1]) return;
            s = end + 1;
        }
        invalidArb = points.size() < 2;
        enabled = !invalidArb && get("enable") == "On";
    }

    double sample(double t) const {
        double x = t * hz + phase;
        x -= std::floor(x);
        if (x >= 1) x = 0;  // rounding near a tiny negative phase
        double value;
        if (wave == "Square") value = x < duty ? 1 : -1;
        else if (wave == "Triangle") {
            // The rising segment takes symmetry*T. At 0% and 100% only
            // one segment remains (falling / rising sawtooth).
            value = x < symmetry ? 2*x/symmetry - 1 : 1 - 2*(x-symmetry)/(1-symmetry);
        } else if (wave == "Arb" && enabled) {
            double pos = x * points.size();
            size_t i = (size_t)pos;
            value = points[i] + (pos-i) * (points[(i+1)%points.size()] - points[i]);
        } else value = std::sin(6.283185307179586 * x);
        const double volts = offset + peak * (std::round((value+1)*8191.5)/8191.5-1);
        return inverted ? -volts : volts;
    }
};

inline double position(const Props& p, int k) { return setting(p,k ? "pos2" : "pos1",0,-4,4); }
inline double timeDiv(const Props& p) { return setting(p, "timeDiv", .0002, 5e-9, 50); }
inline double voltsDiv(const Props& p, int i) { return setting(p, i ? "scale2" : "scale1", 1, .002, 5); }
inline double volts(const Props& p) { return std::round(100 * setting(p, "voltage", 5, 0, 32))/100; }
inline double amps(const Props& p) { return std::round(1000 * setting(p, "limit", .5, 0, 6))/1000; }
} // namespace bench
