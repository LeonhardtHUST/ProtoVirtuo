// ProtoVirtuo — probes (signals over time). See probe.h.
//
// Ported from upstream designElectronics src/probe.cpp (MIT, © Nesara Hippla),
// trimmed to the probe path: the living-spec/stress half needs Document::specs
// and the per-part reading vocabulary (simQuantities), which this fork does not
// carry yet.
#include "probe.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>

#include "partlib.h"
#include "tools.h"

namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

const PartInst* partByLabel(const Document& doc, const std::string& l) {
    for (auto& p : doc.parts) if (p.label == l || std::to_string(p.id) == l) return &p;
    for (auto& p : doc.parts) if (lower(p.label) == lower(l)) return &p;
    return nullptr;
}

int pinByName(const PartInst& p, const std::string& tok) {
    const auto& pins = p.def->pins;
    for (size_t i = 0; i < pins.size(); i++) if (pins[i].id == tok || pins[i].name == tok) return (int)i;
    for (size_t i = 0; i < pins.size(); i++) if (lower(pins[i].id) == lower(tok) || lower(pins[i].name) == lower(tok)) return (int)i;
    for (size_t i = 0; i < pins.size(); i++) {
        std::string n = lower(pins[i].name);
        if (!n.empty() && n[0] == '~') n.erase(0, 1);
        if (n == lower(tok) || n.rfind(lower(tok) + "/", 0) == 0 || n.rfind(lower(tok) + " ", 0) == 0) return (int)i;
    }
    return -1;
}

// What a reference points at: a part's own output (LED brightness, motor activity) or a net's voltage.
struct Target {
    int part = -1;  // part output
    int net = -1;   // net voltage
    std::string unit;
};

bool resolve(const Document& doc, const Connectivity& c, const std::string& ref, Target& t, std::string* err) {
    size_t dot = ref.find('.');
    if (dot != std::string::npos) {
        const PartInst* p = partByLabel(doc, ref.substr(0, dot));
        if (!p) { if (err) *err = "no part '" + ref.substr(0, dot) + "' in the design"; return false; }
        std::string what = ref.substr(dot + 1);
        int pin = pinByName(*p, what);
        if (pin < 0) {
            std::string list;
            for (size_t i = 0; i < p->def->pins.size() && i < 40; i++) list += (i ? ", " : "") + p->def->pins[i].name;
            if (err) *err = p->label + " has no pin '" + what + "' (pins: " + list + ")";
            return false;
        }
        t.net = c.netOf(p->id, pin);
        if (t.net < 0) { if (err) *err = ref + " isn't connected to anything"; return false; }
        return true;
    }
    if (const PartInst* p = partByLabel(doc, ref)) { t.part = p->id; return true; }
    for (int n = 0; n < c.numNets(); n++) if (c.netName(n) == ref) { t.net = n; return true; }
    if (err) *err = "unknown signal '" + ref + "': use a part label (\"LED1\"), a pin (\"U1.OUT\") or a net name";
    return false;
}

