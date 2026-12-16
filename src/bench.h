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
    bool enabled = false, invalidArb = false, inverted = false, trueArb = false;

    bool sweeping, logarithmic, down, upDown;
    double minimumHz, maximumHz, sweepStart, sweepStop, sweepTime, sweepLog, sweepCycles;
    double maxHz() const { return sweeping ? sweepStop : hz; }

    // Load is a readout calibration. The solver always sees a 50 Ω source.
    double loadFactor() const { return load > 0 ? load / (load + 50) : 1; }
    double voltageLimit() const { return maxHz() > 1e7 ? 5 : 10; }

    Channel(const Props& p, int index) {
        std::string suffix = std::to_string(index + 1);
        auto get = [&](std::string key) {
            auto it = p.find(key + suffix);
            return it == p.end() ? std::string() : it->second;
        };
        wave = get("wave");
        trueArb = wave == "Arb" && get("arbMode") == "TrueArb";
        if (wave == "Arb") invalidArb = !parsePoints(get("arb"));
        // TrueArb clocks each of N samples once per cycle. Its limits
        // are stated in samples/second, unlike the DDS frequency limits.
        const bool clocked = trueArb && !invalidArb;
        minimumHz = clocked ? 1e-6/points.size() : 1e-6;
        maximumHz = clocked ? 30e6/points.size() :
                    wave == "Triangle" ? 500e3 : wave == "Arb" ? 6e6 : 30e6;
        hz = setting(p,"hz"+suffix,1000,minimumHz,maximumHz);
        logarithmic = get("sweep") == "Log";
        sweeping = logarithmic || get("sweep") == "Linear";
        down = get("sweepDir") == "Down";
        upDown = !logarithmic && get("sweepDir") == "UpDown";
        sweepStart = setting(p,"sweepStart"+suffix,500,minimumHz,maximumHz);
        sweepStop = setting(p,"sweepStop"+suffix,1500,minimumHz,maximumHz);
        if (sweepStart > sweepStop) std::swap(sweepStart,sweepStop);
        sweepTime = setting(p,"sweepTime"+suffix,1,.001,500);
        sweepLog = logarithmic ? std::log1p((sweepStop-sweepStart)/sweepStart) : 0;
        sweepCycles = sweepTime * (sweepLog ? (sweepStop-sweepStart)/sweepLog : (sweepStart+sweepStop)/2);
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
            const double fastest = maxHz();
            double minimum = fastest <= 10e6 ? std::max(.001,3.26e-8*fastest)
                                        : .326 + .084*std::min(1.,(fastest-10e6)/10e6);
            duty = std::clamp(duty,minimum,1-minimum);
        }
        enabled = get("enable") == "On" && (wave == "Sine" || wave == "Square" || wave == "Triangle" ||
                                             (wave == "Arb" && !invalidArb));
    }

    bool parsePoints(const std::string& data) {
        const char* s = data.c_str();
        while (*s) {
            char* end;
            double v = std::strtod(s, &end);
            if (s == end || !std::isfinite(v) || std::abs(v) > 1 || points.size() >= 16384) return false;
            points.push_back(v);
            if (!*end) break;
            if (*end != ',' || !end[1]) return false;
            s = end + 1;
        }
        return points.size() >= 2;
    }

    // Integrate instantaneous frequency. Each completed leg contributes
    // its full (possibly fractional) cycle count, including at a retrace.
    double cycles(double t) const {
        if (!sweeping) return t*hz;
        if (sweepStart == sweepStop) return t*sweepStart;
        const double leg = std::floor(t/sweepTime);
        const double dt = t - leg*sweepTime;
        const bool reverse = down || (upDown && std::fmod(leg,2.) != 0);
        const double first = reverse ? sweepStop : sweepStart;
        const double last = reverse ? sweepStart : sweepStop;
        if (!sweepLog) return leg*sweepCycles + dt*(first + .5*(last-first)*(dt/sweepTime));
        const double k = (reverse ? -sweepLog : sweepLog)/sweepTime;
        return leg*sweepCycles + first*std::expm1(k*dt)/k;
    }

    double sample(double t) const {
        double x = cycles(t) + phase;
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
            size_t i = std::min((size_t)pos,points.size()-1);
            // Zero-order hold represents the ideal DAC between point clocks.
            value = trueArb ? points[i] : points[i] + (pos-i) * (points[(i+1)%points.size()] - points[i]);
        } else value = std::sin(6.283185307179586 * x);
        const double volts = offset + peak * (std::round((value+1)*8191.5)/8191.5-1);
        return inverted ? -volts : volts;
    }
};

inline double position(const Props& p, int k) { return setting(p,k ? "pos2" : "pos1",0,-4,4); }
inline double timeDiv(const Props& p) { return setting(p, "timeDiv", .0002, 5e-9, 50); }
inline constexpr int averageChoices[] = {4,16,64,128};
inline int averageIndex(const std::string& count) {
    for (int i=0; i<4; ++i) if (count==std::to_string(averageChoices[i])) return i;
    return 1; // Default Setup selects 16 acquisitions.
}
// The trigger can be anywhere in the visible record. Positive delay
// displays more of the interval after the trigger.
inline double delay(const Props& p) {
    const double half = 5*timeDiv(p);
    return setting(p,"delay",0,-half,half);
}
inline double pulseWidth(const Props& p) { return setting(p,"pulseWidth",.001,33e-9,10.); }
inline double voltsDiv(const Props& p, int i) { return setting(p, i ? "scale2" : "scale1", 1, .002, 5); }
inline double volts(const Props& p) { return std::round(100 * setting(p, "voltage", 5, 0, 32))/100; }
inline double amps(const Props& p) { return std::round(1000 * setting(p, "limit", .5, 0, 6))/1000; }
} // namespace bench
