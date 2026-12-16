// ProtoVirtuo — probes (signals over time). See probe.h.
//
// Ported from upstream designElectronics src/probe.cpp (MIT, © Nesara Hippla).
#include "probe.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>

#include "bench.h"
#include "partlib.h"
#include "resources/electrical_model.h"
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
    if (const PartInst* p = partByLabel(doc, ref)) {
        // An off LED or relay legitimately has no entry in the sparse result.
        // A bare reference to a resistor, for example, has no such reading.
        const std::string model = p->def ? p->def->sim : "";
        if (model == "led" || model == "seg7" || model == "rgbled") t.unit = "brightness";
        else if (model == "motor" || model == "buzzer" || model == "relay") t.unit = "activity";
        else {
            if (err) *err = ref + " has no brightness/activity reading; select a pin or a net for voltage";
            return false;
        }
        t.part = p->id;
        return true;
    }
    t.net = c.netByName(ref);
    if (t.net >= 0) return true;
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

std::string fmt(double v, const char* unit) {
    char b[48];
    double a = std::fabs(v);
    std::snprintf(b, sizeof b, a >= 100 ? "%.0f%s" : a >= 10 ? "%.1f%s" : "%.2f%s", v, unit);
    return b;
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
        resolve(doc, c, refs[i], targets[i], &t.error);
        t.unit = targets[i].net >= 0 ? "V" : targets[i].unit;
        run.traces.push_back(t);
    }
    Simulator sim;
    const double dt = 0.004;
    seconds = std::clamp(seconds, 0.05, 30.0);
    settle = std::clamp(settle, 0.0, 10.0);
    std::set<int> damaged;
    std::set<std::string> warnings;
    for (double tt = 0; tt < settle - 1e-9; tt += 0.02) {
        if (sim.step(doc, c, pressed, std::min(0.02, settle - tt)).solveFailed) {
            run.solveFailed = true;
            break;
        }
    }
    int n = (int)std::lround(seconds / dt);
    for (int k = 0; k < n && !run.solveFailed; k++) {
        SimResult r = sim.step(doc, c, pressed, dt);
        if (r.solveFailed) { run.solveFailed = true; break; }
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
            if ((g.net >= 0 && (g.net >= (int)r.measuredNets.size() || !r.measuredNets[(size_t)g.net])) ||
                !std::isfinite(v)) {
                t.error = t.ref + ": missing or non-finite signal";
                v = 0;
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

std::string fmtValue(double v, const std::string& unit) { return fmt(v, unit.c_str()); }

std::string specDescribe(const Spec& s) {
    bool volts = s.signal.find('.') != std::string::npos ||
                 (s.signal.size() > 1 && s.signal[0] == 'N' && std::isdigit((unsigned char)s.signal[1]));
    const char* vu = volts ? " V" : "";
    auto range = [&](const char* unit, double scale) {
        if (s.hi > 0) return fmt(s.lo * scale, "") + "–" + fmt(s.hi * scale, unit);
        return "≥ " + fmt(s.lo * scale, unit);
    };
    if (s.check == "frequency") return s.signal + " blinks at " + range(" Hz", 1);
    if (s.check == "duty") return s.signal + " is on " + range("%", 100) + " of the time";
    if (s.check == "mean") return s.signal + " averages " + range(vu, 1);
    if (s.check == "range") return s.signal + " stays within " + fmt(s.lo, "") + "–" + fmt(s.hi, vu);
    if (s.check == "swing") return s.signal + " swings by " + range(vu, 1);
    if (s.check == "no_damage") return "No part is overloaded";
    return s.signal + " " + s.check;
}

std::vector<SpecResult> checkSpecs(const Document& doc, const Connectivity& c) {
    std::vector<SpecResult> out(doc.specs.size());
    std::vector<std::string> refs;
    std::map<std::string, size_t> index;
    double seconds = 2;
    for (size_t i = 0; i < doc.specs.size(); i++) {
        const Spec& s = doc.specs[i];
        if (s.check == "no_damage") continue;
        std::string err;
        if (!probeResolve(doc, c, s.signal, &err)) {
            out[i].error = true;
            out[i].measured = err;
            continue;
        }
        if (!index.count(s.signal)) {
            index[s.signal] = refs.size();
            refs.push_back(s.signal);
        }
        if (s.check == "frequency" && s.lo > 0) seconds = std::max(seconds, std::min(10.0, 4 / s.lo));  // see a few cycles
    }
    ProbeRun run = probe(doc, c, refs, seconds, 0.5);
    for (size_t i = 0; i < doc.specs.size(); i++) {
        const Spec& s = doc.specs[i];
        SpecResult& r = out[i];
        if (r.error) continue;
        if (run.solveFailed) {
            r.error = true;
            r.measured = "simulation failed";
            continue;
        }
        auto inRange = [&](double v) { return v >= s.lo - 1e-9 && (s.hi <= 0 || v <= s.hi + 1e-9); };
        if (s.check == "no_damage") {
            r.pass = run.damaged.empty();
            r.measured = r.pass ? "OK" : "overloaded: ";
            for (size_t k = 0; k < run.damaged.size(); k++) r.measured += (k ? ", " : "") + run.damaged[k];
            continue;
        }
        const Trace& t = run.traces[index[s.signal]];
        if (!t.error.empty()) {
            r.error = true;
            r.measured = t.error;
            continue;
        }
        std::string unitStr = t.unit == "V"               ? " V"
                              : (t.unit.empty() || t.unit == "brightness" || t.unit == "activity") ? ""
                              : (t.unit == "%")        ? "%"
                                                       : " " + t.unit;
        const char* u = unitStr.c_str();
        r.wave = t.wave;
        if (!t.v.empty()) {
            float lo = std::min(t.min, 0.f), hi = std::max(t.max, lo + 1e-3f);
            size_t w = std::min<size_t>(48, t.v.size());
            for (size_t k = 0; k < w; k++) {
                size_t a = t.v.size() * k / w, b = std::max(a + 1, t.v.size() * (k + 1) / w);
                double sum = 0;
                for (size_t q = a; q < b; q++) sum += t.v[q];
                r.shape.push_back(std::clamp((float)((sum / (double)(b - a) - lo) / (hi - lo)), 0.f, 1.f));
            }
        }
        if (s.check == "frequency") {
            r.pass = inRange(t.freq);
            r.value = t.freq;
            r.unit = " Hz";
            r.measured = t.freq > 0 ? fmt(t.freq, " Hz")
                                    : (t.mean > 0.05f ? "steady, not blinking (" + fmt(t.mean, u) + ")" : "off, not blinking");
        } else if (s.check == "duty") {
            r.pass = inRange(t.duty);
            r.value = t.duty * 100;
            r.unit = "%";
            r.measured = fmt(t.duty * 100, "%");
        } else if (s.check == "mean") {
            r.pass = inRange(t.mean);
            r.value = t.mean;
            r.unit = u;
            r.measured = fmt(t.mean, u);
        } else if (s.check == "range") {
            r.pass = t.min >= s.lo - 1e-6 && t.max <= s.hi + 1e-6;
            r.minimum = t.min;
            r.value = t.max;
            r.unit = u;
            r.measured = fmt(t.min, "") + "–" + fmt(t.max, u);
        } else if (s.check == "swing") {
            r.pass = inRange(t.max - t.min);
            r.value = t.max - t.min;
            r.unit = u;
            r.measured = fmt(t.max - t.min, u);
        } else {
            r.error = true;
            r.measured = "unknown check '" + s.check + "'";
        }
    }
    return out;
}

namespace {

// A group shares a direction, not a magnitude. For example, a 1% and a 5%
// resistor move by 1% and 5% respectively in the same case.
struct SweepAxis {
    const char* name;
    const char* property;
    struct Item {
        size_t index;
        double value, pct;
    };
    std::vector<Item> items;
    double minPct = 100, maxPct = 0;

    std::string describe(const char* sign) const {
        char text[72];
        if (minPct == maxPct) std::snprintf(text, sizeof text, "%s %s%g%%", name, sign, minPct);
        else std::snprintf(text, sizeof text, "%s %s(%g–%g%%)", name, sign, minPct, maxPct);
        return text;
    }
};

double tolerancePct(const std::string& text, double fallback) {
    if (text.empty()) return fallback;
    const char* p = text.c_str();
    auto skipSpace = [](const char*& s) { while (std::isspace((unsigned char)*s)) ++s; };
    skipSpace(p);
    if (text.compare(p - text.c_str(), 2, "±") == 0) p += 2;
    else if (text.compare(p - text.c_str(), 3, "+/-") == 0) p += 3;
    char* end = nullptr;
    double pct = std::strtod(p, &end);
    if (end == p || !std::isfinite(pct)) return -1;
    p = end;
    skipSpace(p);
    if (*p == '%') ++p;
    skipSpace(p);
    return *p ? -1 : pct;
}

void appendField(std::string& text, const std::string& field) {
    if (!text.empty()) text += ", ";
    text += field;
}

}  // namespace

std::function<bool()> makeStressScan(const Document& doc, StressResult& result) {
    result = {};
    result.specs.resize(doc.specs.size());
    if (doc.specs.empty()) return [] { return true; };

    SweepAxis resistance{"R", "resistance", {}}, capacitance{"C", "capacitance", {}}, supply{"V", "voltage", {}};
    for (size_t i = 0; i < doc.parts.size(); ++i) {
        const auto& part = doc.parts[i];
        if (!part.def) continue;
        const auto& model = part.def->sim;
        SweepAxis* axis;
        double fallback = 10;
        if (model == "resistor") {
            axis = &resistance;
            fallback = 5;
        } else if (model == "capacitor") {
            axis = &capacitance;
            if (part.type.find("electrolytic") != std::string::npos) fallback = 20;
        } else if (model == "battery" || (model == "utp1306" && part.prop("output") == "On")) {
            axis = &supply;
        } else {
            if (model == "inductor") result.note = "L excluded: the real-time solver uses only series resistance.";
            continue;
        }

        // Use the same frozen definition, parameters and defaults as the solver.
        // Invalid input cannot establish that all the cases pass.
        pv::ElectricalModelIR ir;
        pv::ValidationReport report;
        const double pct = tolerancePct(part.prop("tolerance"), fallback);
        if (pct < 0 || pct >= 100 || !pv::resolveElectricalModel(*part.def, part.props, ir, report)) {
            for (auto& row : result.specs) {
                row.error = true;
                row.errorAt = part.label;
                row.errorMessage = pct < 0 || pct >= 100 ? "invalid tolerance (expected 0 to <100%)" : "invalid electrical parameters";
            }
            return [] { return true; };
        }
        const double value = model == "utp1306" ? bench::volts(part.effectiveProps()) : ir.value(axis->property);
        if (pct == 0 || value == 0) continue;
        axis->items.push_back({i, value, pct});
        axis->minPct = std::min(axis->minPct, pct);
        axis->maxPct = std::max(axis->maxPct, pct);
    }
    for (auto axis : {&resistance, &capacitance, &supply})
        if (!axis->items.empty()) appendField(result.axes, axis->describe("±"));

    // Nominal plus 2 R × 2 C × 3 supply combinations, at most 13 cases.
    struct Case { int r, c, v; };
    std::vector<Case> cases{{0, 0, 0}};
    const std::vector<int> fixed{0}, ends{-1, 1}, levels{-1, 0, 1};
    for (int r : resistance.items.empty() ? fixed : ends)
        for (int c : capacitance.items.empty() ? fixed : ends)
            for (int v : supply.items.empty() ? fixed : levels)
                if (r || c || v) cases.push_back({r, c, v});
    result.total = (int)cases.size();
    Connectivity conn;
    conn.buildForProject(doc);
    return [&doc, &result, candidate = doc, conn = std::move(conn), cases = std::move(cases),
            resistance = std::move(resistance), capacitance = std::move(capacitance), supply = std::move(supply)]() mutable {
        if (result.corners == result.total) return true;
        const auto [r, c, v] = cases[(size_t)result.corners];
        std::string label, invalid;
        auto set = [&](const SweepAxis& axis, int direction) {
            if (direction) appendField(label, axis.describe(direction > 0 ? "+" : "−"));
            for (const auto& item : axis.items) {
                auto& part = candidate.parts[item.index];
                if (!direction) {
                    part.props = doc.parts[item.index].props;
                    continue;
                }
                char scaled[48];
                std::snprintf(scaled, sizeof scaled, "%.17g", item.value * (1 + direction * item.pct / 100));
                part.props[axis.property] = scaled;
                // A silently clamped corner is not a tested corner.
                pv::ElectricalModelIR ir;
                pv::ValidationReport report;
                if (!pv::resolveElectricalModel(*part.def, part.props, ir, report))
                    invalid = part.label + ": outside model limits";
            }
        };
        set(resistance, r);
        set(capacitance, c);
        set(supply, v);
        if (label.empty()) label = "nominal";
        ++result.corners;
        auto measured = invalid.empty() ? checkSpecs(candidate, conn) : std::vector<SpecResult>{};
        for (size_t i = 0; i < result.specs.size(); ++i) {
            auto& row = result.specs[i];
            if (!invalid.empty() || measured[i].error) {
                if (!row.error) {
                    row.error = true;
                    row.errorAt = label;
                    row.errorMessage = invalid.empty() ? measured[i].measured : invalid;
                }
                continue;
            }
            const auto& m = measured[i];
            const double low = doc.specs[i].check == "range" ? m.minimum : m.value;
            row.lo = row.samples ? std::min(row.lo, low) : low;
            row.hi = row.samples ? std::max(row.hi, m.value) : m.value;
            row.unit = m.unit;
            ++row.samples;
            if (!m.pass && row.failsAt.empty()) {
                row.failsAt = label;
                row.failMeasured = m.measured;
            }
        }
        if (result.corners == 1) result.nominal = std::move(measured);
        if (result.corners < result.total) return false;
        for (auto& row : result.specs)
            row.holds = !row.error && row.samples == result.corners && row.failsAt.empty();
        return true;
    };
}

StressResult stressSpecs(const Document& doc) {
    StressResult result;
    auto advance = makeStressScan(doc, result);
    while (!advance()) {}
    return result;
}
