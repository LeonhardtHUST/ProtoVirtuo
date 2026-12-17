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
    std::string modulation, modShape;
    bool burst = false;
    int index;
    double rise, fall, delay, stdev, modFreq, depth, fmDev, pmDev, hop, pwmDev;
    double minDuty=.001, maxEdge, maxPwmDev;
    double burstCycles, burstPeriod, burstDelay, burstPhase;
    double maxHz() const {
        if (sweeping) return sweepStop;
        if (modulation=="FM") return hz+fmDev;
        if (modulation=="FSK") return std::max(hz,hop);
        if (wave=="Noise" || wave=="DC") return 0;
        return hz;
    }
    double samplePeriod() const {
        if (wave=="DC") return 1;
        if (wave=="Noise") return 1e-6; // Scope or other dynamics may request shorter solver ticks.
        double samples = std::max(64.,double(points.size()));
        if (wave=="Square" || wave=="Pulse") {
            const auto margin = std::min(duty,1-duty) - (modulation=="PWM"?pwmDev*hz:0);
            samples = std::max(samples,2/std::max(1e-6,margin));
        }
        double rate = samples*maxHz();
        if (modulation!="Off") rate = std::max(rate,64*modFreq);
        return 1/rate;
    }

    // Load is a readout calibration. The solver always sees a 50 Ω source.
    double loadFactor() const { return load > 0 ? load / (load + 50) : 1; }
    double voltageLimit() const { return maxHz() > 1e7 ? 5 : 10; }

    Channel(const Props& p, int index) : index(index) {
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
                    wave == "Pulse" ? 12.5e6 : wave == "Triangle" ? 500e3 : wave == "Arb" ? 6e6 : 30e6;
        hz = setting(p,"hz"+suffix,1000,minimumHz,maximumHz);
        logarithmic = get("sweep") == "Log";
        bool periodic = wave!="DC" && wave!="Noise";
        sweeping = periodic && wave!="Pulse" && (logarithmic || get("sweep") == "Linear");
        modulation = get("mod");
        if (sweeping || !periodic || modulation.empty() || (wave=="Pulse")!=(modulation=="PWM"))
            modulation = "Off";
        modShape = get("modShape");
        if (modulation=="FM" && (modShape=="Noise" || modShape=="Arb")) modShape="Sine";
        if (modShape=="Arb" && wave!="Arb" && !parsePoints(get("arb"))) points.clear();
        modFreq = setting(p,"modFreq"+suffix,100,.001,modulation=="ASK" || modulation=="FSK"?50000:20000);
        depth = setting(p,"modDepth"+suffix,100,0,120);
        fmDev = setting(p,"fmDev"+suffix,100,0,std::min(hz,maximumHz-hz));
        pmDev = setting(p,"pmDev"+suffix,100,0,360);
        hop = setting(p,"hop"+suffix,1e6,minimumHz,maximumHz);
        burst = periodic && !sweeping && modulation=="Off" && get("burst")=="NCycle";
        if (burst) hz = std::max(hz,.002);
        burstCycles = std::round(setting(p,"burstCycles"+suffix,1,1,std::min(1e6,1000*hz)));
        burstDelay = setting(p,"burstDelay"+suffix,521e-9,0,100);
        burstPeriod = std::max(burstCycles/hz,setting(p,"burstPeriod"+suffix,.01,1e-6,1000));
        burstPhase = setting(p,"burstPhase"+suffix,0,0,360);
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
        if (!periodic) peak = 0;
        stdev = setting(p,"stdev"+suffix,.3966,0,10);
        offset = setting(p, "offset"+suffix, 0, peak-limit, limit-peak);
        phase = setting(p, "phase"+suffix, 0, -360, 360) / 360;
        duty = setting(p, "duty"+suffix, 50, .1, 99.9) / 100;
        // Conservative interpolation between published SDG1000X square
        // duty limits (1, 10, 20 and 30 MHz), not a measured edge model.
        if (wave == "Square") {
            const double fastest = maxHz();
            minDuty = fastest <= 10e6 ? std::max(.001,3.26e-8*fastest)
                                        : .326 + .084*std::min(1.,(fastest-10e6)/10e6);
            duty = std::clamp(duty,minDuty,1-minDuty);
        }
        // EN01I pp. 7-8. Edges are specified at 10% and 90%. Bound the
        // full linear ramps so neither overlaps the opposite edge.
        if (wave=="Pulse") {
            minDuty = std::max(1e-5,32.6e-9*hz);
            duty = std::clamp(setting(p,"duty"+suffix,20,.001,99.999)/100,minDuty,1-minDuty);
        }
        maxEdge = std::clamp(.8*std::min(duty,1-duty)/hz,16.8e-9,22.4);
        rise = setting(p,"rise"+suffix,16.8e-9,16.8e-9,maxEdge);
        fall = setting(p,"fall"+suffix,16.8e-9,16.8e-9,maxEdge);
        delay = setting(p,"delay"+suffix,0,0,1/hz);
        const double minWidth = std::max(32.6e-9,(rise+fall)/1.6);
        maxPwmDev = std::max(0.,std::min(duty,1-duty)/hz-minWidth);
        pwmDev = setting(p,"pwmDev"+suffix,190e-6,0,maxPwmDev);
        enabled = (!p.count("mains") || p.at("mains")!="Off") && get("enable") == "On" &&
                  (wave=="DC" || wave=="Noise" || wave=="Pulse" || wave == "Sine" || wave == "Square" || wave == "Triangle" ||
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

    // Time-indexed Gaussian samples keep repeated nonlinear solver iterations
    // at the same instant identical. This does not model the analog noise PSD.
    double noise(double t) const {
        unsigned seed = unsigned(std::fmod(std::floor(std::abs(t)*150e6),4294967296.)) ^ (index?0xbd11ee32u:0x681b1c25u);
        auto uniform = [](unsigned a) {
            a ^= a>>16; a *= 0x7feb352du; a ^= a>>15; a *= 0x846ca68bu; a ^= a>>16;
            return (a+.5)/4294967296.;
        };
        return std::sqrt(-2*std::log(uniform(seed)))*std::cos(6.283185307179586*uniform(seed+121917u));
    }

    // Return an internal modulation sample and, for FM, its cycle integral.
    double modulator(double t, double& integral) const {
        const double p = t*modFreq, u = p-std::floor(p);
        if (modShape=="Square") { integral = std::min(u,1-u); return u<.5 ? 1 : -1; }
        if (modShape=="Triangle") {
            const double a = std::min(u,1-u);
            integral = (u<.5 ? 1 : -1)*a*(2*a-1);
            return 4*a-1;
        }
        if (modShape=="UpRamp" || modShape=="DnRamp") {
            const double sign = modShape=="UpRamp"?1:-1;
            integral = sign*u*(u-1);
            return sign*(2*u-1);
        }
        if (modShape=="Noise" && modulation!="FM") return std::clamp(noise(t)/3,-1.,1.);
        if (modShape=="Arb" && !points.empty() && modulation!="FM")
            return points[std::min(points.size()-1,size_t(u*points.size()))];
        integral = (1-std::cos(6.283185307179586*u))/6.283185307179586;
        return std::sin(6.283185307179586*u);
    }
    double sample(double t) const {
        if (wave=="DC") return inverted?-offset:offset;
        if (wave=="Noise") return (inverted?-1:1)*std::clamp(offset+noise(t)*stdev,-10.,10.);
        double x = cycles(t) + phase, gain = 1, width = duty;
        if (burst) {
            const double elapsed = std::fmod(std::max(t-burstDelay,0.),burstPeriod);
            x = burstPhase/360 + std::min(elapsed*hz,burstCycles);
        } else if (modulation!="Off") {
            double integral = 0;
            const double m = modulator(t,integral), p = t*modFreq, u = p-std::floor(p);
            if (modulation=="AM") gain = std::clamp((1+depth*.01*m)/2,-1.,1.);
            if (modulation=="DSB-AM") gain = m;
            if (modulation=="FM") x += fmDev/modFreq*integral;
            if (modulation=="PM") x += pmDev/360*m;
            if (modulation=="FSK") x += (hop-hz)/modFreq*(std::floor(p)*.5+std::max(0.,u-.5));
            if (modulation=="ASK" && u>=.5) gain = 0;
            if (modulation=="PSK" && u>=.5) x += .5;
            if (modulation=="PWM") width += pwmDev*hz*m;
        }
        if (wave=="Pulse") x -= hz*delay+(burst ? 0 : phase);

        x -= std::floor(x);
        if (x >= 1) x = 0;  // rounding near a tiny negative phase
        double value;
        if (wave == "Square") value = x < duty ? 1 : -1;
        else if (wave=="Pulse") {
            const double r = rise*hz/.8, f = fall*hz/.8;
            if (x<r*.5 || x>1-r*.5) value = 2*(x>.5?x-1:x)/r;
            else if (std::abs(x-width)<f*.5) value = 2*(width-x)/f;
            else value = x<width?1:-1;
        } else if (wave == "Triangle") {
            // The rising segment takes symmetry*T. At 0% and 100% only
            // one segment remains (falling / rising sawtooth).
            value = x < symmetry ? 2*x/symmetry - 1 : 1 - 2*(x-symmetry)/(1-symmetry);
        } else if (wave == "Arb" && enabled) {
            double pos = x * points.size();
            size_t i = std::min((size_t)pos,points.size()-1);
            // Zero-order hold represents the ideal DAC between point clocks.
            value = trueArb ? points[i] : points[i] + (pos-i) * (points[(i+1)%points.size()] - points[i]);
        } else value = std::sin(6.283185307179586 * x);
        const double volts = offset + gain * peak * (std::round((value+1)*8191.5)/8191.5-1);
        return inverted ? -volts : volts;
    }
};

inline double position(const Props& p, int k) { return setting(p,p.count("scale4")?"position"+std::to_string(k+1):k ? "pos2" : "pos1",0,-4,4); }
inline double timeDiv(const Props& p) { return setting(p, "timeDiv", .0002, p.count("scale4")?1e-9:5e-9, p.count("scale4")?1000:50); }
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
inline double voltsDiv(const Props& p, int i) { return setting(p, "scale"+std::to_string(std::max(i,0)+1), 1, p.count("scale4")?.0005:.002, p.count("scale4")?10:5); }
inline double volts(const Props& p) { return std::round(100 * setting(p, "voltage", 5, 0, 32))/100; }
inline double amps(const Props& p) { return std::round(1000 * setting(p, "limit", .5, 0, 6))/1000; }
} // namespace bench
