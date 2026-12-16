// ProtoVirtuo — autorouter, design-rule check, simulator, exporters, examples.
#pragma once
#include "arduino.h"
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "doc.h"
#include "vep.h"

// ---- PCB autorouter (grid A*, two layers with vias) ----
struct RouteResult {
    int routed = 0, failed = 0;
    std::string message;
};
RouteResult autoroute(Document& doc, const Connectivity& conn, bool ripUpAutorouted);

// ---- tidy wiring (tidy.cpp): right-angle runs on the grid, around parts ----
// Re-routes one wire with both ends on pins and marks it tidy; false if no route was found.
bool tidyWire(Document& doc, int wireId);
// Tidies the view's wires (or just `only`); returns how many were re-routed.
int tidyWires(Document& doc, int view, const std::set<int>* only = nullptr);

// ---- breadboard autorouter (bbrouter.cpp) ----
// Routes every connection the breadboard view still needs: one orthogonal wire per
// ratsnest pair, around part bodies, other nets' pins and existing wires, preferring
// short runs and few crossings. ripUp drops the wires a previous run made (BB wires
// with Wire::autorouted) before routing again; hand-drawn wires are obstacles.
RouteResult autorouteBreadboard(Document& doc, const Connectivity& conn, bool ripUp);

// ---- design rule check ----
struct DrcIssue {
    Vec2 pos;
    float radius = 30;
    std::string message;
};
std::vector<DrcIssue> runDrc(const Document& doc, const Connectivity& conn);

// ---- transient circuit simulator (see sim.cpp) ----
struct SimResult {
    bool ran = false;
    std::string message;
    double time = 0;                          // simulated seconds
    bool solveFailed = false;
    std::map<int, pv::vep::Reading> ports;
    std::vector<bool> measuredNets;           // zero in netVoltage can also mean an unsolved node
    std::vector<double> netVoltage;           // per global net
    std::map<int, float> brightness;          // LED part id -> 0..1 (above 1 = overdriven)
    std::map<int, uint32_t> glow;             // RGB LED part id -> mixed colour
    std::map<int, std::vector<float>> segments;  // 7-segment / RGB part id -> per-LED brightness
    // Displayed scope samples in volts and horizontal position (0..1 of the screen).
    std::map<int, std::array<std::vector<float>,4>> scope;
    std::map<int, std::vector<float>> scopeTrigger; // Trigger View after trigger coupling
    std::map<int, std::vector<float>> scopeX; // decreases at the scan wrap
    struct ScopeReading {
        double low = 0, high = 0, mean = 0, hz = 0;
    };
    std::map<int, std::array<ScopeReading,4>> scopeReadings;
    enum class TriggerState { Armed, Ready, Triggered, Auto, Scan, Stop, Complete };
    struct ScopeStatus {
        TriggerState trigger = TriggerState::Armed;
        bool peak = false;
        int averageCount = 0, averageTarget = 0;
        std::array<double,4> noiseRms{};
        double noisePercent = 0; // RMS as a percentage of one vertical division
    };
    std::map<int, ScopeStatus> scopeStatus;
    std::map<int, std::string> meterText;     // multimeter display
    std::map<int, float> activity;            // motor/buzzer/relay part id -> 0..1
    std::set<int> damaged;                    // parts beyond their ratings (smoke!)
    std::vector<std::string> warnings;        // real problems: drawn in red
    std::vector<std::string> notes;           // informational ("not simulated"), folded into one line
    // boards running a program (part id ->)
    struct Code {
        bool running = false;
        int line = 0;              // line being executed
        int errorLine = 0;         // compile or runtime error (0 = none)
        std::string error;
    };
    std::map<int, Code> code;
    std::map<int, std::string> serial;       // new Serial output during this step
    std::map<int, ard::OledFrame> oled;      // OLED part id -> what the sketch drew on it
    // ---- currents (for the return-path analysis, returnpath.cpp) ----
    // Net current each part pushes into each net: part id -> net id -> amps, where a
    // positive value means the part injects current into that net. Derived from the
    // model stamps of the last solve; empty when nothing was solved.
    std::map<int, std::map<int, double>> partNetCurrent;
    int gndNet = -1;            // reference net of that solve (-1: the circuit has no ground)
    bool currentsValid = false; // partNetCurrent is complete and KCL-consistent
};

