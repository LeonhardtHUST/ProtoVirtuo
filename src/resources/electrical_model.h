// ProtoVirtuo — controlled electrical model table and validated model IR (T09).
//
// The simulator (src/sim.cpp) and the SPICE exporter (src/export.cpp) both read a
// part's electrical behaviour from `PartDef::sim` / `PartDef::simParams` plus the
// instance's effective properties. Those were free-form strings and the two
// consumers duplicated the parsing and, in places, disagreed (a resistor value
// below 1 mΩ was clamped in the simulator but exported raw). T09 makes the
// description explicit:
//
//   * a *controlled model table* (`electricalModelTable()`) names every model the
//     solver can execute and, per model, the pin roles it needs, the `simParams`
//     keys that carry pin tokens, the parameters with their unit, bounds and the
//     documented fallback, and the model constants (LED colour → forward voltage,
//     battery style → internal resistance, board family profiles);
//   * `validateElectricalDefinition()` rejects an unknown model, an unresolvable
//     pin role, a duplicate pin mapping, a malformed `simParams` item, an
//     out-of-range parameter and overlapping internal buses with a stable code
//     and RFC 6901 pointer — never a silent fallback;
//   * `resolveElectricalModel()` compiles one definition + its instance overrides
//     into a *validated model IR* whose values are clamped exactly once, so the
//     simulator and the exporter cannot drift again;
//   * `ElectricalModelCache` is keyed by the exact `DefinitionRef` (kind, id,
//     content hash, variant) and the instance override digest: an unchanged
//     model is resolved once, and a new content hash for the same logical id
//     invalidates the stale entry;
//   * `classifyLegacyTypeChange()` decides whether a legacy part whose `type`
//     resolves differently now is *provably* preserved (same controlled model,
//     same pin role mapping, same effective values) or must be refused with
//     `LEGACY_BEHAVIOR_UNREPRESENTABLE`;
//   * with `PV_ELECTRICAL_GRAPH` (sim.cpp / export.cpp / tests) the same header
//     plans *electrical islands* from the shared conductive graph (T10), so a
//     saved design with two isolated supplies is simulated and exported with one
//     reference per island instead of shorting the islands by display name.
//
// Header-only on purpose: T09's file lease excludes CMakeLists.txt, so the
// product source list cannot grow here. This follows the established T06/T10
// pattern (src/document_resources.h, src/connectivity_graph.h).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cctype>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "partlib.h"
#include "resources/resource_types.h"
#include "resources/resource_validation.h"

#ifdef PV_ELECTRICAL_GRAPH
#include "doc.h"
#include "connectivity_graph.h"
#endif

namespace pv {

// ---------------------------------------------------------------------------
// Vocabulary
// ---------------------------------------------------------------------------

inline constexpr char kElectricalDescriptorKey[] = "electrical";
inline constexpr char kLegacyBehaviorUnrepresentable[] = "LEGACY_BEHAVIOR_UNREPRESENTABLE";
inline constexpr char kLegacyBehaviorPreserved[] = "LEGACY_BEHAVIOR_PRESERVED";

enum class ElectricalVerdict { OK, WireableOnly, Refused };

struct ElectricalPinRole {
    std::string role;      // stable role name ("anode", "VCC", "pin0")
    bool required = true;  // the definition must resolve it
    std::string note;
};

struct ElectricalParamSpec {
    enum class Kind { SiNumber, Integer, Choice, Text };
    std::string key;           // property key or simParams key
    Kind kind = Kind::SiNumber;
    std::string unit;          // "ohm", "F", "H", "V", "%"…
    bool hasMin = false, hasMax = false;
    double min = 0, max = 0;
    bool exclusiveMin = false;
    std::string fallback;      // documented value used when the key is absent
    bool property = true;      // resolved from the instance/definition properties
    std::string note;
};

struct ElectricalModelSpec {
    std::string model;         // == PartDef::sim
    int version = 1;
    bool dynamic = false;      // needs millisecond sub-stepping
    bool simulates = true;     // false: wireable-only (no fabricated numbers)
    bool legacyAlias = false;  // recognized for old documents, not authored anew
    std::vector<ElectricalPinRole> roles;
    std::vector<std::string> pinParamKeys;  // simParams keys whose value is pin token(s)
    std::vector<std::string> itemKinds;     // item kinds the model dispatches on
    std::vector<ElectricalParamSpec> params;
    // Named constants the solver uses (model-specific data that used to live in C++).
    std::map<std::string, double> constants;
    std::string notes;
};

// The controlled table. Authoritative for validation; mirrored by
// resources/electrical/models.v1.json, and the coverage test keeps them equal.
const std::vector<ElectricalModelSpec>& electricalModelTable();
const ElectricalModelSpec* electricalModelSpec(std::string_view model);
bool isControlledElectricalModel(std::string_view model);

// ---------------------------------------------------------------------------
// Legacy simParams: "KEY=val;KEY2=a,b;ITEM args;ITEM args"
// ---------------------------------------------------------------------------
struct ElectricalItem {
    std::string kind, args;
    bool operator==(const ElectricalItem& o) const { return kind == o.kind && args == o.args; }
};

struct ElectricalParams {
    std::map<std::string, std::string> kv;
    std::vector<ElectricalItem> items;
    std::set<std::string> flags;
    std::string get(const std::string& k, const std::string& def = {}) const {
        auto it = kv.find(k);
        return it == kv.end() ? def : it->second;
    }
    bool has(const std::string& k) const { return kv.count(k) != 0; }
    double num(const std::string& k, double def) const {
        auto it = kv.find(k);
        if (it == kv.end() || it->second.empty()) return def;
        return std::atof(it->second.c_str());
    }
};

inline std::string electricalTrim(std::string s) {
    while (!s.empty() && std::isspace((unsigned char)s.front())) s.erase(s.begin());
    while (!s.empty() && std::isspace((unsigned char)s.back())) s.pop_back();
    return s;
}

inline std::vector<std::string> electricalSplit(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) {
            std::string t = electricalTrim(cur);
            if (!t.empty()) out.push_back(t);
            cur.clear();
        } else {
            cur += c;
        }
    }
    std::string t = electricalTrim(cur);
    if (!t.empty()) out.push_back(t);
    return out;
}

inline ElectricalParams parseElectricalParams(std::string_view text) {
    ElectricalParams p;
    for (const std::string& part : electricalSplit(std::string(text), ';')) {
        const size_t sp = part.find(' ');
        const size_t eq = part.find('=');
        if (sp != std::string::npos && (eq == std::string::npos || sp < eq))
            p.items.push_back({part.substr(0, sp), electricalTrim(part.substr(sp + 1))});
        else if (eq != std::string::npos)
            p.kv[electricalTrim(part.substr(0, eq))] = electricalTrim(part.substr(eq + 1));
        else
            p.flags.insert(part);
    }
    return p;
}

// ---------------------------------------------------------------------------
// Pin token resolution — the single rule the simulator, exporter and validator use.
// Order: exact pin id, 1-based pin number, exact pin name, "NAME/…" alias.
// ---------------------------------------------------------------------------
inline int electricalPinIndex(const PartDef& def, std::string_view token) {
    if (token.empty()) return -1;
    const std::string t(token);
    for (size_t i = 0; i < def.pins.size(); ++i)
        if (def.pins[i].id == t) return static_cast<int>(i);
    bool digits = true;
    for (char c : t)
        if (!std::isdigit(static_cast<unsigned char>(c))) digits = false;
    if (digits) {
        const int oneBased = std::atoi(t.c_str());
        if (oneBased > 0 && oneBased <= static_cast<int>(def.pins.size())) return oneBased - 1;
    }
    for (size_t i = 0; i < def.pins.size(); ++i)
        if (def.pins[i].name == t) return static_cast<int>(i);
    for (size_t i = 0; i < def.pins.size(); ++i) {
        const std::string& name = def.pins[i].name;
        if (name.size() > t.size() && name.compare(0, t.size(), t) == 0 && name[t.size()] == '/')
            return static_cast<int>(i);
    }
    // Structural "pinN": the role names in the model table ("pin0", "pin1") also
    // address the first/second terminal of a datasheet-defined part whose pin ids
    // are numbers or "minus"/"plus" (e.g. the electrolytic capacitor). The
    // simulator and the exporter already stamp those models by position, so the
    // validator must resolve the same way instead of refusing a working part.
    if (t.size() > 3 && t.compare(0, 3, "pin") == 0) {
        size_t k = 3;
        bool digits = true;
        while (k < t.size()) {
            if (!std::isdigit(static_cast<unsigned char>(t[k]))) { digits = false; break; }
            ++k;
        }
        if (digits) {
            const int zeroBased = std::atoi(t.c_str() + 3);
            if (zeroBased >= 0 && zeroBased < static_cast<int>(def.pins.size())) return zeroBased;
        }
    }
    return -1;
}

// ---------------------------------------------------------------------------
// Issues
// ---------------------------------------------------------------------------
struct ElectricalIssue {
    std::string code;
    std::string pointer;
    std::string message;
    Severity severity = Severity::Error;
};

inline void electricalIssue(ValidationReport& report, std::string code, std::string pointer, std::string message,
                            Severity severity = Severity::Error) {
    ValidationIssue issue;
    issue.code = std::move(code);
    issue.jsonPointer = std::move(pointer);
    issue.message = std::move(message);
    issue.severity = severity;
    if (severity == Severity::Error) report.errorCount++;
    report.totalIssues++;
    report.issues.push_back(std::move(issue));
}

inline std::string electricalPointer(std::string_view base, std::string_view token) {
    return pointerChild(base, token);
}

// ---------------------------------------------------------------------------
// Model table
// ---------------------------------------------------------------------------
namespace electrical_detail {

inline std::string numText(double v) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.12g", v);
    return std::string(buf);
}

inline ElectricalPinRole role(std::string name, bool required = true, std::string note = {}) {
    return ElectricalPinRole{std::move(name), required, std::move(note)};
}

inline ElectricalParamSpec si(std::string key, std::string unit, double fallback, bool hasMin, double min,
                             bool hasMax, double max, bool exclusiveMin = false, std::string note = {}) {
    ElectricalParamSpec p;
    p.key = std::move(key);
    p.kind = ElectricalParamSpec::Kind::SiNumber;
    p.unit = std::move(unit);
    p.fallback = numText(fallback);
    p.hasMin = hasMin;
    p.min = min;
    p.hasMax = hasMax;
    p.max = max;
    p.exclusiveMin = exclusiveMin;
    p.property = true;
    p.note = std::move(note);
    return p;
}

inline ElectricalParamSpec simParam(std::string key, std::string unit, double fallback, bool hasMin, double min,
                                    bool hasMax, double max) {
    ElectricalParamSpec p = si(std::move(key), std::move(unit), fallback, hasMin, min, hasMax, max);
    p.property = false;
    return p;
}

