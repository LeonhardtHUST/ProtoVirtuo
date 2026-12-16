// Transient circuit simulator.
//
// Modified nodal analysis with Norton-equivalent sources (so a plain, possibly
// non-symmetric, conductance matrix suffices), backward-Euler capacitors and
// piecewise-linear / behavioural device models whose discrete states (diode
// on/off, op-amp saturation, logic levels, 555 latch, flip-flops, counters…)
// are iterated to consistency every time step. Part models and their pin
// mapping come from PartDef::sim / PartDef::simParams, so custom parts can be
// simulated too (see docs/FILE_FORMAT.md).
#include <array>
#include <memory>
#include <random>
#include <set>
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <cstdlib>

#include "tools.h"
#include "bench.h"
#include "sds_trigger.h"
#include "sds_serial_trigger.h"
#include <deque>
#include "arduino.h"
#include "i18n.h"

// T09: controlled electrical model table, validated model IR and the shared
// conductive graph (T10) island plan. Header-only; see resources/electrical_model.h.
#define PV_ELECTRICAL_GRAPH 1
#include "resources/electrical_model.h"

namespace {

// ---------------------------------------------------------------------------
// Linear system
// ---------------------------------------------------------------------------
struct Stamp {
    // One recorded stamp, so the current flowing through a device can be computed from
    // the final solution (see the replay in step()). `part` attributes it to its model.
    struct Rec {
        int kind = 0;  // 0 conductance, 1 current source, 2 VCCS, 3 controlled output
        int part = -1;
        int a = -1, b = -1, cp = -1, cn = -1;
        double x = 0, y = 0;  // cond: g / cur: amps / vccs: gm, i0 / lin: go, k0
        std::vector<std::pair<int, double>> terms;  // lin: the driven voltage terms
    };
    std::vector<double> G, I;
    int n = 0;
    int owner = -1;         // part whose model is being stamped (-1: infrastructure)
    std::vector<Rec> recs;  // cleared by init(), replayed after the solve
    void init(int nn) { n = nn; G.assign((size_t)n * n, 0); I.assign((size_t)n, 0); owner = -1; recs.clear(); }
    double& g(int r, int c) { return G[(size_t)r * n + c]; }
    // Node -1 is ground; node -2 is a floating (unconnected) pin and any element touching it is ignored.
    static bool fl(int n) { return n == -2; }
    void cond(int a, int b, double gg) {
        if (fl(a) || fl(b)) return;
        if (owner >= 0) recs.push_back({0, owner, a, b, -1, -1, gg, 0, {}});
        if (a >= 0) g(a, a) += gg;
        if (b >= 0) g(b, b) += gg;
        if (a >= 0 && b >= 0) { g(a, b) -= gg; g(b, a) -= gg; }
    }
    // current source pushing i amps out of a, into b
    void cur(int a, int b, double i) {
        if (fl(a) || fl(b)) return;
        if (owner >= 0) recs.push_back({1, owner, a, b, -1, -1, i, 0, {}});
        if (a >= 0) I[(size_t)a] -= i;
        if (b >= 0) I[(size_t)b] += i;
    }
    // Norton source: V(plus) - V(minus) = v through r
    void vsrc(int minus, int plus, double v, double r) { cond(minus, plus, 1 / r); cur(minus, plus, v / r); }
    // Controlled output: drives `out` towards  sum(c_k * V(n_k)) + k0  through 1/go (current from true ground)
    void lin(int out, const std::vector<std::pair<int, double>>& terms, double k0, double go) {
        if (out < 0) return;
        if (owner >= 0) recs.push_back({3, owner, out, -1, -1, -1, go, k0, terms});
        g(out, out) += go;
        for (auto& t : terms) if (t.first >= 0) g(out, t.first) -= go * t.second;
        I[(size_t)out] += go * k0;
    }
    // VCCS: current gm*(V(cp)-V(cn)) + i0 flowing from node a to node b through the device
    void vccs(int a, int b, int cp, int cn, double gm, double i0) {
        if (fl(a) || fl(b)) return;
        if (owner >= 0) recs.push_back({2, owner, a, b, cp, cn, gm, i0, {}});
        if (a >= 0) { if (cp >= 0) g(a, cp) += gm; if (cn >= 0) g(a, cn) -= gm; I[(size_t)a] -= i0; }
        if (b >= 0) { if (cp >= 0) g(b, cp) -= gm; if (cn >= 0) g(b, cn) += gm; I[(size_t)b] += i0; }
    }
    bool solve(std::vector<double>& x) {
        std::vector<double> A = G, b = I;
        int N = n;
        for (int c = 0; c < N; c++) {
            int piv = c;
            double best = std::fabs(A[(size_t)c * N + c]);
            for (int r = c + 1; r < N; r++) {
                double v = std::fabs(A[(size_t)r * N + c]);
                if (v > best) { best = v; piv = r; }
            }
            if (best < 1e-18) return false;
            if (piv != c) {
                for (int k = 0; k < N; k++) std::swap(A[(size_t)c * N + k], A[(size_t)piv * N + k]);
                std::swap(b[(size_t)c], b[(size_t)piv]);
            }
            double d = A[(size_t)c * N + c];
            for (int r = c + 1; r < N; r++) {
                double f = A[(size_t)r * N + c] / d;
                if (f == 0) continue;
                double* rr = &A[(size_t)r * N];
                const double* cr = &A[(size_t)c * N];
                for (int k = c; k < N; k++) rr[k] -= f * cr[k];
                b[(size_t)r] -= f * b[(size_t)c];
            }
        }
        x.assign((size_t)N, 0);
        for (int r = N - 1; r >= 0; r--) {
            double s = b[(size_t)r];
            for (int k = r + 1; k < N; k++) s -= A[(size_t)r * N + k] * x[(size_t)k];
            x[(size_t)r] = s / A[(size_t)r * N + r];
        }
        return true;
    }
};

// ---------------------------------------------------------------------------
// simParams parsing:  "KEY=val;KEY2=a,b;ITEM args;ITEM args"
//
// The grammar and the model table live in resources/electrical_model.h so the
// simulator, the exporter and the validator parse exactly the same description.
// ---------------------------------------------------------------------------
using Item = pv::ElectricalItem;
using Params = pv::ElectricalParams;

std::string trim(std::string s) {
    while (!s.empty() && s.front() == ' ') s.erase(s.begin());
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) { out.push_back(trim(cur)); cur.clear(); }
        else cur += c;
    }
    if (!trim(cur).empty()) out.push_back(trim(cur));
    return out;
}

Params parseParams(const std::string& s) { return pv::parseElectricalParams(s); }

const Params& paramsFor(const PartDef* d) {
    static std::unordered_map<const PartDef*, Params> cache;
    auto it = cache.find(d);
    if (it != cache.end()) return it->second;
    if (cache.size() > 2000) cache.clear();
    return cache[d] = parseParams(d->simParams);
}

// The forward voltage is model data (resources/electrical/models.v1.json), not a
// second hard-coded table: the simulator and the SPICE exporter share it.
double ledVf(const std::string& color) { return pv::electricalLedForwardVoltage(color); }

double powerRating(const std::string& s) {
    if (s.find("1/8") != std::string::npos) return 0.125;
    if (s.find("1/4") != std::string::npos) return 0.25;
    if (s.find("1/2") != std::string::npos) return 0.5;
    double v = std::atof(s.c_str());
    return v > 0 ? v : 0.25;
}

// 7-segment patterns for 0-9 (bits a..g)
const int kSeg[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};

// ---- programs on microcontroller boards ----

// Part pin whose name is `n` or starts with `n/` ("D1" matches "D1/TX").
int pinNamed(const PartDef& d, const std::string& n) {
    for (size_t i = 0; i < d.pins.size(); i++) {
        const std::string& pn = d.pins[i].name;
        if (pn == n || (pn.size() > n.size() && pn.compare(0, n.size(), n) == 0 && pn[n.size()] == '/')) return (int)i;
    }
    return -1;
}

// Board family profiles are model data (resources/electrical_model.h). The
// profile is folded into the electrical definition identity, so a document that
// froze its board definition does not follow a later table change.
std::string boardFamily(const std::string& t) { return pv::electricalBoardFamilyOf(t).family; }

ard::BoardInfo boardInfoFor(const PartDef& d, double vio) {
    ard::BoardInfo b;
    const std::string& t = d.type;
    const pv::ElectricalBoardFamily profile = pv::electricalBoardFamilyOf(t);
    b.family = profile.family;
    b.vref = vio;
    b.intBits = profile.intBits;
    b.adcBits = profile.adcBits;
    b.ledBuiltin = profile.ledBuiltin;
    long a0 = 14;
    if (t == "arduino_mega2560" || t == "arduino_due") a0 = 54;
    else if (t == "arduino_leonardo" || t == "arduino_micro" || t == "arduino_pro_micro") a0 = 18;
    else if (b.family == "esp32") a0 = 36;
    else if (b.family == "rp2040" && t != "nano_rp2040") a0 = 26;
    else if (b.family == "esp8266") a0 = 17;
    else if (t == "mkr_wifi_1010") a0 = 15;
    for (int i = 0; i < 16; i++) b.constants["A" + std::to_string(i)] = a0 + i;
    if (b.family == "stm32") {  // PA0…PC15
        for (int port = 0; port < 3; port++)
            for (int bit = 0; bit < 16; bit++) b.constants[std::string("P") + (char)('A' + port) + std::to_string(bit)] = 1000 + port * 16 + bit;
        for (int i = 0; i < 8; i++) b.constants["A" + std::to_string(i)] = 1000 + i;  // A0 = PA0
        b.ledBuiltin = 1000 + 2 * 16 + 13;                                               // PC13
    }
    static const std::map<long, std::string> esp8266 = {{16, "D0"}, {5, "D1"}, {4, "D2"}, {0, "D3"}, {2, "D4"}, {14, "D5"}, {12, "D6"},
                                                        {13, "D7"}, {15, "D8"}, {3, "RX"}, {1, "TX"}, {17, "A0"}};
    if (b.family == "esp8266")
        for (auto& kv : esp8266) if (kv.second[0] == 'D') b.constants[kv.second] = kv.first;
    const PartDef* def = &d;
    std::string family = b.family;
    b.resolvePin = [def, family, t, a0](long n) -> int {
        auto tryName = [&](const std::string& nm) { return pinNamed(*def, nm); };
        if (family == "esp8266") {
            auto it = esp8266.find(n);
            return it == esp8266.end() ? -1 : tryName(it->second);
        }
        if (family == "stm32" && n >= 1000) {
            long port = (n - 1000) / 16, bit = (n - 1000) % 16;
            return tryName(std::string(1, (char)('A' + port)) + std::to_string(bit));
        }
        if (t == "atmega328p") {
            if (n < 8) return tryName("PD" + std::to_string(n));
            if (n < 14) return tryName("PB" + std::to_string(n - 8));
            if (n < 20) return tryName("PC" + std::to_string(n - 14));
            return -1;
        }
        if (t == "attiny85") return n < 6 ? tryName("PB" + std::to_string(n)) : -1;
        if (t == "attiny84") return n < 8 ? tryName("PA" + std::to_string(n)) : n < 11 ? tryName("PB" + std::to_string(10 - n)) : -1;
        if (n >= a0 && n < a0 + 16 && family != "esp32" && family != "rp2040") {
            int k = tryName("A" + std::to_string(n - a0));
            if (k >= 0) return k;
        }
        for (const std::string& prefix : {"D", "GPIO", "GP", "IO", "", "PIN"}) {
            int k = tryName(prefix + std::to_string(n));
            if (k >= 0) return k;
        }
        return -1;
    };
    return b;
}

}  // namespace

// Public name for the LED forward voltage used by the SPICE export as well.
double ledForwardVoltage(const std::string& color) { return ledVf(color); }

// ---------------------------------------------------------------------------
// Simulator
// ---------------------------------------------------------------------------

struct Simulator::Impl {
    // A private, reproducible stream. Two uniforms give triangular noise
    // with unit RMS and a hard bound of sqrt(6) standard deviations.
    std::minstd_rand noise;
    double randomSample() {
        double first = noise();
        return (first-noise()) * (std::sqrt(6.) / (noise.max()-noise.min()));
    }
    struct PState {
        struct Sample { double t; std::array<float,4> v; };
        struct Interval {
            double t;
            std::array<float,4> v, low, high;
            std::array<double,4> sum{};
            double duration = 0, trigger = -1;
            bool limited = false;
            std::array<float,4> last{};
            float triggerSample = 0;
        };
        struct Sweep {
            std::deque<Interval> history;
            std::deque<Sample> recent;
            double triggerAt = -1;
        } active;
        // Normal mode retains the last complete acquisition while waiting,
        // even when the next valid edge is many screen widths away.
        std::unique_ptr<Sweep> held;
        sds::Trigger advanced;
        sds::SerialTrigger serial;
        int depth = 2500;
        double recordSpan = 0, origin = 0, delay = 0;
        double pretrigger() const { return recordSpan/2 - delay; }
        double posttrigger() const { return recordSpan/2 + delay; }
        double pulseStart = -1, width = 0;
        double triggerScale = 1, holdoff = 0, nextTrigger = 0, triggerLow = 0, previousTrigger = 0, previousTriggerTime = -1;
        std::string triggerCoupling;
        bool qualified = false;
        std::string when;
        int triggerSource = -1;
        bool falling = false;
        double level = 0;
        std::array<std::string,4> coupling;
        bool peak = false, scan = false, normal = false, singleComplete = false;
        int averageCount = 0, averageTarget = 0;
        double noisePercent = 0;
        std::array<double,4> noiseRms{};
        std::array<double,4> quantum{};
        std::array<double,4> bandwidth{50e6,50e6};
        std::array<bool,4> inverted{};