std::string sparkline(const std::vector<float>& v, float lo, float hi, int width) {
    static const char* bars[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    std::string out;
    if (v.empty()) return out;
    int w = std::min(width, (int)v.size());
    for (int i = 0; i < w; i++) {
        size_t a = v.size() * (size_t)i / (size_t)w, b = std::max(a + 1, v.size() * (size_t)(i + 1) / (size_t)w);
        double sum = 0;
        for (size_t k = a; k < b; k++) sum += v[k];
        double m = sum / (double)(b - a);
        int idx = hi - lo < 1e-6f ? (hi > 0.05f ? 7 : 0) : (int)std::lround((m - lo) / (hi - lo) * 7);
        out += bars[std::clamp(idx, 0, 7)];
    }
    return out;
}

void analyse(Trace& t) {
    if (t.v.empty()) return;
    t.min = *std::min_element(t.v.begin(), t.v.end());
    t.max = *std::max_element(t.v.begin(), t.v.end());
    double sum = 0;
    for (float x : t.v) sum += x;
    t.mean = (float)(sum / (double)t.v.size());
    float range = t.max - t.min;
    float mid = t.min + range / 2;
    size_t above = 0;
    for (float x : t.v) if (x > mid) above++;
    t.duty = range > 0.05f ? (double)above / (double)t.v.size() : (t.mean > 0.05f ? 1 : 0);
    // rising edges with hysteresis
    std::vector<double> rises;
    if (range > 0.05f) {
        float hiT = t.min + range * 0.6f, loT = t.min + range * 0.4f;
        bool high = t.v[0] > mid;
        for (size_t i = 1; i < t.v.size(); i++) {
            if (!high && t.v[i] > hiT) { high = true; rises.push_back((double)i * t.dt); }
            else if (high && t.v[i] < loT) high = false;
        }
    }
    t.cycles = rises.size() >= 2 ? (int)rises.size() - 1 : 0;
    t.freq = t.cycles ? t.cycles / (rises.back() - rises.front()) : 0;
    t.wave = sparkline(t.v, std::min(t.min, 0.f), t.max, 48);
}

}  // namespace

bool probeResolve(const Document& doc, const Connectivity& c, const std::string& ref, std::string* err) {
    Target t;
    return resolve(doc, c, ref, t, err);
}

ProbeRun probe(const Document& doc, const Connectivity& c, const std::vector<std::string>& refs, double seconds, double settle,
               const std::set<int>& pressed) {
    ProbeRun run;
    std::vector<Target> targets(refs.size());
    for (size_t i = 0; i < refs.size(); i++) {
        Trace t;
        t.ref = refs[i];
        resolve(doc, c, refs[i], targets[i], nullptr);
        t.unit = targets[i].net >= 0 ? "V" : targets[i].unit;
        run.traces.push_back(t);
    }
    Simulator sim;
    const double dt = 0.004;
    seconds = std::clamp(seconds, 0.05, 30.0);
    settle = std::clamp(settle, 0.0, 10.0);
    std::set<int> damaged;
    std::set<std::string> warnings;
    for (double tt = 0; tt < settle - 1e-9; tt += 0.02) sim.step(doc, c, pressed, std::min(0.02, settle - tt));
    int n = (int)std::lround(seconds / dt);
    for (int k = 0; k < n; k++) {
        SimResult r = sim.step(doc, c, pressed, dt);
        for (int id : r.damaged) damaged.insert(id);
        for (auto& w : r.warnings) warnings.insert(w);
        for (size_t i = 0; i < targets.size(); i++) {
            Trace& t = run.traces[i];
            t.dt = dt;
            const Target& g = targets[i];
            float v = 0;
            if (g.net >= 0) v = g.net < (int)r.netVoltage.size() ? (float)r.netVoltage[(size_t)g.net] : 0;
            else if (g.part >= 0) {
                if (auto it = r.brightness.find(g.part); it != r.brightness.end()) { v = it->second; if (t.unit.empty()) t.unit = "brightness"; }
                else if (auto a = r.activity.find(g.part); a != r.activity.end()) { v = a->second; if (t.unit.empty()) t.unit = "activity"; }
                else if (auto s = r.segments.find(g.part); s != r.segments.end() && !s->second.empty()) {
                    float m = 0;
                    for (float x : s->second) m = std::max(m, x);
                    v = m;
                    if (t.unit.empty()) t.unit = "brightness";
                }
            }
            t.v.push_back(v);
        }
    }
    for (auto& t : run.traces) {
        if (t.unit.empty()) t.unit = "brightness";
        analyse(t);
    }
    for (int id : damaged) if (const PartInst* p = doc.part(id)) run.damaged.push_back(p->label);
    run.warnings.assign(warnings.begin(), warnings.end());
    return run;
}