inline ElectricalParamSpec textParam(std::string key, std::string fallback, bool property = true, std::string note = {}) {
    ElectricalParamSpec p;
    p.key = std::move(key);
    p.kind = ElectricalParamSpec::Kind::Text;
    p.fallback = std::move(fallback);
    p.property = property;
    p.note = std::move(note);
    return p;
}

inline ElectricalParamSpec choice(std::string key, std::string fallback, std::string note = {}) {
    ElectricalParamSpec p;
    p.key = std::move(key);
    p.kind = ElectricalParamSpec::Kind::Choice;
    p.fallback = std::move(fallback);
    p.property = true;
    p.note = std::move(note);
    return p;
}

inline ElectricalModelSpec model(std::string name, int version, bool dynamic, std::vector<ElectricalPinRole> roles,
                                 std::vector<std::string> pinParamKeys, std::vector<std::string> itemKinds,
                                 std::vector<ElectricalParamSpec> params, std::string notes) {
    ElectricalModelSpec m;
    m.model = std::move(name);
    m.version = version;
    m.dynamic = dynamic;
    m.roles = std::move(roles);
    m.pinParamKeys = std::move(pinParamKeys);
    m.itemKinds = std::move(itemKinds);
    m.params = std::move(params);
    m.notes = std::move(notes);
    return m;
}