        // Average independent sweeps, not successive simulation frames. The
        // trigger can land between solver samples and dt may vary each frame.
        // Re-time each record onto the same horizontal sample positions.
        void averageSweep() {
            const int points = depth;
            if (!held) {
                held = std::make_unique<Sweep>();
                held->history.resize(points);
            }
            averageCount = std::min(averageCount+1,averageTarget);
            const auto& input = active.history;
            const double period = recordSpan / points;
            const double start = active.triggerAt - pretrigger();
            auto& result = held->history;
            held->triggerAt = active.triggerAt;
            held->recent.clear();
            size_t right = 0;
            for (int i=0; i<points; ++i) {
                auto& bin = result[i];
                bin.t = start + (i+.5)*period;
                bin.duration = period;
                while (right+1<input.size() && input[right].t<bin.t) ++right;
                const auto& a = input[right ? right-1 : 0];
                const auto& b = input[right];
                double u = b.t>a.t ? std::clamp((bin.t-a.t)/(b.t-a.t),0.,1.) : 0.;
                bin.limited |= a.limited || b.limited;
                double trigger = a.triggerSample + u*(b.triggerSample-a.triggerSample);
                bin.triggerSample += (trigger-bin.triggerSample)/averageCount;
                for (int k=0;k<4;++k) {
                    const double value = a.v[k] + u*(b.v[k]-a.v[k]);
                    // Arithmetic mean for the first N records, then a running
                    // average with gain 1/N and bounded memory in continuous Run.
                    if (averageCount==1) bin.v[k] = value;
                    else bin.v[k] += (value-bin.v[k])/averageCount;
                    bin.low[k] = bin.high[k] = bin.last[k] = bin.v[k];
                    bin.sum[k] = bin.v[k]*period;
                }
                held->recent.push_back({bin.t,bin.v});
            }
        }
        void clearRecord() {
            pulseStart = -1;
            advanced.reset();
            serial.reset();
            previousTriggerTime = -1;
            nextTrigger = 0;
            qualified = false;
            averageCount = 0;
            active.history.clear();
            active.recent.clear();
            active.triggerAt = -1;
            held.reset();
            singleComplete = false;
        }
        Acquisition mode = Acquisition::Run;
        std::vector<double> d;
        std::vector<int> b;
        double& D(size_t i) { if (d.size() <= i) d.resize(i + 1, 0); return d[i]; }
        int& B(size_t i) { if (b.size() <= i) b.resize(i + 1, 0); return b[i]; }
    };
    std::map<int, PState> st;
    std::map<int, double> lastNetV;  // previous solution, the starting point of the next step
    // programs running on microcontroller boards
    struct Program {
        std::unique_ptr<ard::Sketch> sketch;
        std::string source, type;
        bool ok = false;
        ard::CompileError err;
    };
    std::map<int, Program> programs;
    std::map<int, std::string> pendingSerialIn;
};

Simulator::Simulator() : impl_(new Impl) {}
Simulator::~Simulator() { delete impl_; }
void Simulator::reset() { impl_->st.clear(); impl_->lastNetV.clear(); impl_->programs.clear(); time = 0; }
void Simulator::acquire(int id, Acquisition mode) {
    auto& ps = impl_->st[id];
    if (mode != Acquisition::Stop) ps.clearRecord();
    ps.mode = mode;
}
void Simulator::forceTrigger(int id) {
    auto& ps = impl_->st[id];
    if (ps.mode != Acquisition::Stop && !ps.scan) ps.active.triggerAt = time;
}
Simulator::Acquisition Simulator::acquisition(int id) const {
    auto it = impl_->st.find(id);
    return it == impl_->st.end() ? Acquisition::Run : it->second.mode;
}
void Simulator::serialInput(int partId, const std::string& text) { impl_->pendingSerialIn[partId] += text; }

