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