inline std::vector<ElectricalModelSpec> buildTable() {
    std::vector<ElectricalModelSpec> t;
    using namespace electrical_detail;

    {   // resistor -----------------------------------------------------------
        auto m = model("resistor", 1, false, {role("pin0"), role("pin1")}, {}, {},
                       {si("resistance", "ohm", 220, true, 1e-3, true, 1e12),
                        textParam("power", "1/4W")},
                       "Two-terminal linear resistor. The simulator and the SPICE exporter share the same "
                       "clamped resistance (>= 1 mOhm), so both engines agree on the operating point.");
        m.constants["ron_min"] = 1e-3;
        t.push_back(std::move(m));
    }
    {   // potentiometer -------------------------------------------------------
        auto m = model("potentiometer", 1, false, {role("leg1"), role("wiper"), role("leg2")}, {}, {},
                       {si("resistance", "ohm", 10000, true, 1.0, true, 1e12),
                        si("wiper", "%", 50, true, 0, true, 100)},
                       "Three-terminal tapped resistor; the wiper splits the resistance into two legs.");
        t.push_back(std::move(m));
    }
    {   // photocell -----------------------------------------------------------
        auto m = model("photocell", 1, false, {role("pin0"), role("pin1")}, {}, {},
                       {si("light", "%", 50, true, 0, true, 100)},
                       "Light-dependent resistor: 1 MOhm dark, 1 kOhm at full light (log scale).");
        m.constants["r_dark"] = 1e6;
        m.constants["decades"] = 3;
        t.push_back(std::move(m));
    }
    {   // capacitor -----------------------------------------------------------
        auto m = model("capacitor", 1, false, {role("pin0"), role("pin1")}, {}, {},
                       {si("capacitance", "F", 1e-7, true, 1e-15, true, 1e3)},
                       "Linear capacitor, backward Euler. The capacitance is clamped once (>= 1 fF).");
        t.push_back(std::move(m));
    }
    {   // inductor ------------------------------------------------------------
        auto m = model("inductor", 1, false, {role("pin0"), role("pin1")}, {}, {},
                       {si("inductance", "H", 1e-4, true, 1e-9, true, 1e3)},
                       "Inductor approximated by its series resistance in the real-time engine; exported as L.");
        m.constants["series_r"] = 0.05;
        t.push_back(std::move(m));
    }
    {   // battery -------------------------------------------------------------
        auto m = model("battery", 1, false, {role("plus"), role("minus")}, {}, {},
                       {choice("style", "9V", "Internal resistance depends on the cell style."),
                        si("voltage", "V", 9, true, 0, true, 1000)},
                       "Ideal source behind a small internal resistance (1.5 V cell / 0.3 V AA pack / 15 V coin cell).");
        m.constants["rint_9v"] = 1.5;
        m.constants["rint_aa"] = 0.3;
        m.constants["rint_coin"] = 15;
        t.push_back(std::move(m));
    }
    {   // switch --------------------------------------------------------------
        auto m = model("switch", 1, false, {role("common"), role("a"), role("b")}, {}, {},
                       {choice("position", "left", "left = common-a, right = common-b")},
                       "SPDT switch; the closed contact is 20 mOhm.");
        m.constants["r_on"] = 0.02;
        t.push_back(std::move(m));
    }
    {   // pushbutton ----------------------------------------------------------
        auto m = model("pushbutton", 1, false, {role("pin1"), role("pin2")}, {}, {},
                       {choice("pressed", "no")},
                       "Momentary contact. Pressed through the GUI/simulation input set or the pressed property.");
        m.constants["r_on"] = 0.02;
        t.push_back(std::move(m));
    }
    {   // motor/buzzer --------------------------------------------------------
        auto m = model("motor", 1, false, {role("pin0"), role("pin1")}, {}, {},
                       {si("resistance", "ohm", 10, true, 0.1, true, 1e6)}, "DC motor as a 10 Ohm load.");
        m.constants["r"] = 10;
        t.push_back(std::move(m));
        auto b = model("buzzer", 1, false, {role("plus"), role("minus")}, {}, {},
                       {si("resistance", "ohm", 170, true, 1, true, 1e6)}, "Piezo buzzer as a 170 Ohm load.");
        b.constants["r"] = 170;
        t.push_back(std::move(b));
    }
    {
        t.push_back(model("vep_terminal", 1, false, {role("plus"), role("minus")}, {}, {}, {},
                          "Simulation-only VEP terminal. Open circuit without a session binding."));
        t.push_back(model("vep_twoport", 1, false, {role("plus1"), role("plus2"), role("com")}, {}, {}, {},
                          "VEP admittance network with a common return. Open circuit without a session binding."));
        t.push_back(model("utp1306", 1, false, {role("minus"),role("plus")}, {}, {},
                          {choice("mains","On"), choice("output","Off"), si("voltage","V",5,true,0,true,32),
                           si("limit","A",.5,true,0,true,6),
                           choice("ovpEnable","Off"),choice("ocpEnable","Off"),choice("panelLock","Off"),
                           si("ovp","V",32,true,0,true,32),si("ocp","A",6,true,0,true,6),
                           si("m1V","V",3.3,true,0,true,32),si("m1A","A",.1,true,0,true,6),
                           si("m2V","V",5,true,0,true,32),si("m2A","A",.5,true,0,true,6),
                           si("m3V","V",12,true,0,true,32),si("m3A","A",1,true,0,true,6)}, "Adjustable CV/CC bench supply."));
        t.push_back(model("sds824xhd", 1, true, {role("gnd"),role("ch1"),role("ch2"),role("ch3"),role("ch4")}, {}, {},
                          {si("timeDiv","s",.0002,true,1e-9,true,1000),choice("trigger","CH1"),choice("slope","Rising"),
                           choice("triggerCoupling","DC"),si("holdoff","s",8e-9,true,0,true,30),choice("roll","Off"),
                           choice("serialProtocol","UART"),
                           choice("serialCondition","Start"),
                           choice("serialSecond","CH2"),
                           choice("serialCS","CH3"),
                           choice("serialPolarity","Low"),
                           si("serialLevel2","V",1.5,true,-300,true,300),
                           si("serialBaud","Hz",9600,true,1,true,20000000),
                           si("serialId","",0,true,0,true,536870911),
                           si("serialValue","",0,true,0,true,255),
                           choice("memoryDepth","10k"),choice("timeLimit",">="),choice("dropout","Edge"),
                           si("upperLevel","V",.5,true,-300,true,300),si("lowerLevel","V",-.5,true,-300,true,300),
                           si("upperTime","s",.002,true,33e-9,true,10),si("edgeNumber","",3,true,1,true,65535),
                           si("level","V",0,true,-300,true,300)}, "Four 12-bit inputs, 1 Mohm in parallel with 17 pF."));
        for (int i=1;i<=4;++i) {
            auto n=std::to_string(i);
            auto& props=t.back().params;
            props.push_back(si("scale"+n,"V",1,true,.0005,true,10));
            props.push_back(si("position"+n,"div",0,true,-4,true,4));
            props.push_back(choice("show"+n,"On"));
            props.push_back(choice("couple"+n,"DC"));
            props.push_back(choice("bw"+n,"Full"));
            props.push_back(choice("invert"+n,"Off"));
            props.push_back(choice("fine"+n,"Coarse"));
        }
        t.push_back(model("tbs1052b", 1, true, {role("gnd"),role("ch1"),role("ch2")}, {}, {},
                          {si("timeDiv","s",.0002,true,5e-9,true,50),si("scale1","V",1,true,.002,true,5),
                           si("scale2","V",1,true,.002,true,5),choice("trigger","CH1"), choice("slope","Rising"),
                           choice("triggerCoupling","DC"),si("holdoff","s",0,true,0,true,10),
                           choice("bw1","Full"),choice("bw2","Full"),choice("invert1","Off"),choice("invert2","Off"),
                           choice("fine1","Coarse"),choice("fine2","Coarse"),
                           choice("couple1","DC"),choice("couple2","DC"),choice("display1","On"),choice("display2","On"),
                           si("pos1","div",0,true,-4,true,4),si("pos2","div",0,true,-4,true,4),
                           si("level","V",0,true,-300,true,300)}, "Dual inputs, 1 Mohm in parallel with 20 pF."));
        auto generator = model("sdg1032x", 1, true, {role("gnd"),role("ch1"),role("ch2")}, {}, {}, {},
                               "Dual arbitrary waveform generator, high-Z amplitude, 50 ohm source.");
        for (std::string i : {"1","2"}) {
            generator.params.push_back(choice("enable"+i,"Off"));
            generator.params.push_back(si("rise"+i,"s",16.8e-9,true,16.8e-9,true,1e6));
            generator.params.push_back(si("fall"+i,"s",16.8e-9,true,16.8e-9,true,1e6));
            generator.params.push_back(si("delay"+i,"s",0,true,0,true,1e6));
            generator.params.push_back(si("stdev"+i,"V",.3966,true,0,true,10));
            generator.params.push_back(choice("mod"+i,"Off"));
            generator.params.push_back(choice("modShape"+i,"Sine"));
            generator.params.push_back(si("modFreq"+i,"Hz",100,true,.001,true,50000));
            generator.params.push_back(si("modDepth"+i,"%",100,true,0,true,120));
            generator.params.push_back(si("fmDev"+i,"Hz",100,true,0,true,30e6));
            generator.params.push_back(si("pmDev"+i,"deg",100,true,0,true,360));
            generator.params.push_back(si("hop"+i,"Hz",1e6,true,1e-6,true,30e6));
            generator.params.push_back(si("pwmDev"+i,"s",190e-6,true,0,true,1e6));
            generator.params.push_back(choice("burst"+i,"Off"));
            generator.params.push_back(si("burstCycles"+i,"",1,true,1,true,1e6));
            generator.params.push_back(si("burstPeriod"+i,"s",.01,true,1e-6,true,1000));
            generator.params.push_back(si("burstPhase"+i,"deg",0,true,0,true,360));
            generator.params.push_back(si("burstDelay"+i,"s",521e-9,true,0,true,100));
            generator.params.push_back(choice("sweep"+i,"Off"));
            generator.params.push_back(choice("sweepDir"+i,"Up"));
            generator.params.push_back(si("sweepStart"+i,"Hz",500,true,1e-6,true,30e6));
            generator.params.push_back(si("sweepStop"+i,"Hz",1500,true,1e-6,true,30e6));
            generator.params.push_back(si("sweepTime"+i,"s",1,true,.001,true,500));
            generator.params.push_back(choice("wave"+i,"Sine"));
            generator.params.push_back(si("hz"+i,"Hz",1000,true,1e-6,true,30e6));
            generator.params.push_back(si("vpp"+i,"V",4,true,.002,true,20));
            generator.params.push_back(si("offset"+i,"V",0,true,-10,true,10));
            generator.params.push_back(si("phase"+i,"deg",0,true,-360,true,360));
            generator.params.push_back(si("duty"+i,"%",50,true,.1,true,99.9));
            generator.params.push_back(textParam("arb"+i,"0,1,0,-1"));
        }
        generator.params.push_back(choice("mains","On"));
        t.push_back(std::move(generator));
    }
    {   // multimeter ----------------------------------------------------------
        auto m = model("multimeter", 1, false, {role("v"), role("com")}, {}, {},
                       {choice("mode", "Voltage", "Voltage = 10 MOhm, Current = 10 mOhm shunt.")},
                       "Two-terminal meter; it loads the circuit with its own input impedance.");
        m.constants["r_voltage"] = 1e7;
        m.constants["r_current"] = 0.01;
        t.push_back(std::move(m));
    }
    {   // led -----------------------------------------------------------------
        auto m = model("led", 1, false, {role("anode"), role("cathode")}, {}, {},
                       {choice("color", "Blue", "Forward voltage: Red 1.8 V, Orange 2.0 V, Yellow 2.1 V, "
                                                "Green 2.2 V, other 3.0 V.")},
                       "Light-emitting diode: fixed forward drop plus 15 Ohm on-resistance, shared with SPICE.");
        m.constants["vf_red"] = 1.8;
        m.constants["vf_orange"] = 2.0;
        m.constants["vf_yellow"] = 2.1;
        m.constants["vf_green"] = 2.2;
        m.constants["vf_other"] = 3.0;
        m.constants["ron"] = 15;
        t.push_back(std::move(m));
    }
    {   // diode ----------------------------------------------------------------
        auto m = model("diode", 1, false, {role("anode"), role("cathode")}, {}, {},
                       {si("vf", "V", 0.7, true, 0.1, true, 5)}, "Signal diode: 0.7 V drop, 0.2 Ohm on-resistance.");
        m.constants["ron"] = 0.2;
        t.push_back(std::move(m));
    }
    {   // transistors ----------------------------------------------------------
        auto m = model("npn", 1, false, {role("B"), role("C"), role("E")}, {}, {},
                       {si("VF", "V", 0.65, true, 0.1, true, 2), si("BETA", "", 150, true, 1, true, 10000)},
                       "Bipolar transistor, Ebers-Moll-like switch with a saturation state.");
        m.constants["ron"] = 50;
        t.push_back(std::move(m));
        auto p = model("pnp", 1, false, {role("B"), role("C"), role("E")}, {}, {},
                       {si("VF", "V", 0.65, true, 0.1, true, 2), si("BETA", "", 150, true, 1, true, 10000)},
                       "Bipolar transistor, complementary polarity.");
        p.constants["ron"] = 50;
        t.push_back(std::move(p));
        auto n = model("nmos", 1, false, {role("D"), role("G"), role("S")}, {}, {},
                       {si("VTH", "V", 2, true, -10, true, 10)}, "N-channel MOSFET as a threshold switch (50 mOhm).");
        n.constants["rds_on"] = 0.05;
        t.push_back(std::move(n));
    }
    {   // board / mcu ----------------------------------------------------------
        auto m = model("board", 1, true, {}, {"GND"}, {"RAIL"},
                       {simParam("IO", "V", 5, true, 0, true, 48), simParam("ROUT", "ohm", 30, true, 1, true, 1e6)},
                       "Development board with regulated rails (RAIL pin=volt items) and sketch-driven GPIO. "
                       "The family profile (ADC/INT bits, built-in LED) is a model constant, not a live default.");
        m.constants["rout_default"] = 30;
        t.push_back(std::move(m));
        auto c = model("mcu", 1, true, {}, {"VCC", "GND"}, {},
                       {simParam("IO", "V", 5, true, 0, true, 48), simParam("ROUT", "ohm", 30, true, 1, true, 1e6)},
                       "Bare microcontroller: powered between VCC and GND; pins follow the sketch.");
        t.push_back(std::move(c));
    }
    {   // regulator ------------------------------------------------------------
        auto m = model("reg", 1, true, {}, {"IN", "OUT", "GND", "ADJ"}, {},
                       {si("voltage", "V", 5, true, 0, true, 100), si("VREF", "V", 1.25, true, 0.1, true, 10),
                        si("DROP", "V", 2, true, 0, true, 10), textParam("VPROP", "", false),
                        simParam("V", "V", 5, true, 0, true, 100)},
                       "Linear regulator (fixed or adjustable); the model has off/regulating/dropout states.");
        m.constants["r_pass"] = 1e5;
        t.push_back(std::move(m));
    }
    {   // 555 ----------------------------------------------------------------
        auto m = model("555", 1, true, {}, {}, {"U"}, {},
                       "555 timer: each U item maps GND,TRIG,OUT,RESET,CTRL,THR,DIS,VCC pins.");
        m.constants["vcc_r"] = 1e4;
        t.push_back(std::move(m));
    }
    {   // op-amps --------------------------------------------------------------
        auto m = model("opamp", 1, false, {}, {"VCC", "GND", "OUT"}, {"OA"},
                       {si("HI", "V", 1.5, true, 0, true, 48), si("LO", "V", 0.02, true, 0, true, 48),
                        simParam("GAIN", "", 1e5, true, 1, true, 1e7)},
                       "Op-amp: each OA item maps IN+,IN- and OUT; saturation is iterated every step.");
        m.constants["rout"] = 30;
        t.push_back(std::move(m));
        auto c = model("comparator", 1, false, {}, {"VCC", "GND"}, {"CMP", "OA"},
                       {simParam("HI", "V", 1.5, true, 0, true, 48), simParam("LO", "V", 0.02, true, 0, true, 48)},
                       "Comparator with open-collector CMP outputs.");
        t.push_back(std::move(c));
        auto a = model("amp386", 1, false, {}, {"VS", "GND", "IN+", "IN-", "OUT"}, {},
                       {simParam("GAIN", "", 20, true, 1, true, 1000)},
                       "LM386-style audio amplifier: gain configurable, output biased at Vs/2.");
        t.push_back(std::move(a));
    }
    {   // tl431 ---------------------------------------------------------------
        auto m = model("tl431", 1, false, {}, {"REF", "A", "K"}, {},
                       {simParam("VREF", "V", 2.495, true, 2.4, true, 2.6)},
                       "Adjustable shunt reference: conducts when REF-A exceeds 2.495 V.");
        t.push_back(std::move(m));
    }
    {   // opto / darlington / motor driver -------------------------------------
        auto m = model("opto", 1, false, {}, {}, {"LED", "SW"},
                       {si("CTR", "", 1, true, 0.01, true, 100)},
                       "Optocoupler: LED items map anode,cathode; SW items map collector,emitter.");
        m.constants["leak"] = 1e-3;
        t.push_back(std::move(m));
        auto u = model("uln", 1, false, {}, {"GND"}, {},
                       {si("RIN", "ohm", 3000, true, 1, true, 1e6)},
                       "Darlington array: each pin pair sinks the output to GND when its input is high.");
        t.push_back(std::move(u));
        auto l = model("l293", 1, false, {}, {"VS", "GND"}, {"CH"},
                       {simParam("VS_MIN", "V", 4.5, true, 0, true, 48)},
                       "H-bridge: each CH item maps enable:in>out with hi-z/high/low states.");
        t.push_back(std::move(l));
    }
    {   // relay ----------------------------------------------------------------
        auto m = model("relay", 1, true, {}, {"COM", "NO", "NC"}, {},
                       {simParam("R", "ohm", 70, true, 1, true, 1e6), simParam("I", "A", 0.04, true, 1e-6, true, 10)},
                       "Relay: the first item is the coil pin pair; contact resistance 50 mOhm.");
        t.push_back(std::move(m));
    }
    {   // displays --------------------------------------------------------------
        auto m = model("seg7", 1, false, {role("COM")}, {"COM"}, {"SEG"},
                       {choice("color", "Red")}, "Seven-segment display; each SEG item lists its pin.");
        m.constants["ron"] = 20;
        t.push_back(std::move(m));
        auto r = model("rgbled", 1, true, {role("COM"), role("R"), role("G"), role("B")}, {"COM", "R", "G", "B"}, {},
                       {}, "Common-anode/cathode RGB LED; per-channel forward voltages are model constants.");
        r.constants["vf_r"] = 1.9;
        r.constants["vf_g"] = 2.8;
        r.constants["vf_b"] = 2.9;
        r.constants["ron"] = 20;
        t.push_back(std::move(r));
        auto d = model("leds", 1, false, {}, {}, {},
                       {}, "Generic LED bank: each item maps anode>cathode[:vf[:ron]].");
        t.push_back(std::move(d));
    }
    {   // sensor ----------------------------------------------------------------
        auto m = model("sensor", 1, false, {}, {"VCC", "GND"}, {"LIN", "RATIO", "DIG", "OC"},
                       {simParam("IO", "V", 5, true, 0, true, 48)},
                       "Generic sensor block: LIN/RATIO/DIG/OC items map an output pin to a property.");
        t.push_back(std::move(m));
    }
    {   // logic -----------------------------------------------------------------
        auto m = model("logic", 1, true, {}, {"VCC", "GND"}, {"AND", "NAND", "OR", "NOR",
                        "XOR", "XNOR", "SNAND", "NOT", "SNOT", "BUF", "ODNAND", "ODINV", "ODBUF", "TRI",
                        "DFF", "DFFH", "CNT", "CNTUD", "SR595", "TC6675", "J4017", "MUX", "SW", "DEC138", "BCD7"},
                       {simParam("ROUT", "ohm", 50, true, 1, true, 1e6)},
                       "Generic logic gate / flip-flop / counter / decoder array. Item kinds carry the gate "
                       "type, input pin list and output pin list.");
        m.constants["rout"] = 50;
        t.push_back(std::move(m));
    }
    {   // legacy aliases --------------------------------------------------------
        auto m = model("meter", 1, false, {}, {}, {}, {},
                       "Legacy alias: the real-time engine ignores it and the SPICE exporter approximates it.");
        m.legacyAlias = true;
        m.simulates = false;  // recognized for old documents, never authored; no fabricated numbers
        t.push_back(std::move(m));
    }
    return t;
}

}  // namespace electrical_detail