class Simulator {
public:
    Simulator();
    ~Simulator();
    Simulator(const Simulator&) = delete;
    Simulator& operator=(const Simulator&) = delete;
    void reset();
    enum class Acquisition { Run, Stop, Single };
    // Per simulation session, never a property of the circuit.
    bool scopeNoiseEnabled = false;
    static constexpr double defaultScopeNoise = .5;
    double scopeNoisePercent = defaultScopeNoise;
    void acquire(int partId, Acquisition mode);
    Acquisition acquisition(int partId) const;
    void forceTrigger(int partId);
    void serialInput(int partId, const std::string& text);  // type into a board's Serial port
    // Advance the circuit by `seconds` of simulated time (1 ms steps, capped per call).
    SimResult step(const Document& doc, const Connectivity& conn, const std::set<int>& pressedButtons, double seconds, bool live = false,
                   const pv::vep::Window& ports = {});
    double time = 0;

private:
    struct Impl;
    Impl* impl_;
};

// Compile a board's program without running it (live syntax check). Returns false with the error line/message.
bool checkSketch(const PartInst& part, int& errorLine, std::string& error);

// Convenience: run a fresh simulation for `seconds` and return the final state.
SimResult simulate(const Document& doc, const Connectivity& conn, const std::set<int>& pressedButtons, double seconds = 0.5);

// ---- return-path analysis (returnpath.cpp) ----
// One current branch of a design: the current leaves the analysed net through the
// parts in `parts` and reaches the reference net. `current` is what the branch
// carries where it leaves that net; `wire` is its most-loaded wire (for the marker).
struct ReturnBranch {
    int net = -1;             // net the branch ends on (the next net towards GND)
    float current = 0;        // amps
    int wire = -1;            // its most-loaded wire, -1 when the branch has no wire
    int part = -1;            // the first part the current passes through
    std::vector<int> parts;   // the parts along the branch, in current order
    std::vector<int> nets;    // the nets along the branch, source first
};

struct ReturnPath {
    bool ok = false;
    std::string message;            // why the analysis could not run (empty when ok)
    int net = -1;                   // the analysed net
    int gnd = -1;                   // the reference net
    float total = 0;                // amps leaving `net` towards GND
    float maxCurrent = 0;           // biggest branch current
    int maxWire = -1;               // wire carrying the biggest return current
    std::map<int, float> wireCurrent;  // wire id -> amps, sign along pts.front()→back()
    std::map<int, float> netCurrent;   // net id -> amps of the return flow through it
    std::vector<ReturnBranch> branches;
    std::set<int> nets;                // nets on the return path
    std::set<int> parts;               // parts on the return path
};
// Traces the current that leaves `net` and reaches the ground net, using the currents
// of the last simulation (`sim.partNetCurrent`). The circuit must be simulated and the
// currents valid, otherwise the result carries a message and ok == false.
ReturnPath analyseReturnPath(const Document& doc, const Connectivity& conn, const SimResult& sim, int net);

// ---- feature self-tests (defined next to each feature, called from --selftest) ----
using TestFn = std::function<void(bool ok, const std::string& what)>;
void runNetTests(const TestFn& check);         // nets.cpp
void runBbRouteTests(const TestFn& check);     // bbrouter.cpp
void runReturnPathTests(const TestFn& check);  // returnpath.cpp

// Forward voltage of an LED colour in the real-time junction model; the SPICE export uses the
// same value so both engines agree at the operating point.
double ledForwardVoltage(const std::string& color);

// ---- exporters ----
bool exportGerberZip(const Document& doc, const Connectivity& conn, const std::string& zipPath, std::string* msg);
std::string exportSvg(const Document& doc, const Connectivity& conn, int view);
std::string exportBomCsv(const Document& doc);
std::string exportNetlistXml(const Document& doc, const Connectivity& conn);
struct SpiceOptions {
    enum Analysis { OP, TRAN, AC, DC } analysis = OP;
    double tstep = 1e-6, tstop = 1e-3;
    double fstart = 1.0, fstop = 1e6;
    int pointsPerDecade = 10;
    std::string dcSource;
    double dcStart = 0, dcStop = 5, dcStep = 0.5;
    bool externalDigital = false;
};
struct SpiceNetlist {
    std::string text;
    std::map<std::string,int> nodeNet;
    struct Ext { std::string srcName; int partId; int pin; double rout; };
    std::vector<Ext> externals;
    std::vector<std::string> skipped, warnings;
};
SpiceNetlist buildSpice(const Document&, const Connectivity&, const SpiceOptions& = SpiceOptions{});
std::string exportSpice(const Document& doc, const Connectivity& conn);
std::string exportSpice(const Document& doc, const Connectivity& conn, const SpiceOptions& options);

// Store-only ZIP writer (no compression library needed).
std::string makeZip(const std::vector<std::pair<std::string, std::string>>& files);

// MCP server: see mcp.h

// ---- example projects ----
struct Example {
    std::string title;
    std::function<void(Document&)> build;
};
const std::vector<Example>& examples();