SimResult Simulator::step(const Document& doc, const Connectivity& conn, const std::set<int>& pressed, double seconds, bool live,
                          const pv::vep::Window& ports) {
    SimResult res;
    res.ran = true;
    int nets = conn.numNets();
    res.netVoltage.assign((size_t)nets, 0);
    res.measuredNets.resize((size_t)nets);

    std::vector<const PartInst*> parts;
    using pv::vep::Mode;
    std::set<int> coupled;
    for (const auto& p : doc.parts) {
        if (!p.def || p.def->sim.empty()) continue;
        if (p.virtualElectrical()) {
            auto entry = ports.find(p.id);
            if (entry == ports.end()) continue;  // offline, even for node counting
            if (entry->second.mode != Mode::Observe) coupled.insert(p.id);
        }
        parts.push_back(&p);
    }

    // ---- electrical islands and per-island references (T09) ----
    //
    // The shared conductive graph (T10) decides what is conductively joined; a
    // device couples the conductors it touches, and each resulting island gets
    // exactly one 0 V reference. Two islands are independent systems even when
    // they use the same display name ("GND", "VCC"): a display name is not a
    // conductor key, so a second island is never shorted into the first. The
    // per-island references are tied through the common reference node (-1),
    // which is the contract's "one common step schedule and per-island reference
    // constraints": no element bridges two islands, so no current can flow
    // between them.
    pv::ElectricalIslandPlan islands = pv::planElectricalIslands(doc, conn, coupled);
    std::set<int> refNets = islands.referenceNets;
    int gnd = islands.primaryReference;  // kept for gndNet / return-path compatibility
    if (islands.islands.empty()) {
        // Degenerate document (or a legacy-semantics Connectivity): fall back to the
        // historical single reference so old callers keep working.
        for (int n = 0; n < nets && gnd < 0; n++) if (conn.netName(n) == "GND") gnd = n;
        for (auto* p : parts) {
            if (gnd >= 0) break;
            if (p->def->sim == "battery") gnd = conn.netOf(p->id, p->def->pinIndex("minus"));
        }
        for (auto* p : parts) {
            if (gnd >= 0) break;
            if (p->def->sim == "board") {
                for (size_t i = 0; i < p->def->pins.size(); i++)
                    if (p->def->pins[i].name == "GND") { gnd = conn.netOf(p->id, (int)i); break; }
            }
        }
        refNets.clear();
        if (gnd >= 0) refNets.insert(gnd);
    }

    // ---- nodes: nets touched by ≥2 simulated pins (others float harmlessly) ----
    std::map<int, int> pinsPerNet, observers;
    for (auto* p : parts)
        for (size_t i = 0; i < p->def->pins.size(); i++) {
            const int net = conn.netOf(p->id, (int)i);
            ++pinsPerNet[net];
            if (p->virtualElectrical() && !coupled.count(p->id)) ++observers[net];
        }
    std::unordered_map<int, int> nodeOf;
    for (auto& kv : pinsPerNet)
        if (kv.first >= 0 && !refNets.count(kv.first) && kv.second >= 2) { int id = (int)nodeOf.size(); nodeOf[kv.first] = id; }
    // A 1 nS numerical shunt is itself a 1 GΩ load. Keep the existing
    // stabilizer on pre-existing nodes outside actively coupled islands.
    std::vector<double> shunt(nodeOf.size(), 1e-9);
    for (auto [net, count] : observers) {
        auto node = nodeOf.find(net);
        if (node != nodeOf.end() && pinsPerNet[net] - count == 1) shunt[node->second] = 1e-16;
    }
    for (int id : coupled) {
        auto it = islands.partIsland.find(id);
        if (it == islands.partIsland.end()) continue;
        for (int net : islands.islands[it->second].nets) {
            auto node = nodeOf.find(net);
            if (node != nodeOf.end()) shunt[node->second] = 1e-16;
        }
    }
    const int FLOAT = -2;
    auto nodeOfPin = [&](const PartInst& p, int pin) -> int {
        if (pin < 0 || pin >= (int)p.def->pins.size()) return FLOAT;
        int net = conn.netOf(p.id, pin);
        if (refNets.count(net)) return -1;  // this island's reference
        auto it = nodeOf.find(net);
        return it == nodeOf.end() ? FLOAT : it->second;
    };
    // One validated electrical model IR per simulated part: the clamped parameter
    // values the solver uses are exactly the ones the exporter uses.
    static pv::ElectricalModelCache electricalCache;
    std::map<int, pv::ElectricalModelIR> electrical;
    for (auto* p : parts) {
        pv::ValidationReport report;
        pv::ElectricalModelIR ir;
        const pv::DefinitionRef ref = p->definition ? p->definition->ref() : pv::DefinitionRef{};
        electricalCache.resolve(ref, *p->def, p->props, ir, report, false);
        electrical[p->id] = std::move(ir);
    }
    // Resolve pin roles once, before updating any clocked state. An imported
    // definition may store the same electrical roles in a different order.
    struct PortNodes { int first, second, ref; };
    std::map<int, PortNodes> portNodes;
    for (const auto& [id, port] : ports) {
        const auto* p = doc.part(id);
        const bool pair = port.mode == Mode::TwoPort;
        int island = -1;
        auto contact = [&](const char* role) {
            const int pin = electrical.at(id).pinIndex(role);
            if (pin < 0) return FLOAT;
            const int net = conn.netOf(id, pin);
            auto owner = islands.netIsland.find(net);
            if (owner == islands.netIsland.end() || pinsPerNet[net] < 2 || observers[net] == pinsPerNet[net])
                return FLOAT;
            if (island < 0) island = owner->second;
            return island == owner->second ? nodeOfPin(*p, pin) : FLOAT;
        };
        if (p && p->virtualElectrical() && pair == (p->def->sim == "vep_twoport") && electrical.at(id).valid) {
            PortNodes nodes{contact(pair ? "plus1" : "plus"), pair ? contact("plus2") : -1,
                            contact(pair ? "com" : "minus")};
            if (nodes.first != FLOAT && nodes.second != FLOAT && nodes.ref != FLOAT) {
                portNodes.emplace(id, nodes);
                continue;
            }
        }
        res.solveFailed = true;
        res.message = "VEP: invalid, floating or unrelated reference at part " + std::to_string(id);
        return res;
    }
    // Nets a part model stamps against its own island reference (used by the
    // per-part current replay: KCL holds per island, not per document).
    auto referenceOfPart = [&](int partId) -> int {
        auto it = islands.partIsland.find(partId);
        if (it == islands.partIsland.end()) return gnd;
        return islands.islands[(size_t)it->second].referenceNet;
    };
    auto pinIdx = [](const PartInst& p, const std::string& tok) -> int {
        return pv::electricalPinIndex(*p.def, tok);
    };
    auto N = [&](const PartInst& p, const std::string& tok) { return nodeOfPin(p, pinIdx(p, tok)); };
    auto Nid = [&](const PartInst& p, const char* id) { return nodeOfPin(p, p.def->pinIndex(id)); };
    auto toks = [](const std::string& s) { return split(s, ','); };

    int n = (int)nodeOf.size();
    std::vector<std::string> unsupported;
    std::set<std::string> drivenOleds;  // OLEDs showing a sketch's drawing (so not "pinout only")
    for (auto& p : doc.parts) {
        if (!p.def || !p.def->sim.empty()) continue;
        if (p.def->isBreadboard || p.def->isBoard || !p.def->netProp.empty() || p.type == "via" || p.type == "hole" ||
            p.type.rfind("header", 0) == 0 || p.type == "crystal" || p.type == "test_probe")
            continue;
        unsupported.push_back(p.label);
    }
    bool anyCode = false;  // a board running a program still runs with nothing wired to it
    for (auto* p : parts)
        if ((p->def->sim == "board" || p->def->sim == "mcu") && p->code.find_first_not_of(" \t\r\n") != std::string::npos) anyCode = true;
    // Approximate a source-only regulator. CV droop stays below 5 mV at 6 A.
    constexpr double outputR = .0008;
    enum { CV = 0, CC = 1, Backfed = 2 };
    struct Supply {
        double setV, setI;
        bool on;
        double ovp, ocp;
        int rippleHz = 0;
        double v = setV, limit = setI;
        void advance(double time) {
            if (!rippleHz) return;
            // Optional sinusoidal stress test at the datasheet RMS limits.
            double wave = std::sqrt(2.) * std::sin(6.283185307179586*rippleHz*time);
            // Reduce the amplitude symmetrically near either rail. Rectifying
            // a clipped sine would deliver power even at a zero setpoint.
            v = setV + wave*std::min({.010,setV/std::sqrt(2.),(32.-setV)/std::sqrt(2.)});
            limit = setI + wave*std::min({.005,setI/std::sqrt(2.),(6.-setI)/std::sqrt(2.)});
        }
        double current(int mode, double voltage) const {
            return mode==CC ? limit : mode==Backfed ? 0 : std::max(0.,(v-voltage)/outputR);
        }
    };
    std::map<int, Supply> supplies;
    std::map<int, std::array<bench::Channel,2>> generators;
    static constexpr const char* inputs[]{"ch1","ch2","ch3","ch4"};
    struct Scope {
        double span, level;
        int source;
        bool falling;
        std::array<std::string,4> coupling;
        // A positive pulse starts on a rising edge. A negative pulse starts
        // on a falling edge. Compare at the opposite crossing, before binning.
        double event(Impl::PState& ps, double t0, double a, double t1, double b) const {
            bool rising = a < level && b >= level;
            bool down = a > level && b <= level;
            if (!rising && !down) return -1;
            double at = t0 + (t1-t0)*(level-a)/(b-a);
            if (falling ? down : rising) {
                if (ps.when.empty()) return at;
                ps.pulseStart = at;
            } else if (!ps.when.empty() && ps.pulseStart>=0) {
                double duration = at-ps.pulseStart;
                ps.pulseStart = -1;
                if (duration < 5e-9) return -1;
                bool equal = std::abs(duration-ps.width) <= .05*ps.width;
                if (whenMatches(ps.when,duration,ps.width,equal)) return at;
            }
            return -1;
        }
        static bool whenMatches(const std::string& op, double length, double width, bool equal) {
            if (op=="<") return length<width;
            if (op==">") return length>width;
            return op=="!=" ? !equal : equal;
        }
    };
    std::map<int, Scope> windows;
    double samplePeriod = 1;
    int budget=600;
    for (auto* p : parts) {
        if (p->def->sim == "utp1306") {
            auto props = p->effectiveProps();
            Supply dc{bench::volts(props), bench::amps(props), p->prop("mains") != "Off" && p->prop("output") == "On",
                      p->prop("ovpEnable") == "On" ? std::round(100 * bench::setting(props,"ovp",32,0,32))/100 : INFINITY,
                      p->prop("ocpEnable") == "On" ? std::round(1000 * bench::setting(props,"ocp",6,0,6))/1000 : INFINITY};
            if (dc.on) {
                dc.rippleHz = p->prop("ripple")=="100Hz" ? 100 : p->prop("ripple")=="120Hz" ? 120 : 0;
                if (dc.rippleHz) samplePeriod = std::min(samplePeriod,1./(64*dc.rippleHz));
            }
            // B(0) is the CV/CC regulator. B(1) latches protection until ON/OFF.
            if (!dc.on) impl_->st[p->id].B(1) = 0;
            supplies.emplace(p->id, dc);
            char display[64];
            std::snprintf(display, sizeof display, "CV %.2fV 0.000A", dc.v);
            res.meterText[p->id] = dc.on ? display : "OFF";
        } else if (p->def->sim == "sdg1032x") {
            auto props = p->effectiveProps();
            std::array<bench::Channel,2> channels{bench::Channel(props,0),bench::Channel(props,1)};
            for (auto& ch : channels) {
                if (ch.enabled) {
                    samplePeriod = std::min(samplePeriod, ch.samplePeriod());
                }
                else if (ch.invalidArb) res.warnings.push_back(p->label + ": invalid Arb samples");
            }
            generators.emplace(p->id, std::move(channels));
        } else if (p->scopeChannels()) {
            int channels = p->scopeChannels();
            const bool hd = channels==4;
            const auto trigger = p->prop("trigger");
            double span = 10 * bench::timeDiv(p->effectiveProps());
            windows[p->id] = {span, bench::setting(p->effectiveProps(),"level",0,-300,300),
                              trigger=="Free" && !(hd && p->prop("triggerType")=="Serial") ? -1 : hd && trigger=="CH4" ? 3 : hd && trigger=="CH3" ? 2 : int(trigger=="CH2"),
                              p->prop("slope")=="Falling",{p->prop("couple1"),p->prop("couple2"),p->prop("couple3"),p->prop("couple4")}};
            auto& ps = impl_->st[p->id];
            if (ps.mode != Acquisition::Stop) {
                const auto& scope = windows.at(p->id);
                bool average = p->prop("acquire")=="Average";
                bool peak = !average && span >= .05 && p->prop("acquire") != "Sample";
                bool normal = ps.mode == Acquisition::Run && scope.source>=0 && p->prop("triggerMode")=="Normal";
                bool scan = (hd ? span>=.5 && p->prop("roll")=="On" : span>=1) && ps.mode == Acquisition::Run && !normal;
                // Roll replaces triggered acquisition in slow Auto, but
                // Normal and Single still acquire complete aligned records.
                int count = average && !scan ? bench::averageChoices[bench::averageIndex(p->prop("averages"))] : 0;
                auto props = p->effectiveProps();
                const int depth=!hd?2500:p->prop("memoryDepth")=="1M"?1000000:
                                p->prop("memoryDepth")=="100k"?100000:10000;
                if (depth==1000000 && live) budget=4096;
                sds::SerialConfig serial;
                if (hd && p->prop("triggerType")=="Serial") serial=sds::SerialConfig(props);
                if (ps.serial.cfg.key()!=serial.key()) {
                    ps.serial.cfg=std::move(serial);
                    ps.clearRecord();
                }
                sds::Trigger advanced=hd?sds::Trigger(props):sds::Trigger{};
                if (ps.depth!=depth || ps.advanced.config()!=advanced.config()) {
                    ps.advanced=std::move(advanced);
                    ps.depth=depth;
                    ps.clearRecord();
                }
                double delay = scan || scope.source<0 ? 0 : bench::delay(props);
                std::string when = p->prop("triggerType")=="Pulse" ? p->prop("pulseWhen") : "";
                double width = when.empty() ? 0 : bench::pulseWidth(props);
                double noise = scopeNoiseEnabled ? std::clamp(scopeNoisePercent,0.,5.) : 0;
                std::array<double,4> rms{};
                for (int k=0;k<channels;++k)
                    if (noise && scope.coupling[k]!="GND") rms[k] = .01*noise*bench::voltsDiv(props,k);
                // Never mix settings within a record, including rolling peak
                // intervals and multi-sweep averages. STOP retains its samples.
                std::array<double,4> bw{}, quantum{};
                std::array<bool,4> inverted{};
                for (int k=0;k<channels;++k) {
                    auto suffix=std::to_string(k+1);
                    bw[k]=props["bw"+suffix]=="20MHz"?20e6:hd?200e6:50e6;
                    inverted[k]=props["invert"+suffix]=="On";
                    // Model one 12-bit step across eight displayed divisions.
                    if (hd) quantum[k]=bench::voltsDiv(props,k)*8/4096;
                }
                if (ps.quantum!=quantum) ps.clearRecord();
                ps.quantum=quantum;
                if (rms!=ps.noiseRms || bw!=ps.bandwidth || inverted!=ps.inverted) ps.clearRecord();
                ps.bandwidth = bw;
                ps.inverted = inverted;
                ps.noisePercent = noise;
                ps.noiseRms = rms;
                double holdoff = bench::setting(props,"holdoff",0,0,hd?30:10);
                if (holdoff!=ps.holdoff || ps.triggerCoupling!=props["triggerCoupling"]) ps.clearRecord();
                ps.triggerScale = bench::voltsDiv(props,scope.source);
                ps.holdoff = holdoff;
                ps.triggerCoupling = props["triggerCoupling"];
                if (delay!=ps.delay || when!=ps.when || width!=ps.width ||
                    count != ps.averageTarget || span != ps.recordSpan || ps.coupling != scope.coupling || ps.peak != peak ||
                    ps.scan != scan || ps.normal != normal) ps.clearRecord();
                ps.delay = delay;
                ps.when = when;
                ps.width = width;
                if (ps.triggerSource!=scope.source || ps.falling!=scope.falling || ps.level!=scope.level) {
                    if (count || !when.empty() || hd) ps.clearRecord();
                    for (auto& bin : ps.active.history) bin.trigger = -1;
                    ps.active.triggerAt = -1;
                    ps.triggerSource = scope.source;
                    ps.falling = scope.falling;
                    ps.level = scope.level;
                }
                ps.recordSpan = span;
                ps.coupling = scope.coupling;
                ps.averageTarget = count;
                ps.peak = peak;
                ps.scan = scan;
                ps.normal = normal;
            }
            if (ps.mode!=Acquisition::Stop || !hd)
                samplePeriod = std::min(samplePeriod, std::max(hd?2e-9:1e-9, span/(hd?ps.depth:500)));
        }
    }
    // A direct short can collapse both battery terminals into the reference
    // node. Even a zero-dimensional circuit then needs the overload check.
    const bool shortedBattery = n == 0 && std::any_of(parts.begin(), parts.end(), [&](const PartInst* p) {
        return p->def->sim == "battery" && Nid(*p, "plus") == -1 && Nid(*p, "minus") == -1;
    });
    if (n == 0 && !anyCode && supplies.empty() && !shortedBattery && ports.empty()) {
        res.message = parts.empty() ? "Nothing to simulate yet — add a battery or a board and some parts." : "Simulating (nothing is connected yet)";
        time += seconds;
        return res;
    }

    auto& ST = impl_->st;
    bool dynamic = !ports.empty();  // a static VEP window may be shorter than 1 ms

    // ---- programs on boards: compile when the code changes ----
    auto& programs = impl_->programs;
    std::set<int> withCode;
    for (auto* p : parts) {
        const std::string& m = p->def->sim;
        if (m != "board" && m != "mcu") continue;
        const std::string& src = p->code;
        if (src.find_first_not_of(" \t\r\n") == std::string::npos) continue;
        withCode.insert(p->id);
        auto& prog = programs[p->id];
        if ((prog.sketch || !prog.err.message.empty()) && prog.source == src && prog.type == p->type) continue;
        prog = Impl::Program();
        prog.source = src;
        prog.type = p->type;
        std::string fam = boardFamily(p->type);
        if (fam == "linux" || fam == "pic") {
            prog.err.line = 1;
            prog.err.message = fam == "linux" ? "Raspberry Pi programs (Python/Linux) can't run in the simulator yet - use Pin outputs"
                                              : "PIC programs can't run in the simulator - use Pin outputs";
            continue;
        }
        prog.sketch = std::make_unique<ard::Sketch>();
        double vio = paramsFor(p->def.get()).num("IO", 5);
        prog.ok = prog.sketch->compile(src, boardInfoFor(*p->def, vio), prog.err);
    }
    for (auto it = programs.begin(); it != programs.end();) it = withCode.count(it->first) ? std::next(it) : programs.erase(it);
    for (auto& kv : programs) if (kv.second.ok) dynamic = true;
    for (auto& kv : impl_->pendingSerialIn)
        if (programs.count(kv.first) && programs[kv.first].ok) programs[kv.first].sketch->serialInput(kv.second);
    impl_->pendingSerialIn.clear();
    for (auto* p : parts) {
        const std::string& m = p->def->sim;
        if (m == "capacitor" || m == "555" || m == "logic" || m == "relay") dynamic = true;
    }
    // Stateful linear elements integrate with backward Euler, so the step must stay
    // well below their own time constant: a 1 ms step on a 1 ms RC over-damps the
    // transient (4.84 V instead of 4.97 V after 5 ms) and the simulator would no
    // longer agree with SPICE on the same circuit. Cap the internal substep at
    // 250 us when the circuit carries a capacitor or inductor. `dt` is derived from
    // the executed substep count, so a frame advances exactly `seconds` (the old
    // fixed 1 ms could run slightly past the requested time).
    bool stateful = false;
    for (auto* p : parts) {
        const std::string& m = p->def->sim;
        if (m == "capacitor" || m == "inductor") stateful = true;
    }
    // Slow down the interactive clock at short time bases. Batch callers keep
    // their requested end time and get a diagnostic if the budget is exhausted.
    dynamic |= !windows.empty() || samplePeriod < 1;
    const double substep = std::min(samplePeriod, stateful ? 2.5e-4 : 1e-3);
    if (live) seconds = std::min(seconds, budget * samplePeriod);
    else if (seconds > 600 * samplePeriod && samplePeriod < 1)
        res.notes.push_back("Instrument sampling limited by substep budget");
    int steps = dynamic ? (int)std::clamp(std::ceil(seconds / substep), 1.0, double(budget)) : 1;
    double dt = dynamic ? seconds / steps : std::max(seconds, 1e-3);

    // Start from the previous solution: models that check their supply (op-amps,
    // logic, MCUs) then see the circuit as it was, not as all zeros.
    std::vector<double> x((size_t)n, 0);
    for (auto& kv : nodeOf) {
        auto it = impl_->lastNetV.find(kv.first);
        if (it != impl_->lastNetV.end()) x[(size_t)kv.second] = it->second;
    }
    auto V = [&](int node) { return node >= 0 ? x[(size_t)node] : 0.0; };
    Stamp S;
    std::map<int, double> ledAccum;
    std::map<int, std::vector<double>> segAccum;
    std::map<int, std::array<double, 3>> rgbAccum;
    double totalT = 0;
    bool solveFailed = false;
    bool anySource = false;
    int finalIters = 0;
    char buf[200];

    for (int stepI = 0; stepI < steps; stepI++) {
        double t = time + dt * (stepI + 1);
        for (auto& supply : supplies) supply.second.advance(t);
        // run each board's program up to this millisecond (inputs see the last solution)
        for (auto* pp : parts) {
            auto it = programs.find(pp->id);
            if (it == programs.end() || !it->second.ok) continue;
            const PartInst& p = *pp;
            ard::Host host;
            host.readVoltage = [&](int pin) -> double {
                int node = nodeOfPin(p, pin);
                return node == FLOAT ? NAN : V(node);
            };
            it->second.sketch->run(std::round(t * 1000), host);
        }
        // iterate: stamp → solve → update discrete states, until consistent
        for (int pass = 0; pass < 2; pass++) {  // pass 1 re-runs after clocked (edge) updates
            int iter;
            for (iter = 0; iter < 60; iter++) {
                S.init(n);
                for (int i = 0; i < n; i++) S.cond(i, -1, shunt[i]);
                anySource = false;
                // -------------------- STAMP --------------------
                for (auto* pp : parts) {
                    const PartInst& p = *pp;
                    const PartDef& d = *p.def;
                    const std::string& m = d.sim;
                    const Params& P = paramsFor(&d);
                    const pv::ElectricalModelIR& EM = electrical[p.id];
                    auto& ps = ST[p.id];
                    S.owner = p.id;  // every stamp of this model belongs to this part
                    if (p.virtualElectrical()) {
                        const auto& port = ports.at(p.id);
                        const auto [hi, lo, ref] = portNodes.at(p.id);
                        if (port.mode == Mode::TwoPort) {
                            S.cond(hi, ref, port.y[0]);
                            S.vccs(hi, ref, lo, ref, port.y[1], 0);
                            S.vccs(lo, ref, hi, ref, port.y[2], 0);
                            S.cond(lo, ref, port.y[3]);
                        } else if (port.mode != Mode::Observe) {
                            S.vsrc(ref, hi, port.voltage, port.resistance);
                            anySource = true;
                        }
                    } else if (m == "resistor") S.cond(Nid(p, "pin0"), Nid(p, "pin1"), 1 / EM.value("resistance", 220));
                    else if (m == "potentiometer") {
                        double r = EM.value("resistance", 10000);
                        double w = std::clamp(EM.value("wiper", 50) / 100.0, 0.0, 1.0);
                        S.cond(Nid(p, "leg1"), Nid(p, "wiper"), 1 / std::max(0.5, r * w));
                        S.cond(Nid(p, "wiper"), Nid(p, "leg2"), 1 / std::max(0.5, r * (1 - w)));
                    } else if (m == "photocell") {
                        double light = std::clamp(EM.value("light", 50), 0.0, 100.0);
                        S.cond(Nid(p, "pin0"), Nid(p, "pin1"), 1 / (EM.constant("r_dark", 1e6) * std::pow(10.0, -EM.constant("decades", 3) * light / 100)));
                    } else if (m == "utp1306") {
                        const auto& dc = supplies.at(p.id);
                        if (!dc.on || ps.B(1)) continue;
                        int lo = Nid(p,"minus"), hi = Nid(p,"plus");
                        if (ps.B(0)==Backfed) continue;
                        if (ps.B(0)==CC) S.cur(lo,hi,dc.limit);
                        else S.vsrc(lo,hi,dc.v,outputR);
                        anySource = true;
                    } else if (m == "sdg1032x") {
                        for (int k=0;k<2;++k) {
                            auto& ch = generators.at(p.id)[k];
                            if (!ch.enabled) continue;
                            S.vsrc(Nid(p,"gnd"), Nid(p,k ? "ch2" : "ch1"), ch.sample(t), 50);
                            anySource = true;
                        }
                    } else if (p.scopeChannels()) {
                        for (int k=0;k<p.scopeChannels();++k) {
                            int lo = Nid(p,"gnd"), hi = Nid(p,inputs[k]);
                            if (windows.at(p.id).coupling[k] == "GND") continue;
                            double conductance = (p.scopeChannels()==4 ? 17e-12 : 20e-12)/dt;
                            S.cond(lo,hi,1e-6 + conductance);
                            S.cur(lo,hi,ps.D(k)*conductance);
                        }
                    } else if (m == "battery") {
                        std::string style = EM.text("style", "9V");
                        double rint = style == "Coin cell" ? EM.constant("rint_coin", 15) : style == "AA pack" ? EM.constant("rint_aa", 0.3) : EM.constant("rint_9v", 1.5);
                        S.vsrc(Nid(p, "minus"), Nid(p, "plus"), EM.value("voltage", 9), rint);
                        anySource = true;
                    } else if (m == "capacitor") {
                        double C = EM.value("capacitance", 1e-7);
                        int a = nodeOfPin(p, 0), b = nodeOfPin(p, 1);
                        if (a == FLOAT || b == FLOAT) continue;
                        double g = C / dt;
                        S.cond(a, b, g);
                        S.cur(b, a, g * ps.D(0));
                    } else if (m == "inductor") S.cond(Nid(p, "pin0"), Nid(p, "pin1"), 1 / EM.constant("series_r", 0.05));
                    else if (m == "switch") S.cond(Nid(p, "common"), Nid(p, EM.text("position", "left") != "right" ? "a" : "b"), 1 / EM.constant("r_on", 0.02));
                    else if (m == "pushbutton") { if (pressed.count(p.id) || EM.text("pressed") == "yes") S.cond(Nid(p, "pin1"), Nid(p, "pin2"), 1 / EM.constant("r_on", 0.02)); }
                    else if (m == "motor") S.cond(Nid(p, "pin0"), Nid(p, "pin1"), 1 / EM.value("resistance", 10));
                    else if (m == "buzzer") S.cond(Nid(p, "plus"), Nid(p, "minus"), 1 / EM.value("resistance", 170));
                    else if (m == "multimeter") {
                        bool curMode = EM.text("mode", "Voltage").find("Current") != std::string::npos;
                        S.cond(Nid(p, "v"), Nid(p, "com"), curMode ? 1 / EM.constant("r_current", 0.01) : 1 / EM.constant("r_voltage", 1e7));
                    } else if (m == "led" || m == "diode") {
                        int a = Nid(p, "anode"), c = Nid(p, "cathode");
                        double vf = m == "led" ? pv::electricalLedForwardVoltage(p.prop("color")) : EM.value("vf", 0.7);
                        double ron = m == "led" ? EM.constant("ron", 15) : EM.constant("ron", 0.2);
                        if (ps.B(0)) { S.cond(a, c, 1 / ron); S.cur(c, a, vf / ron); }
                    } else if (m == "npn" || m == "pnp") {
                        bool npn = m == "npn";
                        double vf = EM.value("VF", 0.65), beta = EM.value("BETA", 150), ron = EM.constant("ron", 50);
                        int b = Nid(p, "B"), c = Nid(p, "C"), e = Nid(p, "E");
                        if (ps.B(0)) {
                            int ja = npn ? b : e, jc = npn ? e : b;
                            S.cond(ja, jc, 1 / ron);
                            S.cur(jc, ja, vf / ron);
                            double gm = beta / ron;
                            if (ps.B(1)) S.cond(c, e, 1 / 1.0);          // saturated
                            else if (npn) S.vccs(c, e, b, e, gm, -gm * vf);  // Ic = gm (Vbe - vf), C→E
                            else S.vccs(e, c, e, b, gm, -gm * vf);         // PNP: E→C
                        }
                    } else if (m == "nmos") {
                        if (ps.B(0)) S.cond(Nid(p, "D"), Nid(p, "S"), 1 / EM.constant("rds_on", 0.05));
                    } else if (m == "board" || m == "mcu") {
                        // ground pins
                        std::vector<int> gnds;
                        if (m == "board") {
                            for (size_t i = 0; i < d.pins.size(); i++) if (d.pins[i].name == P.get("GND", "GND")) gnds.push_back(nodeOfPin(p, (int)i));
                        } else {
                            for (auto& t : toks(P.get("GND"))) gnds.push_back(N(p, t));
                        }
                        int g0 = gnds.empty() ? -1 : gnds[0];
                        for (size_t k = 1; k < gnds.size(); k++) S.cond(g0, gnds[k], 1 / 0.01);
                        double vio = EM.value("IO", 5), rout = EM.value("ROUT", 30);
                        int vcc = -1;
                        bool powered = true;
                        if (m == "board") {
                            for (auto& it : P.items) {
                                if (it.kind != "RAIL") continue;
                                size_t eq = it.args.rfind('=');
                                if (eq == std::string::npos) continue;
                                std::string pname = it.args.substr(0, eq);
                                double v = std::atof(it.args.substr(eq + 1).c_str());
                                for (size_t i = 0; i < d.pins.size(); i++)
                                    if (d.pins[i].name == pname) S.vsrc(g0, nodeOfPin(p, (int)i), v, 0.1);
                            }
                            anySource = true;
                        } else {
                            auto vccs = toks(P.get("VCC"));
                            vcc = vccs.empty() ? -1 : N(p, vccs[0]);
                            for (size_t k = 1; k < vccs.size(); k++) S.cond(vcc, N(p, vccs[k]), 1 / 0.01);
                            powered = vcc != FLOAT && V(vcc) - V(g0) > 1.8;
                            S.cond(vcc, g0, 1 / 2000.0);  // supply current of the chip
                        }
                        if (!powered) continue;
                        auto prog = programs.find(p.id);
                        if (prog != programs.end()) {
                            // the board runs a program: its pins follow the sketch
                            if (!prog->second.ok) continue;
                            for (auto& kv : prog->second.sketch->pins()) {
                                int node = nodeOfPin(p, kv.first);
                                if (node == FLOAT) continue;
                                const ard::PinState& ps = kv.second;
                                double hi = m == "board" ? vio : V(vcc) - V(g0);
                                if (ps.mode == ard::PM_OUTPUT) {
                                    if (m == "board") S.vsrc(g0, node, ps.level * vio, rout);
                                    else if (ps.level >= 1) S.cond(node, vcc, 1 / rout);
                                    else if (ps.level <= 0) S.cond(node, g0, 1 / rout);
                                    else { S.cond(node, vcc, ps.level / rout); S.cond(node, g0, (1 - ps.level) / rout); }
                                } else if (ps.mode == ard::PM_INPUT_PULLUP) {
                                    if (m == "board") S.vsrc(g0, node, hi, 40000);
                                    else S.cond(node, vcc, 1 / 40000.0);
                                } else if (ps.mode == ard::PM_INPUT_PULLDOWN) {
                                    S.cond(node, g0, 1 / 40000.0);
                                }
                            }
                            continue;
                        }
                        for (auto& o : split(p.prop("outputs"), ',')) {
                            size_t eq = o.find('=');
                            if (eq == std::string::npos) continue;
                            std::string pin = trim(o.substr(0, eq)), val = trim(o.substr(eq + 1));
                            for (auto& ch : val) ch = (char)std::toupper((unsigned char)ch);
                            int node = N(p, pin);
                            if (node == FLOAT) continue;
                            double level = 0;
                            if (val == "HIGH" || val == "1") level = 1;
                            else if (val.rfind("BLINK", 0) == 0) {
                                double ms = std::max(1.0, std::atof(val.c_str() + 6));
                                level = ((long)(t * 1000 / ms)) % 2 == 0 ? 1 : 0;
                            } else if (val.rfind("PWM", 0) == 0) level = std::clamp(std::atof(val.c_str() + 4) / 100.0, 0.0, 1.0);
                            if (m == "board") S.vsrc(g0, node, level * vio, rout);
                            else if (level >= 1) S.cond(node, vcc, 1 / rout);
                            else if (level <= 0) S.cond(node, g0, 1 / rout);
                            else { S.cond(node, vcc, level / rout); S.cond(node, g0, (1 - level) / rout); }
                        }
                    } else if (m == "reg") {
                        int in = N(p, P.get("IN")), out = N(p, P.get("OUT"));
                        bool adj = !P.get("ADJ").empty();
                        int ref = adj ? N(p, P.get("ADJ")) : N(p, P.get("GND"));
                        double v = adj ? EM.value("VREF", 1.25)
                                       : (P.has("VPROP") ? std::clamp(parseSI(p.prop(P.get("VPROP")), 5), 0.0, 100.0)
                                                         : EM.value("V", EM.value("voltage", 5)));
                        double drop = EM.value("DROP", 2);
                        int mode = ps.B(0);  // 0 off, 1 regulating, 2 dropout
                        if (mode == 1) S.vsrc(ref, out, v, 0.05);
                        else if (mode == 2 && !P.flags.count("BOOST")) S.vsrc(out, in, drop, 0.3);
                        S.cond(in, adj ? -1 : ref, 1 / 1e5);
                    } else if (m == "555") {
                        int k = 0;
                        for (auto& it : P.items) {
                            if (it.kind != "U") continue;
                            std::map<std::string, std::string> kv;
                            for (auto& a : toks(it.args)) { size_t e = a.find('='); if (e != std::string::npos) kv[a.substr(0, e)] = a.substr(e + 1); }
                            int g0 = N(p, kv["GND"]), vcc = N(p, kv["VCC"]), ctrl = N(p, kv["CTRL"]), out = N(p, kv["OUT"]), dis = N(p, kv["DIS"]);
                            S.cond(vcc, g0, 1 / 10000.0);
                            S.cond(vcc, ctrl, 1 / 5000.0);
                            S.cond(ctrl, g0, 1 / 10000.0);
                            bool powered = V(vcc) - V(g0) > 3.0;
                            if (powered) {
                                if (ps.B((size_t)k)) S.vsrc(vcc, out, -1.2, 10);
                                else { S.vsrc(g0, out, 0.1, 10); S.cond(dis, g0, 1 / 15.0); }
                            }
                            k++;
                        }
                    } else if (m == "opamp" || m == "comparator" || m == "amp386") {
                        int vcc = N(p, P.get(m == "amp386" ? "VS" : "VCC")), g0 = N(p, P.get("GND"));
                        double pw = V(vcc) - V(g0);
                        S.cond(vcc, g0, 1 / 20000.0);
                        if (pw < 1.5) continue;
                        double go = 1 / 30.0;
                        if (m == "amp386") {
                            int ip = N(p, P.get("IN+")), im = N(p, P.get("IN-")), out = N(p, P.get("OUT"));
                            double G = EM.value("GAIN", 20);
                            S.cond(ip, g0, 1 / 50000.0);
                            S.cond(im, g0, 1 / 50000.0);
                            int mode = ps.B(0);
                            if (mode == 0) S.lin(out, {{vcc, 0.5}, {g0, 0.5}, {ip, G}, {im, -G}}, 0, go);
                            else if (mode == 1) S.vsrc(vcc, out, -0.5, 1 / go);
                            else S.vsrc(g0, out, 0.5, 1 / go);
                            continue;
                        }
                        int k = 0;
                        for (auto& it : P.items) {
                            auto io = split(it.args, '>');
                            if (io.size() != 2) continue;
                            auto in = toks(io[0]);
                            if (in.size() != 2) continue;
                            int ip = N(p, in[0]), im = N(p, in[1]), out = N(p, io[1]);
                            if (it.kind == "CMP") {
                                if (ps.B((size_t)k)) S.cond(out, g0, 1 / 40.0);
                            } else {
                                int mode = ps.B((size_t)k);
                                double A = EM.value("GAIN", 1e5);
                                if (mode == 0) S.lin(out, {{g0, 1}, {ip, A}, {im, -A}}, 0, go);
                                else if (mode == 1) S.vsrc(vcc, out, -EM.value("HI", 1.5), 1 / go);
                                else S.vsrc(g0, out, EM.value("LO", 0.02), 1 / go);
                            }
                            k++;
                        }
                    } else if (m == "tl431") {
                        int ref = N(p, P.get("REF")), a = N(p, P.get("A")), kk = N(p, P.get("K"));
                        if (ps.B(0)) S.vccs(kk, a, ref, a, 50, -50 * 2.495);
                    } else if (m == "opto") {
                        for (auto& it : P.items) {
                            auto io = split(it.args, '>');
                            if (io.size() != 2) continue;
                            if (it.kind == "LED" && ps.B(0)) { int a = N(p, io[0]), c = N(p, io[1]); S.cond(a, c, 1 / 30.0); S.cur(c, a, 1.2 / 30.0); }
                            if (it.kind == "SW" && ps.B(1)) S.cond(N(p, io[0]), N(p, io[1]), 1 / 50.0);
                        }
                    } else if (m == "uln") {
                        int g0 = N(p, P.get("GND"));
                        int k = 0;
                        for (auto& it : P.items) {
                            auto io = split(it.args, '>');
                            if (io.size() != 2) continue;
                            int in = N(p, io[0]), out = N(p, io[1]);
                            S.cond(in, g0, 1 / 3000.0);
                            if (ps.B((size_t)k)) S.cond(out, g0, 1 / 2.0);
                            k++;
                        }
                    } else if (m == "l293") {
                        int vs = N(p, P.get("VS")), g0 = N(p, P.get("GND"));
                        if (V(vs) - V(g0) < 4.5) continue;
                        int k = 0;
                        for (auto& it : P.items) {
                            if (it.kind != "CH") continue;
                            size_t colon = it.args.find(':');
                            auto io = split(it.args.substr(colon + 1), '>');
                            if (io.size() != 2) continue;
                            int out = N(p, io[1]);
                            int lvl = ps.B((size_t)k);  // 0 hi-z, 1 high, 2 low
                            if (lvl == 1) S.vsrc(vs, out, -1.4, 2);
                            else if (lvl == 2) S.vsrc(g0, out, 0.2, 2);
                            k++;
                        }
                    } else if (m == "relay") {
                        auto coil = toks(P.items.empty() ? "" : P.items[0].args);
                        if (coil.size() == 2) S.cond(N(p, coil[0]), N(p, coil[1]), 1 / EM.value("R", 70));
                        int com = N(p, P.get("COM"));
                        S.cond(com, N(p, ps.B(0) ? P.get("NO") : P.get("NC")), 1 / 0.05);
                    } else if (m == "seg7" || m == "rgbled" || m == "leds") {
                        int k = 0;
                        auto led = [&](int a, int c, double vf, double ron) {
                            if (ps.B((size_t)k)) { S.cond(a, c, 1 / ron); S.cur(c, a, vf / ron); }
                            k++;
                        };
                        bool ca = P.flags.count("CA") > 0;
                        if (m == "seg7") {
                            auto coms = toks(P.get("COM"));
                            int com = coms.empty() ? FLOAT : N(p, coms[0]);
                            double vf = ledVf(p.prop("color"));
                            for (auto& it : P.items)
                                if (it.kind == "SEG")
                                    for (auto& s : toks(it.args)) { int sg = N(p, s); led(ca ? com : sg, ca ? sg : com, vf, 20); }
                        } else if (m == "rgbled") {
                            int com = N(p, P.get("COM"));
                            const char* cs[3] = {"R", "G", "B"};
                            double vfs[3] = {1.9, 2.8, 2.9};
                            for (int c = 0; c < 3; c++) { int pn = N(p, P.get(cs[c])); led(ca ? com : pn, ca ? pn : com, vfs[c], 20); }
                        } else {
                            for (auto& it : P.items) {
                                auto parts2 = split(it.args, ':');
                                auto io = split(parts2[0], '>');
                                if (io.size() == 2) led(N(p, io[0]), N(p, io[1]), parts2.size() > 1 ? std::atof(parts2[1].c_str()) : 2, parts2.size() > 2 ? std::atof(parts2[2].c_str()) : 20);
                            }
                        }
                    } else if (m == "sensor") {
                        int vcc = N(p, P.get("VCC")), g0 = N(p, P.get("GND"));
                        double pw = V(vcc) - V(g0);
                        S.cond(vcc, g0, 1 / 20000.0);
                        if (pw < 2) continue;
                        for (auto& it : P.items) {
                            auto a = split(it.args, ':');
                            if (a.size() < 2) continue;
                            int out = N(p, a[0]);
                            std::string pv = p.prop(a[1]);
                            double val = std::atof(pv.c_str());
                            bool yes = pv == "yes" || pv == "1" || pv == "on";
                            if (it.kind == "LIN") S.vsrc(g0, out, std::atof(a.size() > 2 ? a[2].c_str() : "0") + std::atof(a.size() > 3 ? a[3].c_str() : "0.01") * val, 100);
                            else if (it.kind == "RATIO") { double k = std::clamp(val / 100, 0.0, 1.0); S.lin(out, {{vcc, k}, {g0, 1 - k}}, 0, 1 / 1000.0); }
                            else if (it.kind == "DIG") S.vsrc(g0, out, yes ? (a.size() > 2 ? std::atof(a[2].c_str()) : pw) : 0, 100);
                            else if (it.kind == "OC" && yes) S.cond(out, g0, 1 / 20.0);
                        }
                    } else if (m == "logic") {
                        int vcc = N(p, P.get("VCC")), g0 = N(p, P.get("GND"));
                        double pw = V(vcc) - V(g0);
                        S.cond(vcc, g0, 1 / 100000.0);
                        if (pw < 2.0) continue;
                        double rout = EM.value("ROUT", 50);
                        int k = 0;
                        for (auto& it : P.items) {
                            auto io = split(it.args, '>');
                            size_t base = (size_t)k * 32;
                            if (it.kind == "MUX" || it.kind == "SW") {
                                // analog switches: state slot base+8.. holds which channel is closed (-1 none)
                                if (io.size() == 2) {
                                    auto ins = toks(io[0]);
                                    auto outs = toks(io[1]);
                                    if (it.kind == "SW" && outs.size() == 2 && ps.B(base + 8)) S.cond(N(p, outs[0]), N(p, outs[1]), 1 / 80.0);
                                    if (it.kind == "MUX" && ins.size() == 5) {
                                        int ch = ps.B(base + 8) - 1;
                                        if (ch >= 0 && ch < (int)outs.size()) S.cond(N(p, ins[4]), N(p, outs[(size_t)ch]), 1 / 80.0);
                                    }
                                }
                            } else if (io.size() == 2) {
                                auto outs = toks(io[1]);
                                for (size_t o = 0; o < outs.size(); o++) {
                                    int lvl = ps.B(base + 8 + o);  // 0 = hi-z, 1 = high, 2 = low
                                    int on = N(p, outs[o]);
                                    if (lvl == 1) S.cond(on, vcc, 1 / rout);
                                    else if (lvl == 2) S.cond(on, g0, 1 / rout);
                                }
                            }
                            k++;
                        }
                    }
                }
                S.owner = -1;  // nothing outside the part loop may be attributed to a part
                if (!S.solve(x)) { solveFailed = true; break; }

                // -------------------- UPDATE discrete states --------------------
                bool changed = false;
                auto setB = [&](int& slot, int v) { if (slot != v) { slot = v; changed = true; } };
                for (auto* pp : parts) {
                    const PartInst& p = *pp;
                    const PartDef& d = *p.def;
                    const std::string& m = d.sim;
                    const Params& P = paramsFor(&d);
                    const pv::ElectricalModelIR& EM = electrical[p.id];
                    auto& ps = ST[p.id];
                    auto junction = [&](int& slot, int a, int c, double vf, double ron) {
                        double vd = V(a) - V(c);
                        if (a == FLOAT || c == FLOAT) { setB(slot, 0); return; }
                        if (!slot && vd > vf + 1e-6) setB(slot, 1);
                        else if (slot && (vd - vf) / ron < -1e-9) setB(slot, 0);
                    };
                    if (m == "utp1306") {
                        const auto& dc = supplies.at(p.id);
                        int hi = Nid(p,"plus"), lo = Nid(p,"minus");
                        double drop = dc.v - (V(hi)-V(lo));
                        // Always pass through CV between the two clamps. An unloaded
                        // current stamp alone can yield a huge provisional voltage.
                        if (!dc.on || ps.B(1) || hi == FLOAT || lo == FLOAT) setB(ps.B(0),CV);
                        else if (ps.B(0)==Backfed) {
                            if (drop > 1e-9) setB(ps.B(0),CV);
                        } else if (ps.B(0)==CC) {
                            if (drop < dc.limit*outputR-1e-10) setB(ps.B(0),CV);
                        } else if (drop < -1e-9) setB(ps.B(0),Backfed);
                        else if (drop > dc.limit*outputR+1e-10) setB(ps.B(0),CC);
                    } else if (m == "led") junction(ps.B(0), Nid(p, "anode"), Nid(p, "cathode"), pv::electricalLedForwardVoltage(p.prop("color")), EM.constant("ron", 15));
                    else if (m == "diode") junction(ps.B(0), Nid(p, "anode"), Nid(p, "cathode"), EM.value("vf", 0.7), EM.constant("ron", 0.2));
                    else if (m == "npn" || m == "pnp") {
                        bool npn = m == "npn";
                        // One source of truth: the same IR values the stamp uses.
                        double vf = EM.value("VF", 0.65), beta = EM.value("BETA", 150), ron = EM.constant("ron", 50);
                        int b = Nid(p, "B"), c = Nid(p, "C"), e = Nid(p, "E");
                        junction(ps.B(0), npn ? b : e, npn ? e : b, vf, ron);
                        if (ps.B(0)) {
                            double vce = npn ? V(c) - V(e) : V(e) - V(c);
                            double ib = ((npn ? V(b) - V(e) : V(e) - V(b)) - vf) / ron;
                            if (!ps.B(1) && vce < 0.15) setB(ps.B(1), 1);
                            else if (ps.B(1) && vce / 1.0 > beta * ib * 1.01) setB(ps.B(1), 0);
                        } else setB(ps.B(1), 0);
                    } else if (m == "nmos") {
                        setB(ps.B(0), V(Nid(p, "G")) - V(Nid(p, "S")) > EM.value("VTH", 2.0) ? 1 : 0);
                    } else if (m == "reg") {
                        int in = N(p, P.get("IN")), out = N(p, P.get("OUT"));
                        bool adj = !P.get("ADJ").empty();
                        int ref = adj ? N(p, P.get("ADJ")) : N(p, P.get("GND"));
                        double v = adj ? EM.value("VREF", 1.25)
                                       : (P.has("VPROP") ? std::clamp(parseSI(p.prop(P.get("VPROP")), 5), 0.0, 100.0)
                                                         : EM.value("V", EM.value("voltage", 5)));
                        double drop = EM.value("DROP", 2);
                        double vin = V(in) - (adj ? V(out) - v : V(ref));
                        int mode = ps.B(0);
                        int want = mode;
                        if (P.flags.count("BOOST")) want = vin > 1.8 ? 1 : 0;
                        else if (vin < 1.0 && V(in) - V(out) < 0.5) want = 0;
                        else if (mode == 1 && V(in) - V(out) < drop * 0.98) want = 2;
                        else if (mode != 1 && V(in) - (adj ? V(out) : V(ref)) > (adj ? drop : v + drop)) want = 1;
                        else if (mode == 0 && V(in) > 1.0) want = 2;
                        setB(ps.B(0), want);
                    } else if (m == "555") {
                        int k = 0;
                        for (auto& it : P.items) {
                            if (it.kind != "U") continue;
                            std::map<std::string, std::string> kv;
                            for (auto& a : toks(it.args)) { size_t e = a.find('='); if (e != std::string::npos) kv[a.substr(0, e)] = a.substr(e + 1); }
                            int g0 = N(p, kv["GND"]), ctrl = N(p, kv["CTRL"]), trig = N(p, kv["TRIG"]), thr = N(p, kv["THR"]), rst = N(p, kv["RESET"]);
                            int vccN = N(p, kv["VCC"]);
                            // CTRL is usually left open: the internal divider still sets it to 2/3 VCC
                            double vc = ctrl == FLOAT ? (V(vccN) - V(g0)) * 2.0 / 3.0 : V(ctrl) - V(g0);
                            int q = ps.B((size_t)k);
                            if (rst != FLOAT && V(rst) - V(g0) < 0.7) q = 0;
                            else if (trig != FLOAT && V(trig) - V(g0) < vc / 2) q = 1;
                            else if (thr != FLOAT && V(thr) - V(g0) > vc) q = 0;
                            setB(ps.B((size_t)k), q);
                            k++;
                        }
                    } else if (m == "opamp" || m == "comparator" || m == "amp386") {
                        int vcc = N(p, P.get(m == "amp386" ? "VS" : "VCC")), g0 = N(p, P.get("GND"));
                        if (V(vcc) - V(g0) < 1.5) continue;
                        if (m == "amp386") {
                            int ip = N(p, P.get("IN+")), im = N(p, P.get("IN-"));
                            double ideal = 0.5 * (V(vcc) + V(g0)) + P.num("GAIN", 20) * (V(ip) - V(im));
                            double hi = V(vcc) - 0.5, lo = V(g0) + 0.5;
                            int mode = ps.B(0), want = mode;
                            double vd = V(ip) - V(im);
                            if (mode == 0) want = ideal > hi ? 1 : ideal < lo ? 2 : 0;
                            else if (mode == 1 && ideal < hi) want = 0;
                            else if (mode == 2 && ideal > lo) want = 0;
                            (void)vd;
                            setB(ps.B(0), want);
                            continue;
                        }
                        int k = 0;
                        for (auto& it : P.items) {
                            auto io = split(it.args, '>');
                            if (io.size() != 2) continue;
                            auto in = toks(io[0]);
                            if (in.size() != 2) continue;
                            double vd = V(N(p, in[0])) - V(N(p, in[1]));
                            if (it.kind == "CMP") setB(ps.B((size_t)k), vd < 0 ? 1 : 0);
                            else {
                                double ideal = V(g0) + 1e5 * vd;
                                double hi = V(vcc) - EM.value("HI", 1.5), lo = V(g0) + EM.value("LO", 0.02);
                                int mode = ps.B((size_t)k), want = mode;
                                // leave saturation only when the inputs ask to move back into range
                                if (mode == 0) want = ideal > hi ? 1 : ideal < lo ? 2 : 0;
                                else if (mode == 1 && vd < 0) want = 0;
                                else if (mode == 2 && vd > 0) want = 0;
                                setB(ps.B((size_t)k), want);
                            }
                            k++;
                        }
                    } else if (m == "tl431") {
                        double v = V(N(p, P.get("REF"))) - V(N(p, P.get("A")));
                        setB(ps.B(0), v > 2.495 ? 1 : 0);
                    } else if (m == "opto") {
                        for (auto& it : P.items) {
                            auto io = split(it.args, '>');
                            if (io.size() != 2 || it.kind != "LED") continue;
                            int a = N(p, io[0]), c = N(p, io[1]);
                            junction(ps.B(0), a, c, 1.2, 30);
                            double i = ps.B(0) ? (V(a) - V(c) - 1.2) / 30 : 0;
                            setB(ps.B(1), i > 0.001 ? 1 : 0);
                        }
                    } else if (m == "uln") {
                        int g0 = N(p, P.get("GND"));
                        int k = 0;
                        for (auto& it : P.items) {
                            auto io = split(it.args, '>');
                            if (io.size() != 2) continue;
                            setB(ps.B((size_t)k), V(N(p, io[0])) - V(g0) > 1.4 ? 1 : 0);
                            k++;
                        }
                    } else if (m == "l293") {
                        int g0 = N(p, P.get("GND"));
                        int k = 0;
                        for (auto& it : P.items) {
                            if (it.kind != "CH") continue;
                            size_t colon = it.args.find(':');
                            int en = N(p, it.args.substr(0, colon));
                            auto io = split(it.args.substr(colon + 1), '>');
                            if (io.size() != 2) continue;
                            bool enabled = V(en) - V(g0) > 2.0;
                            bool high = V(N(p, io[0])) - V(g0) > 2.0;
                            setB(ps.B((size_t)k), !enabled ? 0 : high ? 1 : 2);
                            k++;
                        }
                    } else if (m == "relay") {
                        auto coil = toks(P.items.empty() ? "" : P.items[0].args);
                        if (coil.size() != 2) continue;
                        double i = std::fabs(V(N(p, coil[0])) - V(N(p, coil[1]))) / EM.value("R", 70);
                        double pull = EM.value("I", 0.04);
                        if (!ps.B(0) && i > pull) setB(ps.B(0), 1);
                        else if (ps.B(0) && i < pull * 0.5) setB(ps.B(0), 0);
                    } else if (m == "seg7" || m == "rgbled" || m == "leds") {
                        int k = 0;
                        bool ca = P.flags.count("CA") > 0;
                        auto led = [&](int a, int c, double vf, double ron) { junction(ps.B((size_t)k), a, c, vf, ron); k++; };
                        if (m == "seg7") {
                            auto coms = toks(P.get("COM"));
                            int com = coms.empty() ? FLOAT : N(p, coms[0]);
                            double vf = ledVf(p.prop("color"));
                            for (auto& it : P.items)
                                if (it.kind == "SEG")
                                    for (auto& s : toks(it.args)) { int sg = N(p, s); led(ca ? com : sg, ca ? sg : com, vf, 20); }
                        } else if (m == "rgbled") {
                            int com = N(p, P.get("COM"));
                            const char* cs[3] = {"R", "G", "B"};
                            double vfs[3] = {1.9, 2.8, 2.9};
                            for (int c = 0; c < 3; c++) { int pn = N(p, P.get(cs[c])); led(ca ? com : pn, ca ? pn : com, vfs[c], 20); }
                        } else {
                            for (auto& it : P.items) {
                                auto parts2 = split(it.args, ':');
                                auto io = split(parts2[0], '>');
                                if (io.size() == 2) led(N(p, io[0]), N(p, io[1]), parts2.size() > 1 ? std::atof(parts2[1].c_str()) : 2, parts2.size() > 2 ? std::atof(parts2[2].c_str()) : 20);
                            }
                        }
                    } else if (m == "logic") {
                        int vcc = N(p, P.get("VCC")), g0 = N(p, P.get("GND"));
                        double pw = V(vcc) - V(g0);
                        bool powered = pw >= 2.0;
                        int k = 0;
                        for (auto& it : P.items) {
                            size_t base = (size_t)k * 32;
                            k++;
                            auto io = split(it.args, '>');
                            if (io.size() != 2) continue;
                            auto ins = toks(io[0]);
                            auto outs = toks(io[1]);
                            auto level = [&](size_t i, bool schmitt) -> bool {
                                double v = (V(N(p, ins[i])) - V(g0)) / std::max(pw, 1e-6);
                                if (!schmitt) return v > 0.5;
                                int& mem = ps.B(base + 4 + i);
                                if (v > 0.6) mem = 1;
                                else if (v < 0.4) mem = 0;
                                return mem != 0;
                            };
                            std::vector<int> lv(outs.size(), 0);  // 0 hi-z, 1 high, 2 low
                            auto L = [](bool b) { return b ? 1 : 2; };
                            const std::string& K = it.kind;
                            if (!powered) {
                                // all outputs float
                            } else if (K == "AND" || K == "NAND" || K == "OR" || K == "NOR" || K == "XOR" || K == "XNOR" || K == "SNAND") {
                                bool sch = K == "SNAND";
                                bool r = (K == "OR" || K == "NOR") ? false : (K == "XOR" || K == "XNOR") ? false : true;
                                for (size_t i = 0; i < ins.size(); i++) {
                                    bool v = level(i, sch);
                                    if (K == "OR" || K == "NOR") r = r || v;
                                    else if (K == "XOR" || K == "XNOR") r = r != v;
                                    else r = r && v;
                                }
                                if (K == "NAND" || K == "NOR" || K == "XNOR" || K == "SNAND") r = !r;
                                if (!lv.empty()) lv[0] = L(r);
                            } else if (K == "NOT" || K == "SNOT" || K == "BUF") {
                                bool v = level(0, K == "SNOT");
                                if (!lv.empty()) lv[0] = L(K == "BUF" ? v : !v);
                            } else if (K == "ODNAND" || K == "ODINV" || K == "ODBUF") {
                                // Open drain: the output only pulls low, otherwise it lets go.
                                // A pull-up (or another gate sharing the wire) makes the high level.
                                if (ins.empty()) continue;
                                bool low;
                                if (K == "ODNAND") {
                                    low = true;
                                    for (size_t i = 0; i < ins.size(); i++) low = low && level(i, false);
                                } else if (K == "ODINV") low = level(0, false);
                                else low = !level(0, false);
                                if (!lv.empty()) lv[0] = low ? 2 : 0;
                            } else if (K == "CNTUD" && ins.size() == 8) {
                                // CD40192: BCD up/down counter. Outputs Q1..Q4, ~CARRY, ~BORROW.
                                int c = ps.B(base + 1);
                                for (size_t o = 0; o < 4 && o < lv.size(); o++) lv[o] = L(((c >> o) & 1) != 0);
                                // Carry/borrow are low for the half clock cycle that starts when the
                                // counter sits at its terminal count: the rising edge at the end of the
                                // pulse is what clocks the next package (cascading straight from CARRY).
                                auto clockLow = [&](size_t i) { return N(p, ins[i]) != FLOAT && !level(i, false); };
                                if (lv.size() > 4) lv[4] = L(!(c == 9 && clockLow(0)));
                                if (lv.size() > 5) lv[5] = L(!(c == 0 && clockLow(1)));
                            } else if (K == "TRI") {
                                if (ins.size() == 2 && !lv.empty()) lv[0] = level(1, false) ? 0 : L(level(0, false));
                            } else if (K == "DEC138" && ins.size() == 6) {
                                int sel = (level(0, false) ? 1 : 0) | (level(1, false) ? 2 : 0) | (level(2, false) ? 4 : 0);
                                bool en = level(3, false) && !level(4, false) && !level(5, false);
                                for (size_t o = 0; o < lv.size(); o++) lv[o] = L(!(en && (int)o == sel));
                            } else if (K == "BCD7" && ins.size() == 7) {
                                int val = (level(0, false) ? 1 : 0) | (level(1, false) ? 2 : 0) | (level(2, false) ? 4 : 0) | (level(3, false) ? 8 : 0);
                                bool lt = !level(4, false), bl = !level(5, false), le = level(6, false);
                                int& latched = ps.B(base + 1);
                                if (!le) latched = val;
                                int segs = lt ? 0x7F : bl ? 0 : (latched <= 9 ? kSeg[latched] : 0);
                                for (size_t o = 0; o < lv.size() && o < 7; o++) lv[o] = L((segs >> o) & 1);
                            } else if (K == "MUX" && ins.size() == 5) {
                                int sel = (level(0, false) ? 1 : 0) | (level(1, false) ? 2 : 0) | (level(2, false) ? 4 : 0);
                                setB(ps.B(base + 8), level(3, false) ? 0 : sel + 1);
                                continue;
                            } else if (K == "SW" && ins.size() == 1) {
                                setB(ps.B(base + 8), level(0, false) ? 1 : 0);
                                continue;
                            } else if ((K == "DFF" || K == "DFFH") && ins.size() == 4) {
                                int& q = ps.B(base + 1);
                                bool set = K == "DFF" ? !level(2, false) : level(2, false);
                                bool clr = K == "DFF" ? !level(3, false) : level(3, false);
                                if (set) q = 1;
                                if (clr) q = 0;
                                if (lv.size() >= 2) { lv[0] = L(set && clr ? true : q != 0); lv[1] = L(set && clr ? true : q == 0); }
                            } else if (K == "CNT" && ins.size() == 2) {
                                int& c = ps.B(base + 1);
                                if (level(1, false)) c = 0;
                                for (size_t o = 0; o < lv.size(); o++) lv[o] = L((c >> o) & 1);
                            } else if (K == "SR595" && ins.size() == 5) {
                                int& shiftR = ps.B(base + 1);
                                int& latch = ps.B(base + 2);
                                if (!level(3, false)) shiftR = 0;
                                bool oe = level(4, false);
                                for (size_t o = 0; o < 8 && o < lv.size(); o++) lv[o] = oe ? 0 : L((latch >> o) & 1);
                                if (lv.size() > 8) lv[8] = L((shiftR >> 7) & 1);
                            } else if (K == "TC6675" && ins.size() == 2) {
                                // SO drives the current bit of the 16-bit frame while CS is low
                                int bit = ps.B(base + 2);
                                if (!lv.empty()) lv[0] = level(1, false) ? 0 : L(bit >= 0 && ((ps.B(base + 1) >> bit) & 1));
                            } else if (K == "J4017" && ins.size() == 3) {
                                int& c = ps.B(base + 1);
                                if (level(2, false)) c = 0;
                                for (size_t o = 0; o < 10 && o < lv.size(); o++) lv[o] = L(c == (int)o);
                                if (lv.size() > 10) lv[10] = L(c < 5);
                            }
                            for (size_t o = 0; o < lv.size(); o++) setB(ps.B(base + 8 + o), lv[o]);
                        }
                    }
                }
                // Stamps read voltages from the previous iteration, so always re-check
                // at least once against a fresh solution.
                if (!changed && iter > 0) {
                    // Check the settled output. Intermediate CV iterations can
                    // exceed both thresholds before the current limit engages.
                    for (const auto& entry : supplies) {
                        const auto& dc = entry.second;
                        auto& ps = ST[entry.first];
                        if (!dc.on || ps.B(1)) continue;
                        const auto& p = *doc.part(entry.first);
                        const int hi = Nid(p, "plus"), lo = Nid(p, "minus");
                        const bool open = hi == FLOAT || lo == FLOAT;
                        const double v = open ? dc.v : V(hi) - V(lo);
                        const double i = open ? 0 : dc.current(ps.B(0),v);
                        if (v > dc.ovp + 1e-8) setB(ps.B(1), 1);
                        else if (i > dc.ocp + 1e-7) setB(ps.B(1), 2);
                    }
                    if (!changed) break;  // a trip requires solving again without the supply
                }
            }
            finalIters = iter;
            if (!ports.empty() && iter == 60) solveFailed = true;
            if (solveFailed) break;

            // -------------------- clocked (edge) updates --------------------
            if (pass == 1) break;
            bool edges = false;
            for (auto* pp : parts) {
                const PartInst& p = *pp;
                if (p.def->sim != "logic") continue;
                const Params& P = paramsFor(p.def.get());
                auto& ps = ST[p.id];
                int vcc = N(p, P.get("VCC")), g0 = N(p, P.get("GND"));
                double pw = V(vcc) - V(g0);
                if (pw < 2.0) continue;
                int k = 0;
                for (auto& it : P.items) {
                    size_t base = (size_t)k * 32;
                    k++;
                    auto io = split(it.args, '>');
                    if (io.size() != 2) continue;
                    auto ins = toks(io[0]);
                    auto lvl = [&](size_t i) { return i < ins.size() && (V(N(p, ins[i])) - V(g0)) > 0.5 * pw; };
                    const std::string& K = it.kind;
                    auto edge = [&](size_t clkIn, size_t slot, bool rising) {
                        bool now = lvl(clkIn);
                        int& prev = ps.B(base + slot);
                        bool e = rising ? (now && !prev) : (!now && prev);
                        prev = now;
                        return e;
                    };
                    if (K == "DFF" || K == "DFFH") {
                        if (edge(1, 0, true)) { int nq = lvl(0) ? 1 : 0; if (ps.B(base + 1) != nq) { ps.B(base + 1) = nq; edges = true; } }
                    } else if (K == "CNT") {
                        if (edge(0, 0, false) && !lvl(1)) { ps.B(base + 1) = (ps.B(base + 1) + 1) & 15; edges = true; }
                    } else if (K == "CNTUD" && ins.size() == 8) {
                        bool upE = edge(0, 0, true), dnE = edge(1, 2, true);
                        // a control pin nobody wired counts as "held high", so a lone clock still runs
                        auto pinHigh = [&](size_t i) { return N(p, ins[i]) == FLOAT || lvl(i); };
                        int& c = ps.B(base + 1);
                        if (lvl(3)) {  // RESET, asynchronous, active high
                            if (c) { c = 0; edges = true; }
                        } else if (!pinHigh(2)) {  // PRESET ENABLE low: jam J1…J4
                            int v = (lvl(4) ? 1 : 0) | (lvl(5) ? 2 : 0) | (lvl(6) ? 4 : 0) | (lvl(7) ? 8 : 0);
                            if (v > 9) v %= 10;
                            if (c != v) { c = v; edges = true; }
                        } else {
                            if (upE && pinHigh(1)) { c = (c + 1) % 10; edges = true; }
                            if (dnE && pinHigh(0)) { c = (c + 9) % 10; edges = true; }
                        }
                    } else if (K == "SR595") {
                        if (edge(1, 0, true)) { ps.B(base + 1) = ((ps.B(base + 1) << 1) | (lvl(0) ? 1 : 0)) & 0xFF; edges = true; }
                        if (edge(2, 3, true)) { ps.B(base + 2) = ps.B(base + 1); edges = true; }
                    } else if (K == "TC6675") {
                        if (edge(1, 0, false)) {  // CS falls: latch a conversion, D15 first
                            double t = std::clamp(std::atof(p.prop("temperature").c_str()), 0.0, 1023.75);
                            ps.B(base + 1) = p.prop("thermocouple") == "open" ? 0x4 : ((int)std::lround(t / 0.25) << 3);
                            ps.B(base + 2) = 15;
                            edges = true;
                        }
                        if (edge(0, 3, false) && !lvl(1)) { ps.B(base + 2)--; edges = true; }  // next bit on SCK falling
                    } else if (K == "J4017") {
                        if (edge(0, 0, true) && !lvl(1) && !lvl(2)) { ps.B(base + 1) = (ps.B(base + 1) + 1) % 10; edges = true; }
                    }
                }
            }
            if (!edges) break;
        }
        if (solveFailed) break;

        // -------------------- commit time step --------------------
        for (auto* pp : parts) {
            const PartInst& p = *pp;
            auto& ps = ST[p.id];
            if (p.scopeChannels()) {
                auto& sweep = ps.active;
                auto& h = sweep.history;
                const auto& scope = windows.at(p.id);
                double span = scope.span;
                int lo = Nid(p,"gnd");
                // Keep the input capacitor history separate from the displayed
                // signal. Single-pole approximations for 10 Hz AC and selectable bandwidth.
                ps.d.resize(12);
                for (int k=0;k<p.scopeChannels();++k) {
                    int hi = Nid(p,inputs[k]);
                    double v = (hi==FLOAT || lo==FLOAT || scope.coupling[k]=="GND") ? 0 : V(hi)-V(lo);
                    ps.D(k) = v;
                    ps.D(k+4) += (v-ps.D(k+4)) * -std::expm1(-6.28318530718*(p.scopeChannels()==4?2:10)*dt);
                    if (scope.coupling[k]=="AC") v -= ps.D(k+4);
                    if (ps.inverted[k]) v = -v;
                    ps.D(k+8) += (v-ps.D(k+8)) * -std::expm1(-6.28318530718*ps.bandwidth[k]*dt);
                }
                if (ps.mode == Acquisition::Stop) continue;
                double edge = -1;
                std::array<float,4> v{(float)ps.D(8),(float)ps.D(9),(float)ps.D(10),(float)ps.D(11)};
                if (scope.source>=0) {
                    // Trigger filtering is separate from the displayed signal (manual p. 103).
                    const auto& coupling = ps.triggerCoupling;
                    double b = ps.D(scope.source+8);
                    if (coupling=="AC" || coupling=="HF Reject" || coupling=="LF Reject") {
                        double cutoff = coupling=="AC"?10:coupling=="HF Reject"?80e3:300e3;
                        ps.triggerLow += (b-ps.triggerLow)*-std::expm1(-6.28318530718*cutoff*dt);
                        b = coupling=="HF Reject"?ps.triggerLow:b-ps.triggerLow;
                    }
                    const double a = ps.previousTrigger;
                    ps.previousTrigger = b;
                    const double previous=ps.previousTriggerTime;
                    ps.previousTriggerTime=t;
                    if (previous>=0 && previous<t && (!sweep.recent.empty() || !ps.serial.cfg.protocol.empty())) {
                        double band = .05 * ps.triggerScale;
                        if (scope.falling ? a>=scope.level+band : a<=scope.level-band) ps.qualified = true;
                        if (!ps.serial.cfg.protocol.empty())
                            edge=ps.serial.event(previous,t,a,b,scope.level,scope.falling,v);
                        else if (!ps.advanced.type.empty())
                            edge=ps.advanced.event(previous,a,t,b,scope.level,scope.falling);
                        else edge=scope.event(ps,previous,a,t,b);
                        if (edge<ps.nextTrigger) edge=-1;
                        if (edge>=0 && coupling=="Noise Reject" && !ps.qualified) edge = -1;
                        if (edge>=0) {
                            ps.qualified = false;
                            ps.nextTrigger = edge + ps.holdoff;
                        }
                    }
                }
                if ((ps.mode == Acquisition::Single || ps.normal || ps.averageTarget) && sweep.triggerAt < 0 && !h.empty()) {
                    double candidate = scope.source<0 ? t : edge;
                    if (candidate-h.front().t >= ps.pretrigger()) sweep.triggerAt = candidate;
                    else if (ps.averageTarget && ps.mode==Acquisition::Run && !ps.normal &&
                             t-h.front().t>=1.5*span) sweep.triggerAt = t-ps.posttrigger();
                }
                // Measure on solver samples before display decimation. Neither
                // the signal generator nor its nominal frequency is consulted.
                // Keep the trigger and recent solver samples free of noise.
                // Add input noise only to acquired samples, before peak/average
                // processing. Rendering and MCP readback consume the same record.
                sweep.recent.push_back({t,v});
                for (int k=0;k<p.scopeChannels();++k) {
                    if (ps.noiseRms[k]>0) v[k] += float(ps.noiseRms[k]*impl_->randomSample());
                    if (ps.quantum[k]>0) v[k]=float(std::round(v[k]/ps.quantum[k])*ps.quantum[k]);
                }
                while (sweep.recent.size()>size_t(ps.depth) || t-sweep.recent.front().t>span) sweep.recent.pop_front();
                if (h.empty()) ps.origin = t;
                // Anchor intervals to the sweep clock so rounding up to a
                // solver tick at every boundary cannot accumulate phase slip.
                double bin = span / (ps.peak ? ps.depth/2 : ps.depth);
                auto index = [&](double stamp) { return std::floor((stamp-ps.origin)/bin + 1e-8); };
                if (h.empty() || index(t)>index(h.back().t)) {
                    h.push_back({t,v,v,v});
                    h.back().triggerSample = ps.previousTrigger;
                }
                auto& interval = h.back();
                if (edge>=0) interval.trigger = edge;
                interval.duration += dt;
                interval.last = v;
                interval.limited |= dt > samplePeriod*(1+1e-9);
                for (int k=0;k<p.scopeChannels();++k) {
                    interval.low[k] = std::min(interval.low[k],v[k]);
                    interval.high[k] = std::max(interval.high[k],v[k]);
                    interval.sum[k] += v[k]*dt;
                }
                while (t-h.front().t>2*span) h.pop_front();
                if (sweep.triggerAt >= 0 && t >= sweep.triggerAt + ps.posttrigger()) {
                    if (ps.averageTarget) {
                        ps.averageSweep();
                        sweep.history.clear();
                        sweep.recent.clear();
                        sweep.triggerAt = -1;
                        if (ps.mode==Acquisition::Single && ps.averageCount==ps.averageTarget) {
                            ps.mode = Acquisition::Stop;
                            ps.singleComplete = true;
                        }
                    } else if (ps.mode == Acquisition::Single) {
                        ps.mode = Acquisition::Stop;
                        ps.singleComplete = true;
                    } else if (ps.normal) {
                        if (!ps.held) ps.held = std::make_unique<Impl::PState::Sweep>();
                        std::swap(*ps.held,sweep);
                        sweep.history.clear();
                        sweep.recent.clear();
                        sweep.triggerAt = -1;
                    } else if (t >= sweep.triggerAt + span) sweep.triggerAt = -1;
                }
            } else if (p.def->sim == "capacitor") {
                int a = nodeOfPin(p, 0), b = nodeOfPin(p, 1);
                ps.D(0) = (a == FLOAT || b == FLOAT) ? 0 : V(a) - V(b);
            }
        }
        // accumulate brightness (time-weighted over the frame)
        for (auto* pp : parts) {
            const PartInst& p = *pp;
            auto& ps = ST[p.id];
            const std::string& m = p.def->sim;
            if (m == "led" && ps.B(0)) {
                const pv::ElectricalModelIR& EM = electrical[p.id];
                double i = (V(Nid(p, "anode")) - V(Nid(p, "cathode")) - pv::electricalLedForwardVoltage(p.prop("color"))) / EM.constant("ron", 15);
                ledAccum[p.id] += std::max(0.0, i) * dt;
            } else if (m == "seg7" || m == "rgbled") {
                const Params& P = paramsFor(p.def.get());
                bool ca = P.flags.count("CA") > 0;
                std::vector<std::pair<int, int>> pairs;  // (a,c) per led index
                if (m == "seg7") {
                    auto coms = toks(P.get("COM"));
                    int com = coms.empty() ? FLOAT : N(p, coms[0]);
                    for (auto& it : P.items) if (it.kind == "SEG") for (auto& s : toks(it.args)) { int sg = N(p, s); pairs.push_back({ca ? com : sg, ca ? sg : com}); }
                } else {
                    int com = N(p, P.get("COM"));
                    for (const char* c : {"R", "G", "B"}) { int pn = N(p, P.get(c)); pairs.push_back({ca ? com : pn, ca ? pn : com}); }
                }
                double vf7 = pv::electricalLedForwardVoltage(p.prop("color"));
                double vfs[3] = {1.9, 2.8, 2.9};
                auto& acc = segAccum[p.id];
                acc.resize(pairs.size(), 0);
                for (size_t k = 0; k < pairs.size(); k++) {
                    if (!ps.B(k)) continue;
                    double vf = m == "seg7" ? vf7 : vfs[k];
                    double i = (V(pairs[k].first) - V(pairs[k].second) - vf) / 20;
                    acc[k] += std::max(0.0, i) * dt;
                }
            }
        }
        totalT += dt;
    }
    time += dt * steps;

    if (solveFailed) {
        res.solveFailed = true;
        res.message = tr("sim.no_solution");
        return res;
    }

    // Measure each branch before the net-current replay combines pins. A
    // shorted source, for instance, can have v=0 and a non-zero branch current.
    for (const auto& [id, port] : ports) {
        const auto [hi, lo, ref] = portNodes.at(id);
        pv::vep::Reading r;
        r.v = V(hi) - V(ref);
        if (port.mode == Mode::TwoPort) {
            r.v2 = V(lo) - V(ref);
            r.i = port.y[0] * r.v + port.y[1] * r.v2;
            r.i2 = port.y[2] * r.v + port.y[3] * r.v2;
        } else if (port.mode != Mode::Observe) {
            r.i = (r.v - port.voltage) / port.resistance;
            if (port.mode == Mode::Line) r.outgoing = 2 * r.v - port.voltage;
        }
        if (!std::isfinite(r.v) || !std::isfinite(r.i) || !std::isfinite(r.v2) ||
            !std::isfinite(r.i2) || !std::isfinite(r.outgoing)) {
            res.ports.clear();
            res.solveFailed = true;
            res.message = "VEP: non-finite result at part " + std::to_string(id);
            return res;
        }
        res.ports.emplace(id, r);
    }

    // ---- per-part currents (used by the return-path analysis) ----
    // Replay the last stamp set with the final node voltages. Every stamp was issued by
    // one part model, so the current that model pushes into each net follows directly;
    // KCL then holds at every net, including the reference node (mapped to gndNet) that
    // vsrc/lin models return their current through.
    res.gndNet = gnd;
    if (gnd >= 0) {
        std::unordered_map<int, int> netOfNode;  // node index -> net id
        netOfNode.reserve(nodeOf.size());
        for (auto& kv : nodeOf) netOfNode[kv.second] = kv.first;
        auto vAt = [&](int nd) -> double { return nd >= 0 ? x[(size_t)nd] : 0.0; };
        std::map<int, std::map<int, double>> cur;  // part -> net -> amps (into the net)
        auto addNet = [&](int part, int net, double amps) {
            if (part < 0 || net < 0 || std::fabs(amps) < 1e-15) return;
            cur[part][net] += amps;
        };
        auto addNode = [&](int part, int nd, double amps) {
            if (part < 0 || nd == FLOAT) return;
            if (nd == -1) { addNet(part, referenceOfPart(part), amps); return; }  // this island's reference
            auto it = netOfNode.find(nd);
            if (it != netOfNode.end()) addNet(part, it->second, amps);
        };
        for (auto& rec : S.recs) {
            if (rec.kind == 0) {  // conductance a -> b
                double i = rec.x * (vAt(rec.a) - vAt(rec.b));
                addNode(rec.part, rec.a, -i);
                addNode(rec.part, rec.b, +i);
            } else if (rec.kind == 1) {  // current source pushing i out of a, into b
                addNode(rec.part, rec.a, -rec.x);
                addNode(rec.part, rec.b, +rec.x);
            } else if (rec.kind == 2) {  // VCCS a -> b, controlled by cp/cn
                double i = rec.x * (vAt(rec.cp) - vAt(rec.cn)) + rec.y;
                addNode(rec.part, rec.a, -i);
                addNode(rec.part, rec.b, +i);
            } else if (rec.kind == 3) {  // controlled output: current comes from the island reference
                double target = rec.y;
                for (auto& t : rec.terms) if (t.first >= 0) target += t.second * vAt(t.first);
                double i = rec.x * (vAt(rec.a) - target);  // go * (Vout - target)
                addNode(rec.part, rec.a, -i);
                addNet(rec.part, referenceOfPart(rec.part), +i);
            }
        }
        res.partNetCurrent = std::move(cur);
        res.currentsValid = true;
    }
    res.message = !anySource ? tr("sim.no_power") : (finalIters >= 59 ? tr("sim.unstable") : tr("sim.simulating"));
    for (const auto& kv : nodeOf) {
        res.netVoltage[(size_t)kv.first] = x[(size_t)kv.second];
        res.measuredNets[(size_t)kv.first] = true;
    }
    for (int net : refNets)
        if (net >= 0 && net < nets && pinsPerNet[net] >= 2) res.measuredNets[(size_t)net] = true;
    impl_->lastNetV.clear();
    for (auto& kv : nodeOf) impl_->lastNetV[kv.first] = x[(size_t)kv.second];
    res.time = time;

    // program status, Serial output and warnings
    for (auto& kv : programs) {
        const PartInst* p = doc.part(kv.first);
        std::string label = p ? p->label : tr("common.board");
        SimResult::Code c;
        auto& prog = kv.second;
        if (!prog.ok) {
            c.errorLine = std::max(1, prog.err.line);
            c.error = prog.err.message;
            res.warnings.push_back(trf("sim.program_error", {label, std::to_string(c.errorLine), c.error}));
        } else {
            c.running = prog.sketch->running();
            c.line = prog.sketch->currentLine();
            if (!prog.sketch->runtimeError().empty()) {
                c.errorLine = std::max(1, prog.sketch->runtimeLine());
                c.error = prog.sketch->runtimeError();
                res.warnings.push_back(trf("sim.program_stopped", {label, std::to_string(c.errorLine), c.error}));
            }
            for (auto& w : prog.sketch->warnings()) res.warnings.push_back(trf("sim.sketch_warning", {label, w}));
            for (auto& n : prog.sketch->notes()) res.notes.push_back(trf("sim.sketch_warning", {label, n}));
            std::string out = prog.sketch->takeSerial();
            if (!out.empty()) res.serial[kv.first] = out;
        }
        res.code[kv.first] = c;
        // Adafruit SSD1306 drawing goes to the OLED(s) wired to this board
        if (prog.ok && prog.sketch->oled() && p) {
            std::set<int> boardNets;
            for (size_t i = 0; i < p->def->pins.size(); i++) boardNets.insert(conn.netOf(p->id, (int)i));
            bool shown = false;
            for (auto& q : doc.parts) {
                if (!q.def || (q.type != "ssd1306" && q.type != "sh1106")) continue;
                bool wired = false;
                for (size_t i = 0; i < q.def->pins.size(); i++) {
                    const std::string& pn = q.def->pins[i].name;
                    if ((pn == "SDA" || pn == "SCL") && boardNets.count(conn.netOf(q.id, (int)i))) wired = true;
                }
                if (!wired) continue;
                res.oled[q.id] = *prog.sketch->oled();
                drivenOleds.insert(q.label);
                shown = true;
            }
            if (!shown) res.warnings.push_back(trf("sim.oled_unwired", {label}));
        }
    }

    // -------------------- results --------------------
    for (auto& kv : ledAccum) {
        double iavg = kv.second / std::max(totalT, 1e-9);
        res.brightness[kv.first] = (float)std::clamp(iavg / 0.015, 0.0, 2.0);
        const PartInst* p = doc.part(kv.first);
        if (p && iavg > 0.035) {
            res.damaged.insert(p->id);
            res.warnings.push_back(trf("sim.led_overcurrent", {p->label, num(iavg * 1000, 0)}));
        }
    }
    for (auto& kv : segAccum) {
        const PartInst* p = doc.part(kv.first);
        if (!p) continue;
        std::vector<float> seg;
        for (double a : kv.second) seg.push_back((float)std::clamp(a / std::max(totalT, 1e-9) / 0.010, 0.0, 1.5));
        if (p->def->sim == "rgbled" && seg.size() == 3) {
            float r = std::min(1.f, seg[0]), gg = std::min(1.f, seg[1]), bb = std::min(1.f, seg[2]);
            float mx = std::max({r, gg, bb});
            if (mx > 0.02f) {
                res.glow[p->id] = rgba((int)(255 * r / mx), (int)(255 * gg / mx), (int)(255 * bb / mx));
                res.brightness[p->id] = mx;
            }
        }
        res.segments[p->id] = seg;
    }
    for (auto* pp : parts) {
        const PartInst& p = *pp;
        const std::string& m = p.def->sim;
        const pv::ElectricalModelIR& EM = electrical[p.id];
        auto& ps = ST[p.id];
        if (m == "resistor") {
            double r = EM.value("resistance", 220);
            double v = V(Nid(p, "pin0")) - V(Nid(p, "pin1"));
            double pw = v * v / r;
            if (pw > powerRating(p.prop("power")) * 1.05) {
                res.damaged.insert(p.id);
                res.warnings.push_back(trf("sim.overpower", {p.label, num(pw, 2), p.prop("power")}));
            }
        } else if (m == "utp1306") {
            const auto& dc = supplies.at(p.id);
            int hi = Nid(p,"plus"), lo = Nid(p,"minus");
            if (ps.B(1)) {
                res.meterText[p.id] = ps.B(1) == 1 ? "-ER OVP-" : "-ER OCP-";
                res.warnings.push_back(p.label + " " + res.meterText[p.id]);
            } else if (dc.on && hi != FLOAT && lo != FLOAT) {
                double v = V(hi)-V(lo);
                double i = dc.current(ps.B(0),v);
                snprintf(buf,sizeof buf,"%s %.2fV %.3fA",ps.B(0)==Backfed ? "EXT" : ps.B(0)==CC ? "CC" : "CV",v,i);
                res.meterText[p.id] = buf;
            }
        } else if (p.scopeChannels()) {
            using Trigger = SimResult::TriggerState;
            auto& status = res.scopeStatus[p.id];
            status.peak = ps.peak;
            status.noisePercent = ps.noisePercent;
            status.noiseRms = ps.noiseRms;
            status.averageCount = ps.averageCount;
            status.averageTarget = ps.averageTarget;
            if (ps.mode==Acquisition::Stop) status.trigger = ps.singleComplete ? Trigger::Complete : Trigger::Stop;
            else if (ps.scan) status.trigger = Trigger::Scan;
            else if (ps.active.triggerAt>=0) status.trigger = Trigger::Triggered;
            else if (ps.mode==Acquisition::Run && !ps.normal) status.trigger = Trigger::Auto;
            else if (!ps.active.history.empty() &&
                     ps.active.recent.back().t-ps.active.history.front().t >= ps.pretrigger())
                status.trigger = Trigger::Ready;
            // A Single acquisition has no display record until the posttrigger
            // interval is complete. Average may show earlier complete sweeps.
            if (ps.mode==Acquisition::Single && !ps.averageTarget) continue;
            bool useHeld = ps.normal || ps.averageTarget;
            if (useHeld && !ps.held) continue;
            const auto& sweep = useHeld ? *ps.held : ps.active;
            const auto& h = sweep.history;
            if (h.empty() || Nid(p,"gnd")==FLOAT) continue;
            const auto& scope = windows.at(p.id);
            double span = ps.recordSpan, end = sweep.recent.back().t;
            double start = end-span;
            if (ps.averageTarget || (!ps.scan && sweep.triggerAt>=0 && end>=sweep.triggerAt+ps.posttrigger()))
                start = sweep.triggerAt-ps.pretrigger();
            else if (!ps.scan && ps.triggerSource >= 0) {
                for (auto it=h.rbegin();it!=h.rend();++it) {
                    if (it->trigger > start+ps.pretrigger() || it->trigger < h.front().t+ps.pretrigger()) continue;
                    start = it->trigger-ps.pretrigger();
                    if (status.trigger==Trigger::Auto) status.trigger = Trigger::Triggered;
                    break;
                }
            }
            // Scan sweeps left to right with a one-division erase gap.
            if (ps.scan) start += .1*span;
            auto& readings = res.scopeReadings[p.id];
            auto& positions = res.scopeX[p.id];
            auto& triggerTrace = res.scopeTrigger[p.id];
            bool connected[4]{};
            for (int k=0;k<p.scopeChannels();++k) connected[k]=Nid(p,inputs[k])!=FLOAT;
            double duration = 0;
            bool limited = false;
            const double displayDelay = bench::delay(p.effectiveProps());
            for (const auto& point : h) {
                if (point.t<start || point.t>start+span) continue;
                double x = ps.scan ? std::fmod((point.t-ps.origin)/span,1.) : (point.t-start)/span;
                // STOP changes the view around the centre graticule, never
                // the sampled voltages or the measurement time reference.
                if (!ps.scan && ps.triggerSource>=0)
                    x = .5+((x-.5)*span+ps.delay-displayDelay)/scope.span;
                else if (scope.span!=span) x = .5+(x-.5)*span/scope.span;
                bool visible = x>=0 && x<=1;
                if (visible) {
                    positions.push_back((float)x);
                    if (ps.peak) positions.push_back((float)x);
                    if (ps.triggerSource>=0 && connected[ps.triggerSource])
                        triggerTrace.insert(triggerTrace.end(),ps.peak?2:1,point.triggerSample);
                }
                for (int k=0;k<p.scopeChannels();++k) if (connected[k]) {
                    auto& y = res.scope[p.id][k];
                    if (visible && ps.peak) {
                        y.push_back(point.low[k]);
                        y.push_back(point.high[k]);
                    } else if (visible) y.push_back(point.v[k]);
                    auto& r = readings[k];
                    r.low = duration ? std::min(r.low,(double)point.low[k]) : point.low[k];
                    r.high = duration ? std::max(r.high,(double)point.high[k]) : point.high[k];
                    r.mean += point.sum[k];
                }
                duration += point.duration;
                limited |= point.limited;
            }
            if (!duration) continue;
            for (int k=0;k<p.scopeChannels();++k) if (connected[k]) {
                auto& r = readings[k];
                r.mean /= duration;
                // Pure DC plus bounded noise cannot span five RMS amplitudes.
                if (limited || r.high-r.low<std::max(1e-6,5*ps.noiseRms[k])) continue;
                double mid = (r.low+r.high)/2;
                // Slow signals may span more than the raw buffer. Only
                // fall back to the long record when intervals resolve them.
                auto measure = [&](const auto& samples) {
                    for (int sign : {1,-1}) {
                        double first = 0, last = 0;
                        int edges = 0;
                        for (size_t i=1;i<samples.size();++i) {
                            const auto& a = samples[i-1];
                            const auto& b = samples[i];
                            if (a.t<start || b.t>start+span) continue;
                            if (sign*(a.v[k]-mid)>=0 || sign*(b.v[k]-mid)<0) continue;
                            last = a.t+(b.t-a.t)*(mid-a.v[k])/(b.v[k]-a.v[k]);
                            if (!edges++) first = last;
                        }
                        if (edges>=2 && last>first) return (edges-1)/(last-first);
                    }
                    return 0.;
                };
                r.hz = measure(sweep.recent);
                if (!r.hz && sweep.recent.front().t>start &&
                    std::none_of(h.begin(),h.end(),[&](const auto& bin) {
                        // Both sides of the threshold with no net transition
                        // indicate a hidden pulse inside a display interval.
                        return bin.t>=start && bin.t<=start+span && bin.low[k]<mid && bin.high[k]>=mid &&
                               (bin.v[k]<mid)==(bin.last[k]<mid);
                    })) r.hz = measure(h);
            }
        } else if (m == "battery") {
            // Stamp::vsrc skips a floating terminal. Treating its placeholder
            // voltage as 0 V here would turn an open circuit into a short.
            const int plus = Nid(p, "plus"), minus = Nid(p, "minus");
            if (plus == FLOAT || minus == FLOAT) continue;
            std::string style = EM.text("style", "9V");
            double rint = style == "Coin cell" ? EM.constant("rint_coin", 15) : style == "AA pack" ? EM.constant("rint_aa", 0.3) : EM.constant("rint_9v", 1.5);
            double i = (EM.value("voltage", 9) - (V(plus) - V(minus))) / rint;
            if (i > 1.0 && style != "Coin cell") {
                res.damaged.insert(p.id);
                res.warnings.push_back(trf("sim.short", {p.label, num(i, 1)}));
            }
        } else if (m == "multimeter") {
            bool cur = EM.text("mode", "Voltage").find("Current") != std::string::npos;
            double v = V(Nid(p, "v")) - V(Nid(p, "com"));
            if (cur) {
                double i = v / 0.01;
                if (std::fabs(i) < 1) snprintf(buf, sizeof buf, "%.1fmA", i * 1000);
                else snprintf(buf, sizeof buf, "%.2fA", i);
            } else snprintf(buf, sizeof buf, "%.2fV", v);
            res.meterText[p.id] = buf;
        } else if (m == "motor") {
            res.activity[p.id] = (float)std::clamp(std::fabs(V(Nid(p, "pin0")) - V(Nid(p, "pin1"))) / 10.0 / 0.3, 0.0, 1.0);
        } else if (m == "buzzer") {
            res.activity[p.id] = (float)std::clamp((V(Nid(p, "plus")) - V(Nid(p, "minus"))) / 3.0, 0.0, 1.0);
        } else if (m == "relay") {
            if (ps.B(0)) res.activity[p.id] = 1;
        } else if (m == "board") {
            const Params& P = paramsFor(p.def.get());
            for (auto& it : P.items) {
                if (it.kind != "RAIL") continue;
                size_t eq = it.args.rfind('=');
                std::string pname = it.args.substr(0, eq);
                double v = std::atof(it.args.substr(eq + 1).c_str());
                for (size_t i = 0; i < p.def->pins.size(); i++) {
                    if (p.def->pins[i].name != pname) continue;
                    int node = nodeOfPin(p, (int)i);
                    double drop = v - V(node);
                    if (node != FLOAT && drop > 0.3) {
                        res.damaged.insert(p.id);
                        res.warnings.push_back(trf("sim.pin_overload", {p.label, pname, num(drop / 0.1, 1)}));
                    }
                }
            }
        }
    }
    unsupported.erase(std::remove_if(unsupported.begin(), unsupported.end(), [&](const std::string& l) { return drivenOleds.count(l) > 0; }),
                      unsupported.end());
    if (!unsupported.empty()) {
        std::string s;
        for (size_t i = 0; i < unsupported.size() && i < 6; i++) s += (i ? ", " : "") + unsupported[i];
        if (unsupported.size() > 6) s += "…";
        res.notes.push_back(trf("sim.not_simulated_list", {s}));
    }
    return res;
}