inline const std::vector<ElectricalModelSpec>& electricalModelTable() {
    static const std::vector<ElectricalModelSpec> table = electrical_detail::buildTable();
    return table;
}

inline const ElectricalModelSpec* electricalModelSpec(std::string_view model) {
    if (model.empty()) return nullptr;
    for (const auto& spec : electricalModelTable())
        if (spec.model == model) return &spec;
    return nullptr;
}

inline bool isControlledElectricalModel(std::string_view model) { return electricalModelSpec(model) != nullptr; }

// ---------------------------------------------------------------------------
// Validation
// ---------------------------------------------------------------------------

namespace electrical_detail {

inline bool paramInBounds(const ElectricalParamSpec& spec, double value) {
    if (!std::isfinite(value)) return false;
    if (spec.hasMin) {
        if (spec.exclusiveMin ? !(value > spec.min) : !(value >= spec.min)) return false;
    }
    if (spec.hasMax && !(value <= spec.max)) return false;
    return true;
}

inline std::string boundText(const ElectricalParamSpec& spec) {
    std::string out;
    if (spec.hasMin) out += (spec.exclusiveMin ? "> " : ">= ") + std::to_string(spec.min);
    if (spec.hasMax) out += (out.empty() ? "" : " and ") + std::string("<= ") + std::to_string(spec.max);
    return out.empty() ? "any finite value" : out + " " + spec.unit;
}

// Checks the "number + optional unit" shape of an SI value ("220", "1kΩ",
// "1uF", "9V") and returns the parsed value. Rejects text like "abc" or "1/4W"
// (a rating string, not an SI number) instead of silently reading 0.
inline bool looksSiNumeric(const std::string& text, double& value) {
    size_t i = 0;
    auto space = [&](unsigned char c) { return std::isspace(c) != 0; };
    while (i < text.size() && space((unsigned char)text[i])) i++;
    if (i < text.size() && (text[i] == '+' || text[i] == '-')) i++;
    bool digits = false;
    while (i < text.size() && (std::isdigit((unsigned char)text[i]) || text[i] == '.')) {
        if (std::isdigit((unsigned char)text[i])) digits = true;
        i++;
    }
    if (!digits) return false;
    if (i < text.size() && (text[i] == 'e' || text[i] == 'E')) {
        size_t e = i + 1;
        if (e < text.size() && (text[e] == '+' || text[e] == '-')) e++;
        if (e < text.size() && std::isdigit((unsigned char)text[e])) {
            i = e;
            while (i < text.size() && std::isdigit((unsigned char)text[i])) i++;
        }
    }
    // The remainder must be a unit: letters, spaces, %, ohm sign, micro sign.
    for (size_t k = i; k < text.size(); ++k) {
        const unsigned char c = (unsigned char)text[k];
        if (!(std::isalpha(c) || space(c) || c == '%' || c >= 0x80)) return false;
    }
    value = parseSI(text, 0);
    return true;
}

inline void validateItemTokens(const ElectricalModelSpec& spec, const ElectricalParams& params, const PartDef& def,
                               ValidationReport& report, const std::string& pointer) {
    const std::string& m = spec.model;
    auto resolveToken = [&](const std::string& token, const std::string& where, bool allowEmpty = false) -> int {
        if (token.empty()) {
            if (!allowEmpty) electricalIssue(report, "ELECTRICAL_PIN_ROLE_MISSING", where, "empty pin token");
            return -1;
        }
        int index = electricalPinIndex(def, token);
        if (index < 0)
            electricalIssue(report, "ELECTRICAL_PIN_ROLE_MISSING", where,
                            "pin token \"" + token + "\" does not resolve to a pin of this definition");
        return index;
    };
    auto itemKinds = std::set<std::string>(spec.itemKinds.begin(), spec.itemKinds.end());
    for (size_t i = 0; i < params.items.size(); ++i) {
        const ElectricalItem& item = params.items[i];
        const std::string where = electricalPointer(pointer, "item/" + std::to_string(i));
        if (!itemKinds.empty() && !itemKinds.count(item.kind)) {
            electricalIssue(report, "ELECTRICAL_ITEM_UNKNOWN", where,
                            "item kind \"" + item.kind + "\" is not a " + m + " item");
            continue;
        }
        if (m == "logic") {
            // KIND inputs>outputs
            const size_t gt = item.args.find('>');
            if (gt == std::string::npos) {
                electricalIssue(report, "ELECTRICAL_ITEM_MALFORMED", where, "logic item needs inputs>outputs");
                continue;
            }
            auto ins = electricalSplit(item.args.substr(0, gt), ',');
            auto outs = electricalSplit(item.args.substr(gt + 1), ',');
            if (ins.empty() || outs.empty()) {
                electricalIssue(report, "ELECTRICAL_ITEM_MALFORMED", where, "logic item needs at least one input and one output");
                continue;
            }
            std::set<int> seen;
            for (const auto& token : ins) {
                int index = resolveToken(token, where);
                if (index >= 0 && !seen.insert(index).second)
                    electricalIssue(report, "ELECTRICAL_PIN_ROLE_DUPLICATE", where,
                                    "input pin \"" + token + "\" is listed twice");
            }
            for (const auto& token : outs) {
                int index = resolveToken(token, where);
                if (index >= 0 && seen.count(index))
                    electricalIssue(report, "ELECTRICAL_PIN_ROLE_DUPLICATE", where,
                                    "pin \"" + token + "\" is both an input and an output of one gate");
            }
        } else if (m == "seg7") {
            for (const auto& token : electricalSplit(item.args, ',')) resolveToken(token, where);
        } else if (m == "rgbled") {
            for (const auto& token : electricalSplit(item.args, ',')) resolveToken(token, where);
        } else if (m == "relay") {
            auto coil = electricalSplit(item.args, ',');
            if (coil.size() != 2) {
                electricalIssue(report, "ELECTRICAL_ITEM_MALFORMED", where, "relay coil item needs two pins");
                continue;
            }
            for (const auto& token : coil) resolveToken(token, where);
        } else if (m == "opto") {
            auto io = electricalSplit(item.args, '>');
            if (io.size() != 2) {
                electricalIssue(report, "ELECTRICAL_ITEM_MALFORMED", where, "opto item needs a>k or c>e");
                continue;
            }
            resolveToken(io[0], where);
            resolveToken(io[1], where);
        } else if (m == "uln" || m == "leds") {
            auto io = electricalSplit(item.args, '>');
            if (io.size() != 2) {
                electricalIssue(report, "ELECTRICAL_ITEM_MALFORMED", where, m + " item needs input>output");
                continue;
            }
            resolveToken(io[0], where);
            // An LED item may append the forward voltage and current
            // ("15>16:3.0:20"); only the pin token addresses a pin.
            resolveToken(m == "leds" ? electricalSplit(io[1], ':').front() : io[1], where);
        } else if (m == "l293") {
            const size_t colon = item.args.find(':');
            auto io = electricalSplit(colon == std::string::npos ? item.args : item.args.substr(colon + 1), '>');
            if (io.size() != 2) {
                electricalIssue(report, "ELECTRICAL_ITEM_MALFORMED", where, "CH item needs enable:in>out");
                continue;
            }
            if (colon != std::string::npos) resolveToken(item.args.substr(0, colon), where);
            resolveToken(io[0], where);
            resolveToken(io[1], where);
        } else if (m == "sensor") {
            auto parts = electricalSplit(item.args, ':');
            if (parts.size() < 2) {
                electricalIssue(report, "ELECTRICAL_ITEM_MALFORMED", where, "sensor item needs pin:property[:a[:b]]");
                continue;
            }
            resolveToken(parts[0], where);
        } else if (m == "555") {
            // U GND=1,TRIG=2,…
            for (const auto& kv : electricalSplit(item.args, ',')) {
                const size_t eq = kv.find('=');
                if (eq == std::string::npos) {
                    electricalIssue(report, "ELECTRICAL_ITEM_MALFORMED", where, "555 pin mapping needs KEY=pin");
                    continue;
                }
                resolveToken(kv.substr(eq + 1), where);
            }
        } else if (m == "board") {
            // RAIL name=volt: the name is a pin *name*, not a token.
            const size_t eq = item.args.rfind('=');
            if (item.kind == "RAIL" && eq != std::string::npos) {
                const std::string name = electricalTrim(item.args.substr(0, eq));
                bool found = false;
                for (const auto& pin : def.pins)
                    if (pin.name == name || pin.id == name) found = true;
                if (!found)
                    electricalIssue(report, "ELECTRICAL_PIN_ROLE_MISSING", where,
                                    "rail pin \"" + name + "\" does not exist on this board");
            }
        }
    }
}

}  // namespace electrical_detail

