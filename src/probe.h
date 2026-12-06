// ProtoVirtuo — probes: run the simulator over time and summarise what a signal did.
//
// A probe answers "is the LED blinking, and how fast?" — the question a single
// `simulate` snapshot cannot: min/max/mean, frequency, duty cycle and a small
// waveform sparkline per watched signal.
//
// Ported from upstream designElectronics (src/probe.h, MIT, © Nesara Hippla):
// the living-spec half of that feature (Document::specs, checkSpecs, stressSpecs)
// is not ported yet, so this header carries probes only.
#pragma once
#include <set>
#include <string>
#include <vector>

#include "doc.h"

struct Trace {
    std::string ref, unit;       // "LED1" (brightness 0–1) or "U1.OUT" / "N3" (volts)
    std::vector<float> v;        // samples, `dt` apart, after the settle time
    double dt = 0.005;
    float min = 0, max = 0, mean = 0;
    double freq = 0;             // Hz, 0 when it doesn't oscillate
    double duty = 0;             // fraction of time above the midpoint
    int cycles = 0;
    std::string wave;            // sparkline, e.g. "▁▁██▁▁██"
};

struct ProbeRun {
    std::vector<Trace> traces;
    std::vector<std::string> damaged, warnings;
};

// Resolve "LED1", "U1.OUT", "U1.pin3" or a net name. Returns false with a helpful error.
bool probeResolve(const Document& doc, const Connectivity& c, const std::string& ref, std::string* err);
// Simulate `seconds` (after `settle` seconds of start-up) and trace every signal.
ProbeRun probe(const Document& doc, const Connectivity& c, const std::vector<std::string>& refs, double seconds, double settle,
               const std::set<int>& pressed = {});

// ---- living specs (Document::specs) ----
struct SpecResult {
    bool pass = false;
    bool error = false;       // the spec cannot be evaluated (unknown signal, bad check)
    std::string measured;     // "1.98 Hz", "0–8.9 V", "overloaded: LED1"
    std::string wave;         // sparkline of the same run
    std::vector<float> shape; // ~48 points 0–1, for drawing the waveform
    double value = 0;         // the number the check compares (Hz, fraction, volts …)
    std::string unit;         // of `value`: " Hz", "%", " V", ""
};
std::string specDescribe(const Spec& s);  // "LED1 blinks at 1.5–2.5 Hz"
// Check every spec of the design with one simulation run.
std::vector<SpecResult> checkSpecs(const Document& doc, const Connectivity& c);
std::string fmtValue(double v, const std::string& unit);  // "2.13 Hz"