SimResult simulate(const Document& doc, const Connectivity& conn, const std::set<int>& pressedButtons, double seconds) {
    Simulator s;
    SimResult r;
    double t = 0;
    while (t < seconds - 1e-9) {
        double chunk = std::min(0.05, seconds - t);
        r = s.step(doc, conn, pressedButtons, chunk);
        t += chunk;
    }
    return r;
}

bool checkSketch(const PartInst& p, int& errorLine, std::string& error) {
    errorLine = 0;
    error.clear();
    if (!p.def || p.code.find_first_not_of(" \t\r\n") == std::string::npos) return true;
    std::string fam = boardFamily(p.type);
    if (fam == "linux" || fam == "pic") {
        errorLine = 1;
        error = fam == "linux" ? "Raspberry Pi programs (Python/Linux) can't run in the simulator yet" : "PIC programs can't run in the simulator";
        return false;
    }
    ard::Sketch sk;
    ard::CompileError e;
    double vio = 5;
    {
        // IO=… from the part's simulation parameters
        size_t k = p.def->simParams.find("IO=");
        if (k != std::string::npos) vio = std::atof(p.def->simParams.c_str() + k + 3);
    }
    if (sk.compile(p.code, boardInfoFor(*p.def, vio), e)) return true;
    errorLine = std::max(1, e.line);
    error = e.message;
    return false;
}