// Validate one definition's electrical description against the controlled table.
// `strict` records out-of-bounds *values* as errors (install/import) rather than
// warnings (reopening an existing document, whose behaviour is frozen).
inline bool validateElectricalDefinition(const PartDef& def, ValidationReport& report,
                                         const std::string& basePointer = "/part",
                                         bool strict = true) {
    if (def.sim.empty()) return true;  // explicit wireable-only: allowed, documented
    const ElectricalModelSpec* spec = electricalModelSpec(def.sim);
    if (!spec) {
        electricalIssue(report, "ELECTRICAL_MODEL_UNKNOWN", electricalPointer(basePointer, "sim"),
                        "simulation model \"" + def.sim + "\" is not in the controlled model table");
        return false;
    }
    const std::string pointer = electricalPointer(basePointer, "simParams");
    if (!spec->simulates) {
        electricalIssue(report, spec->legacyAlias ? "ELECTRICAL_MODEL_LEGACY_ALIAS" : "ELECTRICAL_MODEL_NOT_SIMULATED",
                        pointer, "model \"" + def.sim + "\" is recognized but not simulated", Severity::Warning);
        return true;
    }
    const ElectricalParams params = parseElectricalParams(def.simParams);
    // Required pin roles.
    for (const auto& role : spec->roles) {
        if (!role.required) continue;
        if (electricalPinIndex(def, role.role) < 0)
            electricalIssue(report, "ELECTRICAL_PIN_ROLE_MISSING", electricalPointer(basePointer, "pins"),
                            "model " + spec->model + " needs pin role \"" + role.role + "\"");
    }
    // Pin tokens carried by simParams keys (VCC=, GND=, OUT=…). These may be
    // comma lists ("mcu" VCC=1,2) and board GND/VCC entries are pin *names*.
    std::set<std::string> allowedPinKeys(spec->pinParamKeys.begin(), spec->pinParamKeys.end());
    for (const auto& role : spec->roles)
        if (role.role.size() && role.role[0] != 'p') allowedPinKeys.insert(role.role);
    auto knownParam = [&](const std::string& key) {
        for (const auto& p : spec->params)
            if (p.key == key) return true;
        return false;
    };
    for (const auto& kv : params.kv) {
        if (allowedPinKeys.count(kv.first)) {
            // Pin tokens may be ids, 1-based numbers or pin names (boards use names).
            for (const auto& token : electricalSplit(kv.second, ','))
                if (electricalPinIndex(def, token) < 0)
                    electricalIssue(report, "ELECTRICAL_PIN_ROLE_MISSING", electricalPointer(pointer, kv.first),
                                    "pin token \"" + token + "\" does not resolve to a pin");
            continue;
        }
        if (knownParam(kv.first)) continue;
        electricalIssue(report, "ELECTRICAL_PARAM_UNSUPPORTED", electricalPointer(pointer, kv.first),
                        "\"" + kv.first + "\" is not a " + spec->model + " parameter");
    }
    // Items and their pin tokens.
    electrical_detail::validateItemTokens(*spec, params, def, report, pointer);
    // Parameter values from the definition defaults (per-instance overrides are
    // checked by resolveElectricalModel).
    for (const auto& p : spec->params) {
        if (!p.property) continue;
        auto it = def.defaults.find(p.key);
        if (it == def.defaults.end() || it->second.empty()) continue;
        // Choice options and descriptive text ("1/4W", "Coin cell") are not SI
        // numbers; only numeric parameters are range-checked here.
        if (p.kind == ElectricalParamSpec::Kind::Choice || p.kind == ElectricalParamSpec::Kind::Text) continue;
        double parsed = 0;
        if (!electrical_detail::looksSiNumeric(it->second, parsed)) {
            electricalIssue(report, "ELECTRICAL_PARAM_INVALID", electricalPointer(basePointer, "properties/" + p.key),
                            "\"" + it->second + "\" is not a number", strict ? Severity::Error : Severity::Warning);
            continue;
        }
        const double value = parsed;
        if (!electrical_detail::paramInBounds(p, value))
            electricalIssue(report, strict ? "ELECTRICAL_PARAM_OUT_OF_RANGE" : "ELECTRICAL_PARAM_OUT_OF_RANGE",
                            electricalPointer(basePointer, "properties/" + p.key),
                            "\"" + it->second + "\" is outside " + electrical_detail::boundText(p),
                            strict ? Severity::Error : Severity::Warning);
    }
    // Internal buses: valid indices, at least two pins, a pin in at most one bus
    // (a duplicate bus would silently short two conductors).
    std::map<int, int> busOfPin;
    for (size_t b = 0; b < def.buses.size(); ++b) {
        const auto& bus = def.buses[b];
        const std::string where = electricalPointer(basePointer, "buses/" + std::to_string(b));
        if (bus.size() < 2)
            electricalIssue(report, "ELECTRICAL_BUS_INVALID", where, "an internal bus needs at least two pins");
        for (int pin : bus) {
            if (pin < 0 || pin >= static_cast<int>(def.pins.size())) {
                electricalIssue(report, "ELECTRICAL_BUS_INVALID", where, "bus pin index out of range");
                continue;
            }
            auto inserted = busOfPin.emplace(pin, static_cast<int>(b));
            if (!inserted.second && inserted.first->second != static_cast<int>(b))
                electricalIssue(report, "ELECTRICAL_BUS_DUPLICATE_PIN", where,
                                "pin " + std::to_string(pin) + " is on two internal buses");
        }
    }
    return report.errorCount == 0;
}

// ---------------------------------------------------------------------------
// Compiled model IR
// ---------------------------------------------------------------------------
struct ElectricalModelPin {
    std::string role;
    int index = -1;
    std::string pinId;
};

struct ElectricalParameterValue {
    std::string text;      // the text the document/definition carries
    double number = 0;
    bool numeric = false;
    bool clamped = false;  // value was outside the model bounds and the documented clamp applied
};

struct ElectricalModelIR {
    std::string model;                 // empty = wireable only
    int modelVersion = 1;
    bool wireableOnly = false;
    std::vector<ElectricalModelPin> pins;
    std::map<std::string, ElectricalParameterValue> parameters;
    std::map<std::string, double> constants;
    std::string boardFamily;           // resolved for board/mcu models (frozen profile)
    Props frozenDefaults;              // electrical defaults as stored in the definition
    Props overrides;                   // instance overrides
    std::string definitionKey;         // stable digest of model + pins + params + defaults
    std::string instanceKey;           // digest of definitionKey + effective values
    DefinitionRef ref;                 // exact snapshot identity (invalid when unbound)
    bool exact = false;
    bool valid = true;

    int pinIndex(const std::string& role) const {
        for (const auto& p : pins)
            if (p.role == role) return p.index;
        return -1;
    }
    bool has(const std::string& key) const { return parameters.count(key) != 0; }
    double value(const std::string& key, double fallback = 0) const {
        auto it = parameters.find(key);
        return it == parameters.end() ? fallback : (it->second.numeric ? it->second.number : fallback);
    }
    std::string text(const std::string& key, const std::string& fallback = {}) const {
        auto it = parameters.find(key);
        return it == parameters.end() || it->second.text.empty() ? fallback : it->second.text;
    }
    double constant(const std::string& key, double fallback = 0) const {
        auto it = constants.find(key);
        return it == constants.end() ? fallback : it->second;
    }
};

// Board family profile: was `boardFamily(PartDef::type)` in sim.cpp. Kept in the
// model table so a saved document can freeze it in its descriptor.
struct ElectricalBoardFamily {
    std::string family;
    int intBits = 16;
    int adcBits = 10;
    int ledBuiltin = 13;
};
inline ElectricalBoardFamily electricalBoardFamilyOf(const std::string& type) {
    auto starts = [&](const char* prefix) { return type.rfind(prefix, 0) == 0; };
    ElectricalBoardFamily f;
    if (starts("esp32") || type == "nano_esp32") { f = {"esp32", 32, 12, 2}; }
    else if (type == "nodemcu_esp8266" || type == "wemos_d1_mini") f = {"esp8266", 32, 10, 2};
    else if (starts("rpi_pico") || type == "nano_rp2040") f = {"rp2040", 32, 12, 25};
    else if (starts("stm32")) f = {"stm32", 32, 12, 1000 + 2 * 16 + 13};
    else if (type == "nano_33_iot" || type == "mkr_wifi_1010" || type == "feather" || type == "xiao") f = {"samd", 32, 12, 13};
    else if (type == "nano_33_ble") f = {"nrf52", 32, 12, 13};
    else if (starts("arduino_uno_r4")) f = {"renesas", 32, 10, 13};
    else if (type == "arduino_due") f = {"sam", 32, 12, 13};
    else if (type == "teensy40") f = {"teensy", 32, 12, 13};
    else if (starts("rpi")) f = {"linux", 32, 10, 13};
    else if (starts("pic")) f = {"pic", 16, 10, 13};
    else f = {"avr", 16, 10, 13};
    if (type == "mkr_wifi_1010") f.ledBuiltin = 6;
    return f;
}

inline double electricalLedForwardVoltage(const std::string& color) {
    const ElectricalModelSpec* spec = electricalModelSpec("led");
    if (!spec) return 3.0;
    auto c = [&](const char* key, double fallback) {
        auto it = spec->constants.find(key);
        return it == spec->constants.end() ? fallback : it->second;
    };
    if (color == "Red") return c("vf_red", 1.8);
    if (color == "Orange") return c("vf_orange", 2.0);
    if (color == "Yellow") return c("vf_yellow", 2.1);
    if (color == "Green") return c("vf_green", 2.2);
    return c("vf_other", 3.0);
}

// Everything electrical behaviour of one definition depends on. Content addressed
// so an edited definition can never collide with the frozen one; the exact
// descriptor content hash is added on top by the cache when a part is bound.
inline std::string electricalDefinitionProjection(const PartDef& def) {
    std::string projection = "model=" + def.sim;
    const ElectricalModelSpec* spec = electricalModelSpec(def.sim);
    projection += ";version=" + std::to_string(spec ? spec->version : 1);
    if (spec && (spec->model == "board" || spec->model == "mcu"))
        projection += ";family=" + electricalBoardFamilyOf(def.type).family;
    for (const auto& pin : def.pins) projection += ";pin=" + pin.id + "/" + pin.name;
    projection += ";params=" + def.simParams;
    for (const auto& kv : def.defaults) projection += ";default=" + kv.first + "=" + kv.second;
    projection += ";buses=";
    for (const auto& bus : def.buses) {
        projection += "[";
        for (int pin : bus) projection += std::to_string(pin) + ",";
        projection += "]";
    }
    return sha256(projection);
}

// Compile a definition + its instance overrides into a validated model IR.
// `strict` = true refuses (returns false) on any error; strict = false records
// warnings and returns the documented fallback values so an old document keeps
// running while the UI can show what is wrong.
inline bool resolveElectricalModel(const PartDef& def, const Props& instanceProps, ElectricalModelIR& out,
                                   ValidationReport& report, bool strict = true, const std::string& basePointer = "/part") {
    out = ElectricalModelIR();
    if (def.sim.empty()) {
        out.wireableOnly = true;
        out.valid = true;
        out.definitionKey = sha256("wireable-only|" + def.type);
        out.instanceKey = out.definitionKey;
        return true;
    }
    const ElectricalModelSpec* spec = electricalModelSpec(def.sim);
    if (!spec) {
        electricalIssue(report, "ELECTRICAL_MODEL_UNKNOWN", electricalPointer(basePointer, "sim"),
                        "simulation model \"" + def.sim + "\" is not in the controlled model table");
        out.valid = false;
        if (strict) return false;
    } else {
        out.model = spec->model;
        out.modelVersion = spec->version;
        out.wireableOnly = !spec->simulates;
        out.constants = spec->constants;
        if (spec->model == "board" || spec->model == "mcu") out.boardFamily = electricalBoardFamilyOf(def.type).family;
    }
    const ElectricalParams params = parseElectricalParams(def.simParams);
    // Effective properties: definition defaults (frozen in the snapshot) overridden
    // by the instance. No live registry lookup happens here.
    Props effective = def.defaults;
    for (const auto& kv : instanceProps) effective[kv.first] = kv.second;
    out.frozenDefaults = def.defaults;
    out.overrides = instanceProps;
    if (spec) {
        for (const auto& role : spec->roles) {
            const int index = electricalPinIndex(def, role.role);
            if (index < 0) {
                if (role.required)
                    electricalIssue(report, "ELECTRICAL_PIN_ROLE_MISSING", electricalPointer(basePointer, "pins"),
                                    "model " + spec->model + " needs pin role \"" + role.role + "\"");
                continue;
            }
            out.pins.push_back({role.role, index, def.pins[static_cast<size_t>(index)].id});
        }
        for (const auto& p : spec->params) {
            ElectricalParameterValue value;
            if (p.property) {
                auto it = effective.find(p.key);
                if (it != effective.end()) value.text = it->second;
                // Most controlled models carry their electrical knobs in the
                // authored simParams string, not as editable properties. Ignoring
                // them would silently stamp a different value than the document
                // says; a property wins when both are present.
                if (value.text.empty() && params.has(p.key)) value.text = params.get(p.key);
                if (value.text.empty()) value.text = p.fallback;
            } else if (params.has(p.key)) {
                value.text = params.get(p.key);
            } else {
                value.text = p.fallback;
            }
            if (!value.text.empty() && p.kind != ElectricalParamSpec::Kind::Choice &&
                p.kind != ElectricalParamSpec::Kind::Text) {
                double parsedValue = 0;
                const bool numericText = electrical_detail::looksSiNumeric(value.text, parsedValue);
                value.numeric = true;
                value.number = numericText ? parsedValue : 0;
                if (!numericText) {
                    electricalIssue(report, "ELECTRICAL_PARAM_INVALID", electricalPointer(basePointer, "properties/" + p.key),
                                    "\"" + value.text + "\" is not a number", strict ? Severity::Error : Severity::Warning);
                    out.valid = false;
                } else if (!electrical_detail::paramInBounds(p, value.number)) {
                    // One documented clamp, shared by the simulator and the exporter.
                    if (p.kind == ElectricalParamSpec::Kind::Integer) {
                        value.number = std::llround(value.number);
                    }
                    if (p.hasMin) {
                        const double lo = p.exclusiveMin ? std::nextafter(p.min, p.max) : p.min;
                        if (value.number < lo) { value.number = lo; value.clamped = true; }
                    }
                    if (p.hasMax && value.number > p.max) { value.number = p.max; value.clamped = true; }
                    electricalIssue(report, "ELECTRICAL_PARAM_OUT_OF_RANGE",
                                    electricalPointer(basePointer, "properties/" + p.key),
                                    "\"" + value.text + "\" is outside " + electrical_detail::boundText(p) +
                                        "; clamped to " + std::to_string(value.number),
                                    strict ? Severity::Error : Severity::Warning);
                    if (strict) out.valid = false;
                }
            } else if (p.kind == ElectricalParamSpec::Kind::Integer && !value.text.empty()) {
                value.numeric = true;
                value.number = std::atof(value.text.c_str());
            }
            out.parameters.emplace(p.key, std::move(value));
        }
    }
    out.definitionKey = electricalDefinitionProjection(def);
    std::string instanceProjection = out.definitionKey;
    for (const auto& kv : out.parameters) instanceProjection += ";" + kv.first + "=" + kv.second.text;
    out.instanceKey = sha256(instanceProjection);
    return report.errorCount == 0 && out.valid;
}

// Freeze the fixed-variant semantics into an instance's persisted overrides: copy
// the effective electrical values the definition supplied into `instanceProps`
// (only for editable parameters, and never overwriting an explicit override).
// A saved document therefore reopens with the same electrical behaviour even when
// the live library defaults changed in the meantime.
inline void freezeElectricalVariant(const PartDef& def, Props& instanceProps) {
    const ElectricalModelSpec* spec = electricalModelSpec(def.sim);
    if (!spec) return;
    Props effective = def.defaults;
    for (const auto& kv : instanceProps) effective[kv.first] = kv.second;
    for (const auto& p : spec->params) {
        if (!p.property) continue;
        if (instanceProps.count(p.key)) continue;
        auto it = effective.find(p.key);
        if (it != effective.end()) instanceProps[p.key] = it->second;
    }
}

// ---------------------------------------------------------------------------
// The `electrical` descriptor block (ProtoVirtuo-part v3)
//
//   "electrical": {
//     "model": "resistor", "model_version": 1,
//     "pin_roles": {"1": "passive"}, "pin_mapping": {"passive": "1"},
//     "parameters": {"resistance": {"property": "resistance", "unit": "ohm"}},
//     "property_constraints": {"resistance": {"kind": "si_number", "exclusive_min": 0}},
//     "capabilities": ["simulate", "wire"]
//   }
//
// The block is authoritative: when it is present the adapter resolves the model,
// pin mapping and constraints from it, and any disagreement with the legacy
// sim/simParams fields is an error rather than a silent choice.
// ---------------------------------------------------------------------------
inline Json electricalDescriptorJson(const PartDef& def) {
    Json electrical = Json::object();
    const ElectricalModelSpec* spec = electricalModelSpec(def.sim);
    const std::string model = spec ? spec->model : def.sim;
    electrical.set("model", model);
    electrical.set("model_version", spec ? spec->version : 1);
    Json pinRoles = Json::object();
    Json pinMapping = Json::object();
    for (size_t i = 0; i < def.pins.size(); ++i) {
        const std::string& id = def.pins[i].id;
        pinRoles.set(id, "passive");
        if (!pinMapping.has("passive")) pinMapping.set("passive", id);
    }
    if (spec) {
        for (const auto& role : spec->roles) {
            const int index = electricalPinIndex(def, role.role);
            if (index < 0) continue;
            const std::string& id = def.pins[static_cast<size_t>(index)].id;
            pinRoles.set(id, role.role);
            pinMapping.set(role.role, id);
        }
    }
    electrical.set("pin_roles", std::move(pinRoles));
    electrical.set("pin_mapping", std::move(pinMapping));
    Json parameters = Json::object();
    Json constraints = Json::object();
    if (spec) {
        for (const auto& p : spec->params) {
            Json entry = Json::object();
            entry.set("property", p.property ? p.key : def.simParams);
            entry.set("unit", p.unit);
            if (!p.fallback.empty()) entry.set("default", p.fallback);
            parameters.set(p.key, std::move(entry));
            Json constraint = Json::object();
            constraint.set("kind", p.kind == ElectricalParamSpec::Kind::SiNumber ? "si_number"
                                 : p.kind == ElectricalParamSpec::Kind::Integer ? "integer" : "choice");
            if (p.hasMin) constraint.set(p.exclusiveMin ? "exclusive_min" : "min", p.min);
            if (p.hasMax) constraint.set("max", p.max);
            if (!p.unit.empty()) constraint.set("unit", p.unit);
            constraints.set(p.key, std::move(constraint));
        }
    }
    electrical.set("parameters", std::move(parameters));
    electrical.set("property_constraints", std::move(constraints));
    Json capabilities = Json::array();
    if (spec && spec->simulates) capabilities.push("simulate");
    capabilities.push("wire");
    electrical.set("capabilities", std::move(capabilities));
    return electrical;
}

// Reads the `electrical` block. When the definition already carries a legacy
// sim/simParams pair, the two must describe the same behaviour or the descriptor
// is refused ("新格式与legacy字段同时存在时验证一致性，不能悄悄选择一方").
inline bool applyElectricalDescriptor(const Json& electrical, PartDef& def, ValidationReport& report,
                                      const std::string& pointer = "/part/electrical") {
    if (!electrical.isObject()) {
        electricalIssue(report, "ELECTRICAL_DESCRIPTOR_INVALID", pointer, "an electrical block is an object");
        return false;
    }
    const std::string model = electrical["model"].str();
    const int version = electrical["model_version"].i(1);
    const ElectricalModelSpec* spec = electricalModelSpec(model);
    if (!spec) {
        electricalIssue(report, "ELECTRICAL_MODEL_UNKNOWN", electricalPointer(pointer, "model"),
                        "model \"" + model + "\" is not in the controlled model table");
        return false;
    }
    if (version != spec->version) {
        electricalIssue(report, "ELECTRICAL_MODEL_VERSION_UNSUPPORTED", electricalPointer(pointer, "model_version"),
                        "model \"" + model + "\" version " + std::to_string(version) + " is not supported (expected " +
                            std::to_string(spec->version) + ")");
        return false;
    }
    // Consistency with a legacy description when both are present.
    if (!def.sim.empty() && def.sim != model) {
        electricalIssue(report, "ELECTRICAL_MODEL_CONFLICT", electricalPointer(pointer, "model"),
                        "electrical.model \"" + model + "\" disagrees with part.sim \"" + def.sim + "\"");
        return false;
    }
    // pin_mapping: role -> pin id. Required roles must be present and resolvable.
    const Json& mapping = electrical["pin_mapping"];
    std::map<std::string, int> byRole;
    if (mapping.isObject()) {
        for (const auto& kv : mapping.members()) {
            if (!kv.second.isString()) {
                electricalIssue(report, "ELECTRICAL_DESCRIPTOR_INVALID", electricalPointer(pointer, "pin_mapping"),
                                "pin mapping values are pin ids");
                return false;
            }
            const int index = electricalPinIndex(def, kv.second.str());
            if (index < 0) {
                electricalIssue(report, "ELECTRICAL_PIN_ROLE_MISSING", electricalPointer(pointer, "pin_mapping/" + kv.first),
                                "pin \"" + kv.second.str() + "\" does not exist on this definition");
                return false;
            }
            byRole[kv.first] = index;
        }
    }
    for (const auto& role : spec->roles) {
        if (role.required && !byRole.count(role.role)) {
            electricalIssue(report, "ELECTRICAL_PIN_ROLE_MISSING", electricalPointer(pointer, "pin_mapping"),
                            "model " + model + " needs a mapping for role \"" + role.role + "\"");
            return false;
        }
    }
    // Constraints may narrow the model bounds, never widen them.
    const Json& constraints = electrical["property_constraints"];
    if (constraints.isObject()) {
        for (const auto& kv : constraints.members()) {
            const ElectricalParamSpec* p = nullptr;
            for (const auto& candidate : spec->params)
                if (candidate.key == kv.first) p = &candidate;
            if (!p) {
                electricalIssue(report, "ELECTRICAL_PARAM_UNSUPPORTED", electricalPointer(pointer, "property_constraints/" + kv.first),
                                "\"" + kv.first + "\" is not a " + model + " parameter");
                return false;
            }
            const Json& row = kv.second;
            if (row.has("min") && (!p->hasMin || row["min"].num() < p->min)) {
                electricalIssue(report, "ELECTRICAL_PARAM_OUT_OF_RANGE",
                                electricalPointer(pointer, "property_constraints/" + kv.first + "/min"),
                                "the descriptor widens the model's lower bound");
                return false;
            }
            if (row.has("max") && (!p->hasMax || row["max"].num() > p->max)) {
                electricalIssue(report, "ELECTRICAL_PARAM_OUT_OF_RANGE",
                                electricalPointer(pointer, "property_constraints/" + kv.first + "/max"),
                                "the descriptor widens the model's upper bound");
                return false;
            }
        }
    }
    def.sim = model;
    // Fill the legacy string form so the classic consumers (and old readers) see
    // the same mapping instead of re-deriving it from the type name.
    if (def.simParams.empty()) {
        std::string encoded;
        for (const auto& role : spec->roles) {
            auto it = byRole.find(role.role);
            if (it == byRole.end()) continue;
            const std::string pinId = def.pins[static_cast<size_t>(it->second)].id;
            if (!encoded.empty()) encoded += ";";
            encoded += role.role + "=" + pinId;
        }
        def.simParams = encoded;
    }
    return report.errorCount == 0;
}

// ---------------------------------------------------------------------------
// Revision-aware cache
//
// Keyed by the exact DefinitionRef (kind, id, content hash, variant) plus the
// instance override digest. Unchanged models are not recomputed; a new content
// hash for the same (kind, id, variant) invalidates the stale entry.
// ---------------------------------------------------------------------------
class ElectricalModelCache {
public:
    bool resolve(const DefinitionRef& ref, const PartDef& def, const Props& instanceProps, ElectricalModelIR& out,
                 ValidationReport& report, bool strict = true) {
        std::lock_guard<std::mutex> lock(mutex_);
        const bool bounded = !ref.contentHash.empty() && !ref.id.empty() && ref.kind != ResourceKind::Invalid;
        const std::string logical = bounded ? logicalKey(ref) : std::string();
        if (bounded) {
            auto known = logicalHash_.find(logical);
            if (known != logicalHash_.end() && known->second != ref.contentHash) {
                invalidateLocked(logical);
                ++invalidations_;
            }
        }
        const std::string key = bounded ? refIdentity(ref) + "#" + instanceKeyFor(def, instanceProps)
                                        : "content:" + electricalDefinitionProjection(def) + "#" + instanceKeyFor(def, instanceProps);
        auto hit = entries_.find(key);
        if (hit != entries_.end()) {
            ++hits_;
            out = hit->second;
            if (bounded) logicalHash_[logical] = ref.contentHash;
            return report.errorCount == 0 && out.valid;
        }
        ++computations_;
        ElectricalModelIR fresh;
        const bool ok = resolveElectricalModel(def, instanceProps, fresh, report, strict);
        fresh.ref = ref;
        fresh.exact = bounded;
        if (bounded) logicalHash_[logical] = ref.contentHash;
        entries_[key] = fresh;
        out = std::move(fresh);
        return ok && report.errorCount == 0 && out.valid;
    }

    std::size_t computations() const { return computations_; }
    std::size_t hits() const { return hits_; }
    std::size_t invalidations() const { return invalidations_; }
    std::size_t size() const { return entries_.size(); }

    void invalidateLogical(ResourceKind kind, const std::string& id, const std::string& variant) {
        std::lock_guard<std::mutex> lock(mutex_);
        DefinitionRef ref;
        ref.kind = kind;
        ref.id = id;
        ref.variant = variant;
        invalidateLocked(logicalKey(ref));
        ++invalidations_;
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mutex_);
        entries_.clear();
        logicalHash_.clear();
    }

private:
    static std::string logicalKey(const DefinitionRef& ref) {
        return std::to_string(static_cast<int>(ref.kind)) + "|" + ref.id + "|" + (ref.variant.empty() ? "default" : ref.variant);
    }
    static std::string refIdentity(const DefinitionRef& ref) {
        return std::to_string(static_cast<int>(ref.kind)) + "|" + ref.id + "|" + ref.contentHash + "|" +
               (ref.variant.empty() ? "default" : ref.variant);
    }
    static std::string instanceKeyFor(const PartDef& def, const Props& props) {
        std::string projection = electricalDefinitionProjection(def);
        for (const auto& kv : props) projection += "|prop:" + kv.first + "=" + kv.second;
        return sha256(projection);
    }
    void invalidateLocked(const std::string& logical) {
        auto known = logicalHash_.find(logical);
        if (known == logicalHash_.end()) return;
        for (auto it = entries_.begin(); it != entries_.end();) {
            const DefinitionRef& ref = it->second.ref;
            if (ref.contentHash.empty()) { ++it; continue; }
            if (logicalKey(ref) == logical) it = entries_.erase(it);
            else ++it;
        }
        logicalHash_.erase(known);
    }

    mutable std::mutex mutex_;
    std::map<std::string, ElectricalModelIR> entries_;
    std::map<std::string, std::string> logicalHash_;
    std::size_t computations_ = 0, hits_ = 0, invalidations_ = 0;
};

// ---------------------------------------------------------------------------
// Legacy behaviour for a changed `type`
//
// A legacy part is resolved through its original `type` (and effective
// properties). If the current app resolves a different controlled model, pin
// mapping or effective value, the old behaviour cannot be represented: the
// caller must refuse with LEGACY_BEHAVIOR_UNREPRESENTABLE instead of silently
// degrading (firmware/analog behaviour would change under the user's feet).
// ---------------------------------------------------------------------------
struct LegacyElectricalDecision {
    bool representable = false;
    std::string code;
    std::string detail;
    std::vector<std::string> differences;
};

inline LegacyElectricalDecision classifyLegacyTypeChange(const std::string& legacyType, const PartDef& legacyResolved,
                                                         const Props& legacyProps, const PartDef& current,
                                                         const Props& currentProps) {
    LegacyElectricalDecision decision;
    decision.code = kLegacyBehaviorUnrepresentable;
    // An unchanged electrical description cannot have changed behaviour: model,
    // pin ids/order, simParams, defaults and internal buses are all folded into
    // the projection digest, and the instance overrides must match too. This also
    // covers descriptions the strict validator would refuse (a legacy datasheet
    // block whose pin ids do not match the built-in role names): refusing them as
    // "changed" would be false, and the adapter must still convert them.
    if (electricalDefinitionProjection(legacyResolved) == electricalDefinitionProjection(current) &&
        legacyProps == currentProps) {
        decision.representable = true;
        decision.code = kLegacyBehaviorPreserved;
        decision.detail = "the electrical description is unchanged";
        if (legacyType != current.type)
            decision.detail += " (type " + legacyType + " -> " + current.type + " only renamed the part)";
        return decision;
    }
    ValidationReport a, b;
    ElectricalModelIR legacyIr, currentIr;
    const bool legacyOk = resolveElectricalModel(legacyResolved, legacyProps, legacyIr, a, false);
    const bool currentOk = resolveElectricalModel(current, currentProps, currentIr, b, false);
    if (!legacyOk || !currentOk) {
        for (const auto& issue : a.issues) decision.differences.push_back("legacy:" + issue.code + ":" + issue.message);
        for (const auto& issue : b.issues) decision.differences.push_back("current:" + issue.code + ":" + issue.message);
        decision.detail = "the electrical description is not representable in the controlled model table";
        return decision;
    }
    if (legacyIr.wireableOnly != currentIr.wireableOnly) {
        decision.differences.push_back(legacyIr.wireableOnly ? "legacy part was wireable-only, current part simulates"
                                                            : "legacy part simulated, current part is wireable-only");
    }
    if (legacyIr.model != currentIr.model) {
        decision.differences.push_back("model: " + legacyIr.model + " -> " + currentIr.model);
    }
    if (!legacyIr.boardFamily.empty() || !currentIr.boardFamily.empty()) {
        if (legacyIr.boardFamily != currentIr.boardFamily)
            decision.differences.push_back("board family: " + legacyIr.boardFamily + " -> " + currentIr.boardFamily);
    }
    // Pin role identity: a wire stores a pin *index*, so the role must resolve to
    // the same position as well as the same id. Swapping two pin ids keeps the
    // role→id table identical while every existing connection now lands on the
    // other physical pad, which is a real behaviour change.
    auto roleTable = [](const ElectricalModelIR& ir) {
        std::map<std::string, std::pair<int, std::string>> table;
        for (const auto& p : ir.pins) table[p.role] = {p.index, p.pinId};
        return table;
    };
    auto describeRole = [](const std::pair<int, std::string>& pin) {
        return "pin " + pin.second + " (index " + std::to_string(pin.first) + ")";
    };
    const auto legacyRoles = roleTable(legacyIr);
    const auto currentRoles = roleTable(currentIr);
    if (legacyRoles != currentRoles) {
        for (const auto& kv : legacyRoles) {
            auto it = currentRoles.find(kv.first);
            if (it == currentRoles.end()) decision.differences.push_back("role \"" + kv.first + "\" missing on the current part");
            else if (it->second != kv.second)
                decision.differences.push_back("role \"" + kv.first + "\": " + describeRole(kv.second) + " -> " +
                                               describeRole(it->second));
        }
        for (const auto& kv : currentRoles)
            if (!legacyRoles.count(kv.first)) decision.differences.push_back("role \"" + kv.first + "\" is new");
    }
    // Effective electrical values (clamped exactly once by the IR).
    for (const auto& kv : legacyIr.parameters) {
        auto it = currentIr.parameters.find(kv.first);
        if (it == currentIr.parameters.end()) {
            decision.differences.push_back("parameter \"" + kv.first + "\" disappeared");
            continue;
        }
        if (kv.second.numeric && it->second.numeric) {
            if (kv.second.number != it->second.number)
                decision.differences.push_back("parameter \"" + kv.first + "\": " + kv.second.text + " -> " + it->second.text);
        } else if (kv.second.text != it->second.text) {
            decision.differences.push_back("parameter \"" + kv.first + "\": \"" + kv.second.text + "\" -> \"" + it->second.text + "\"");
        }
    }
    for (const auto& kv : currentIr.parameters)
        if (!legacyIr.parameters.count(kv.first)) decision.differences.push_back("parameter \"" + kv.first + "\" is new");
    // Internal conductive buses are part of the electrical behaviour.
    if (legacyResolved.buses != current.buses) decision.differences.push_back("internal buses changed");
    if (decision.differences.empty()) {
        decision.representable = true;
        decision.code = kLegacyBehaviorPreserved;
        decision.detail = "the legacy part keeps the same controlled model, pin mapping and effective values";
        if (legacyType != current.type)
            decision.detail += " (type " + legacyType + " -> " + current.type + " only renamed the part)";
        return decision;
    }
    decision.detail = "the legacy electrical behaviour cannot be preserved";
    return decision;
}

// ---------------------------------------------------------------------------
// Electrical islands (shared conductive graph, T10)
//
// One island is one simulated system: conductor components joined by the parts
// that couple them (a resistor, a battery, an MCU…), i.e. everything between
// which current can flow. Each island gets exactly one reference net, chosen
// deterministically. Two islands never short because their nets happen to share
// a display name: a display name is not a conductor key.
// ---------------------------------------------------------------------------
#ifdef PV_ELECTRICAL_GRAPH
struct ElectricalIsland {
    int index = 0;
    std::vector<int> nets;        // sorted net ids in this island
    std::vector<int> parts;       // part ids in this island (document order)
    int referenceNet = -1;
    bool referenceBySymbol = false;
    std::string referenceReason;
};

struct ElectricalIslandPlan {
    std::vector<ElectricalIsland> islands;
    std::map<int, int> netIsland;    // net -> island index
    std::map<int, int> partIsland;   // part -> island index
    std::set<int> referenceNets;
    // The reference of the island holding the first battery (then first board, then
    // island 0): the return-path analysis and gndNet keep their old meaning.
    int primaryReference = -1;
    int primaryIsland = -1;
    std::vector<int> floatingNets;   // nets with no simulated part (export still numbers them)

    int referenceOfPart(int partId) const {
        auto it = partIsland.find(partId);
        if (it == partIsland.end() || it->second < 0 || it->second >= static_cast<int>(islands.size())) return primaryReference;
        return islands[static_cast<size_t>(it->second)].referenceNet;
    }
};

inline bool electricalNetIsReference(const ElectricalIslandPlan& plan, int net) {
    return plan.referenceNets.count(net) != 0;
}

inline std::string foldElectricalNetName(const std::string& s) { return foldNetName(s); }

// Plan islands from the shared graph. `conn` must be built from the same document;
// its nets are grouped through the graph components of T10 and never re-derived
// here.
inline ElectricalIslandPlan planElectricalIslands(const Document& doc, const Connectivity& conn,
                                                   const std::set<int>& activeVep = {}) {
    ElectricalIslandPlan plan;
    pv::ConductiveGraphRules rules;
    rules.diagnostics = false;
    rules.visualDiagnostics = false;
    rules.breadboardOnly = conn.breadboardOnly();
    const pv::ConductiveGraph graph = pv::extractConductiveGraph(doc, pv::GraphSemantics::Native, rules);
    const int components = graph.componentCount();
    std::vector<int> uf(static_cast<size_t>(components > 0 ? components : 1));
    for (size_t i = 0; i < uf.size(); ++i) uf[i] = static_cast<int>(i);
    std::function<int(int)> find = [&](int x) {
        while (uf[static_cast<size_t>(x)] != x) {
            uf[static_cast<size_t>(x)] = uf[static_cast<size_t>(uf[static_cast<size_t>(x)])];
            x = uf[static_cast<size_t>(x)];
        }
        return x;
    };
    auto join = [&](int a, int b) {
        if (a < 0 || b < 0) return;
        a = find(a);
        b = find(b);
        if (a == b) return;
        if (a < b) uf[static_cast<size_t>(b)] = a;
        else uf[static_cast<size_t>(a)] = b;
    };
    // Net -> component via a pin, or via a wire for a pure-wire net.
    std::vector<int> netComponent(static_cast<size_t>(conn.numNets()), -1);
    for (int net = 0; net < conn.numNets(); ++net) {
        for (const auto& pin : conn.netPins(static_cast<size_t>(net))) {
            const int node = graph.pinNode(pin.part, pin.pin);
            if (node >= 0) {
                netComponent[static_cast<size_t>(net)] = graph.componentOf(node);
                break;
            }
        }
        if (netComponent[static_cast<size_t>(net)] >= 0) continue;
        for (const auto& wire : doc.wires) {
            if (conn.wireNet(wire.id) != net) continue;
            const int node = graph.wireNode(wire.id);
            if (node >= 0) {
                netComponent[static_cast<size_t>(net)] = graph.componentOf(node);
                break;
            }
        }
    }
    // Open sockets and read-only observers must not join two independent references.
    auto participates = [&](const PartInst& part) {
        return part.def && !part.def->sim.empty() && (!part.virtualElectrical() || activeVep.count(part.id));
    };
    // Devices couple every conductor they touch: their pins are one simulated system.
    for (const auto& part : doc.parts) {
        if (!participates(part)) continue;
        int first = -1;
        for (size_t i = 0; i < part.def->pins.size(); ++i) {
            const int node = graph.pinNode(part.id, static_cast<int>(i));
            if (node < 0) continue;
            const int component = graph.componentOf(node);
            if (first < 0) first = component;
            else join(first, component);
        }
    }
    // Also join components that a single Connectivity net maps to (legacy
    // semantics builds coarser nets than the native graph).
    for (int net = 0; net < conn.numNets(); ++net) {
        const int first = netComponent[static_cast<size_t>(net)];
        if (first < 0) continue;
        for (const auto& pin : conn.netPins(static_cast<size_t>(net))) {
            const int node = graph.pinNode(pin.part, pin.pin);
            if (node >= 0) join(first, graph.componentOf(node));
        }
    }
    std::map<int, int> islandOfRoot;
    for (int net = 0; net < conn.numNets(); ++net) {
        const int component = netComponent[static_cast<size_t>(net)];
        if (component < 0) {
            plan.floatingNets.push_back(net);
            continue;
        }
        const int root = find(component);
        auto inserted = islandOfRoot.emplace(root, static_cast<int>(plan.islands.size()));
        if (inserted.second) {
            ElectricalIsland island;
            island.index = static_cast<int>(plan.islands.size());
            plan.islands.push_back(std::move(island));
        }
        const int index = inserted.first->second;
        plan.islands[static_cast<size_t>(index)].nets.push_back(net);
        plan.netIsland[net] = index;
    }
    for (auto& island : plan.islands) std::sort(island.nets.begin(), island.nets.end());
    // Parts belong to the island of their first electrical pin.
    for (const auto& part : doc.parts) {
        if (!participates(part)) continue;
        for (size_t i = 0; i < part.def->pins.size(); ++i) {
            const int net = conn.netOf(part.id, static_cast<int>(i));
            auto it = plan.netIsland.find(net);
            if (it == plan.netIsland.end()) continue;
            plan.partIsland[part.id] = it->second;
            plan.islands[static_cast<size_t>(it->second)].parts.push_back(part.id);
            break;
        }
    }
    // Reference selection, per island. Preference: a GND/0 netProp symbol, then a
    // GND/0 user label, then the battery return pin, then a board GND pin, then the
    // lowest net id. Every rule is per island, so two islands with the same display
    // name never short and every island still gets exactly one 0 V reference.
    for (auto& island : plan.islands) {
        int bySymbol = -1, byLabel = -1, byBattery = -1, byBoard = -1;
        for (int net : island.nets) {
            const std::string symbol = foldElectricalNetName(conn.netSymbolName(net));
            if (bySymbol < 0 && (symbol == "gnd" || symbol == "0")) bySymbol = net;
        }
        if (bySymbol >= 0) {
            island.referenceNet = bySymbol;
            island.referenceBySymbol = true;
            island.referenceReason = "netProp symbol";
        }
        if (island.referenceNet < 0)
            for (int net : island.nets)
                for (const auto& label : conn.netLabelsOf(net)) {
                    const std::string folded = foldElectricalNetName(label);
                    if (byLabel < 0 && (folded == "gnd" || folded == "0")) byLabel = net;
                }
        if (island.referenceNet < 0 && byLabel >= 0) {
            island.referenceNet = byLabel;
            island.referenceReason = "GND net label";
        }
        if (island.referenceNet < 0) {
            for (const auto& part : doc.parts) {
                if (!part.def || (part.def->sim != "battery" && part.def->sim != "utp1306" && part.def->sim != "sdg1032x")) continue;
                auto islandOf = plan.partIsland.find(part.id);
                if (islandOf == plan.partIsland.end() || islandOf->second != island.index) continue;
                const int pin = part.def->pinIndex(part.def->sim == "sdg1032x" ? "gnd" : "minus");
                if (pin < 0) continue;
                const int net = conn.netOf(part.id, pin);
                if (byBattery < 0 && plan.netIsland.count(net) && plan.netIsland.at(net) == island.index) byBattery = net;
            }
            if (byBattery >= 0) {
                island.referenceNet = byBattery;
                island.referenceReason = "source return pin";
            }
        }
        if (island.referenceNet < 0) {
            for (const auto& part : doc.parts) {
                if (!part.def || (part.def->sim != "board" && part.def->sim != "mcu")) continue;
                auto islandOf = plan.partIsland.find(part.id);
                if (islandOf == plan.partIsland.end() || islandOf->second != island.index) continue;
                for (size_t i = 0; i < part.def->pins.size(); ++i) {
                    if (part.def->pins[i].name != "GND") continue;
                    const int net = conn.netOf(part.id, static_cast<int>(i));
                    if (byBoard < 0 && plan.netIsland.count(net) && plan.netIsland.at(net) == island.index) byBoard = net;
                }
            }
            if (byBoard >= 0) {
                island.referenceNet = byBoard;
                island.referenceReason = "board GND pin";
            }
        }
        if (island.referenceNet < 0 && !island.nets.empty()) {
            island.referenceNet = island.nets.front();
            island.referenceReason = "lowest net id";
        }
        if (island.referenceNet >= 0) plan.referenceNets.insert(island.referenceNet);
    }
    // Primary reference for legacy single-ground consumers: first battery, then
    // first board/mcu, then the first island.
    for (const auto& part : doc.parts) {
        if (plan.primaryReference >= 0 || !part.def || (part.def->sim != "battery" && part.def->sim != "utp1306" && part.def->sim != "sdg1032x")) continue;
        auto it = plan.partIsland.find(part.id);
        if (it == plan.partIsland.end()) continue;
        plan.primaryReference = plan.islands[static_cast<size_t>(it->second)].referenceNet;
        plan.primaryIsland = it->second;
    }
    for (const auto& part : doc.parts) {
        if (plan.primaryReference >= 0 || !part.def || (part.def->sim != "board" && part.def->sim != "mcu")) continue;
        auto it = plan.partIsland.find(part.id);
        if (it == plan.partIsland.end()) continue;
        plan.primaryReference = plan.islands[static_cast<size_t>(it->second)].referenceNet;
        plan.primaryIsland = it->second;
    }
    if (plan.primaryReference < 0 && !plan.islands.empty()) {
        plan.primaryIsland = 0;
        plan.primaryReference = plan.islands.front().referenceNet;
    }
    return plan;
}

// Fixed-variant preflight: a saved document must resolve its electrical behaviour
// from the exact definition snapshots bound to its parts, never from the live
// library defaults. Returns false (and reports errors) when a simulated part is
// unbound and `requireExact` is set; otherwise unbound parts are warnings.
inline bool fixedVariantPreflight(const Document& doc, ValidationReport& report, bool requireExact = false) {
    bool ok = true;
    for (const auto& part : doc.parts) {
        if (!part.def || part.def->sim.empty()) continue;
        if (!part.definition) {
            electricalIssue(report, "ELECTRICAL_VARIANT_NOT_FROZEN", "/parts",
                            (part.label.empty() ? part.type : part.label) +
                                ": electrical behaviour resolves from live defaults instead of an exact definition",
                            requireExact ? Severity::Error : Severity::Warning);
            if (requireExact) ok = false;
            continue;
        }
        const auto& descriptor = part.definition->projection();
        if (!descriptor.has(kElectricalDescriptorKey)) continue;  // legacy descriptor: sim/simParams are frozen in part
        const ElectricalModelSpec* spec = electricalModelSpec(part.def->sim);
        const auto& block = descriptor[kElectricalDescriptorKey];
        if (!spec) {
            electricalIssue(report, "ELECTRICAL_MODEL_UNKNOWN", "/parts",
                            (part.label.empty() ? part.type : part.label) + ": frozen model \"" + part.def->sim + "\" is unknown");
            ok = false;
            continue;
        }
        if (block["model"].str() != spec->model || block["model_version"].i(spec->version) != spec->version) {
            electricalIssue(report, "ELECTRICAL_MODEL_CONFLICT", "/parts",
                            (part.label.empty() ? part.type : part.label) + ": frozen electrical block disagrees with the part definition");
            ok = false;
        }
    }
    return ok;
}
#endif  // PV_ELECTRICAL_GRAPH

}  // namespace pv
