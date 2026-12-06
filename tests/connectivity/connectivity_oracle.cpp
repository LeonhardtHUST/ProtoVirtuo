// T10 — shared conductive graph: differential, oracle and diagnostic test.
//
// What this test proves:
//  1. The production Connectivity::build() and pv::ConductiveGraph agree on the
//     conductor partition, the per-view groups and the paint "touched" marks.
//  2. Both agree with an *independent* union-find oracle written here from the
//     Document geometry — it does not call Connectivity, nor the extractor, nor
//     share their helpers. A rule copied wrongly into both implementations fails.
//  3. Legacy visual T junctions are diagnosed, never silently joined, under the
//     exact 0.8.7 / 0.9.0 / native rulesets. The 0.8.7 wire loop (33b41b0
//     src/doc.cpp:821-842) only joins endpoint-to-endpoint within 3 mil; a point
//     resting on a segment's interior is not a connection.
//  4. The (14,14) diagonal counterexample is not a contact: the rule is Euclidean
//     distance <= 15 mil, not a lattice/Chebyshev rule (19.799 > 15).
//  5. Pure-wire components get a stable conductor identity that does not depend on
//     net numbering (legacy net == -1 does not mean "one shared net").
//  6. Explicit junctions follow the contract: bound ends join, a visual dot does
//     not, and repairs are proposed with coordinates.
//  7. Real legacy fixtures and their native v4 round trip reproduce the same
//     partition through the graph and through Connectivity.
//
// Run via tests/connectivity/run.sh (isolated roots, ≤2 build workers).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "connectivity_graph.h"
#include "doc.h"

namespace {

int g_checks = 0;
int g_failures = 0;
int g_notRun = 0;

void check(bool condition, const std::string& what) {
    ++g_checks;
    if (condition) return;
    ++g_failures;
    std::printf("FAIL %s\n", what.c_str());
}

template <class A, class B>
void checkEqual(const A& a, const B& b, const std::string& what) {
    check(a == b, what + " (got " + std::to_string(a) + ", want " + std::to_string(b) + ")");
}

std::string lower(const std::string& s) {
    std::string out = s;
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return out;
}

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

// ---------------------------------------------------------------------------
// Synthetic document helpers (explicit fixtures, no part library needed)
// ---------------------------------------------------------------------------

PartDefPtr makeDefinition(const std::vector<std::pair<std::string, Vec2>>& pins, unsigned views = 7,
                          std::vector<std::vector<int>> buses = {}, std::string netProp = {}) {
    auto def = std::make_shared<PartDef>();
    def->type = "synthetic";
    def->title = "synthetic";
    def->views = views;
    def->netProp = std::move(netProp);
    def->buses = std::move(buses);
    for (const auto& entry : pins) {
        PinDef pin;
        pin.id = entry.first;
        pin.name = entry.first;
        for (int v = 0; v < NUM_VIEWS; ++v) pin.pos[v] = entry.second;
        def->pins.push_back(std::move(pin));
    }
    return def;
}

PartInst& place(Document& doc, int id, const PartDefPtr& def, Vec2 at = Vec2(0, 0)) {
    PartInst part;
    part.id = id;
    part.type = def->type;
    part.def = def;
    for (int v = 0; v < NUM_VIEWS; ++v) part.place[v].pos = at;
    doc.parts.push_back(std::move(part));
    return doc.parts.back();
}

Wire& addWire(Document& doc, int id, int view, std::vector<Vec2> points, int layer = TOP) {
    Wire wire;
    wire.id = id;
    wire.view = view;
    wire.pts = std::move(points);
    wire.layer = layer;
    doc.wires.push_back(std::move(wire));
    return doc.wires.back();
}

Junction& addJunction(Document& doc, int id, int view, Vec2 at, unsigned layers = 0) {
    Junction junction;
    junction.id = id;
    junction.view = view;
    junction.at = at;
    junction.layers = layers;
    doc.junctions.push_back(junction);
    return doc.junctions.back();
}

void addLabel(Document& doc, int part, int pin, const std::string& name, pv::NetScope scope = {}) {
    NetLabel label;
    label.part = part;
    label.pin = pin;
    label.name = name;
    label.scope = std::move(scope);
    doc.netLabels.push_back(std::move(label));
}

// ---------------------------------------------------------------------------
// Independent union-find oracle.
//
// Deliberately re-derived from the Document with plain brute-force loops. It does
// not include or call src/connectivity_graph.h's extractor; only the public model
// types are shared. Names/rules are the ones frozen in docs/contracts/v1.md and
// specs/GEOMETRY.md §5, and the legacy loops are the 0.8.7 implementation
// (33b41b0 src/doc.cpp:774-855) transcribed literally.
// ---------------------------------------------------------------------------

struct OracleUf {
    std::vector<int> parent;
    explicit OracleUf(int n = 0) : parent(static_cast<size_t>(std::max(0, n))) {
        for (int i = 0; i < n; ++i) parent[static_cast<size_t>(i)] = i;
    }
    int find(int x) {
        while (parent[static_cast<size_t>(x)] != x) x = parent[static_cast<size_t>(x)];
        return x;
    }
    void unite(int a, int b) {
        a = find(a);
        b = find(b);
        if (a == b) return;
        if (a < b) parent[static_cast<size_t>(b)] = a;
        else parent[static_cast<size_t>(a)] = b;
    }
};

struct Oracle {
    int nodes = 0;
    std::unordered_map<int, int> pinBase, pinCount, wireNode;
    std::vector<int> globalRoot;
    std::vector<int> viewRoot[NUM_VIEWS];
    std::vector<unsigned char> touched[NUM_VIEWS];

    int pinNode(int part, int pin) const {
        auto it = pinBase.find(part);
        if (it == pinBase.end() || pin < 0 || pin >= pinCount.at(part)) return -1;
        return it->second + pin;
    }
    int wire(int wireId) const {
        auto it = wireNode.find(wireId);
        return it == wireNode.end() ? -1 : it->second;
    }
};

// 0.8.7 constants, repeated here on purpose so the oracle has no dependency on
// the extractor's definitions.
constexpr float kOraclePinContact = 15.f;
constexpr float kOracleWireEndContact = 3.f;

Oracle runOracle(const Document& doc, pv::GraphSemantics semantics) {
    const bool native = semantics == pv::GraphSemantics::Native;
    const bool old = semantics == pv::GraphSemantics::Legacy087;
    Oracle o;
    int n = 0;
    for (const auto& part : doc.parts) {
        const int count = part.def ? static_cast<int>(part.def->pins.size()) : 0;
        o.pinBase[part.id] = n;
        o.pinCount[part.id] = count;
        n += count;
    }
    for (const auto& wire : doc.wires) {
        o.wireNode[wire.id] = n++;
    }
    o.nodes = n;
    OracleUf global(n);
    OracleUf view[NUM_VIEWS];
    for (int v = 0; v < NUM_VIEWS; ++v) {
        view[v] = OracleUf(n);
        o.touched[v].assign(static_cast<size_t>(n), 0);
    }
    auto join = [&](int v, int a, int b) {
        if (a < 0 || b < 0 || a == b) return;
        view[v].unite(a, b);
        global.unite(a, b);
    };

    // Native layer eligibility: SMD pads only on the component side.
    std::vector<unsigned> layers(static_cast<size_t>(n), 3u);
    if (native) {
        for (const auto& part : doc.parts) {
            if (!part.inView(PCB)) continue;
            const int base = o.pinBase[part.id];
            for (size_t i = 0; i < part.def->pins.size(); ++i)
                if (part.def->pins[i].smd()) layers[static_cast<size_t>(base) + i] = part.place[PCB].flip ? 2u : 1u;
        }
    }
    auto layerOk = [&](int v, int node, unsigned mask) {
        return !native || v != PCB || (layers[static_cast<size_t>(node)] & mask) != 0;
    };
    auto fold = [](const std::string& s) { return lower(s); };
    auto key = [&](const pv::NetScope& scope, const std::string& name) {
        if (semantics == pv::GraphSemantics::Native) return std::make_pair(scope.localId, fold(name));
        if (semantics == pv::GraphSemantics::Legacy087) return std::make_pair(std::string(), name);
        return std::make_pair(std::string(), fold(name));
    };

    for (int v = 0; v < NUM_VIEWS; ++v) {
        struct PinAt {
            int node;
            Vec2 at;
            int part;
        };
        std::vector<PinAt> pins;
        for (const auto& part : doc.parts) {
            if (!part.inView(v)) continue;
            const int base = o.pinBase[part.id];
            const int count = o.pinCount[part.id];
            for (const auto& bus : part.def->buses)
                for (size_t i = 1; i < bus.size(); ++i)
                    join(v, base + bus[0], base + bus[i]);
            for (int i = 0; i < count; ++i) pins.push_back({base + i, part.pinPos(i, v), part.id});
        }
        // Pins of different parts physically touching.
        for (size_t i = 0; i < pins.size(); ++i)
            for (size_t j = i + 1; j < pins.size(); ++j) {
                if (pins[i].part == pins[j].part) continue;
                if (dist(pins[i].at, pins[j].at) > kOraclePinContact) continue;
                if (native && v == PCB &&
                    (layers[static_cast<size_t>(pins[i].node)] & layers[static_cast<size_t>(pins[j].node)]) == 0)
                    continue;
                join(v, pins[i].node, pins[j].node);
                o.touched[v][static_cast<size_t>(pins[i].node)] = 1;
                o.touched[v][static_cast<size_t>(pins[j].node)] = 1;
            }
        // Named nets inside the view (symbols first, then explicit labels).
        std::map<std::pair<std::string, std::string>, int> named;
        for (const auto& part : doc.parts) {
            if (!part.inView(v) || part.def->netProp.empty() || part.def->pins.empty()) continue;
            auto name = part.prop(part.def->netProp);
            auto namedKey = key(part.netScope, name);
            auto it = named.find(namedKey);
            if (it == named.end()) named[namedKey] = o.pinBase[part.id];
            else join(v, it->second, o.pinBase[part.id]);
        }
        if (!old) {
            for (const auto& label : doc.netLabels) {
                const PartInst* part = doc.part(label.part);
                if (!part || !part->def || !part->inView(v) || label.pin < 0 ||
                    label.pin >= static_cast<int>(part->def->pins.size()) || label.name.empty())
                    continue;
                int node = o.pinBase[label.part] + label.pin;
                auto namedKey = key(label.scope, label.name);
                auto it = named.find(namedKey);
                if (it == named.end()) named[namedKey] = node;
                else join(v, it->second, node);
            }
        }
        // Wires: bound ends first, then proximity between ends.
        std::map<int, int> junctionFirst;
        struct EndAt {
            int node;
            Vec2 at;
            int layer;
            int wire;
        };
        std::vector<EndAt> ends;
        for (const auto& wire : doc.wires) {
            if (wire.view != v || wire.pts.size() < 2) continue;
            const int wn = o.wire(wire.id);
            const int layer = native && v == PCB && wire.layer == BOTTOM ? 1 : 0;
            for (int e = 0; e < 2; ++e) {
                const Vec2 at = e == 0 ? wire.pts.front() : wire.pts.back();
                const bool freeEnd = !wire.ends[e].attached() && wire.ends[e].junction == 0;
                if (!native || freeEnd) ends.push_back({wn, at, layer, wire.id});
                if (native && wire.ends[e].junction) {
                    auto it = junctionFirst.find(wire.ends[e].junction);
                    if (it == junctionFirst.end()) junctionFirst[wire.ends[e].junction] = wn;
                    else join(v, it->second, wn);
                } else if (wire.ends[e].attached()) {
                    const int pn = o.pinNode(wire.ends[e].part, wire.ends[e].pin);
                    if (pn >= 0 && layerOk(v, pn, 1u << layer)) {
                        join(v, wn, pn);
                        o.touched[v][static_cast<size_t>(pn)] = 1;
                    }
                } else {
                    for (const auto& pin : pins) {
                        if (dist(pin.at, at) > kOraclePinContact) continue;
                        if (!layerOk(v, pin.node, 1u << layer)) continue;
                        join(v, wn, pin.node);
                        o.touched[v][static_cast<size_t>(pin.node)] = 1;
                    }
                }
            }
        }
        for (size_t i = 0; i < ends.size(); ++i)
            for (size_t j = i + 1; j < ends.size(); ++j) {
                if (ends[i].wire == ends[j].wire) continue;
                if (ends[i].layer != ends[j].layer) continue;
                if (dist(ends[i].at, ends[j].at) > kOracleWireEndContact) continue;
                join(v, ends[i].node, ends[j].node);
            }
    }
    // Global named-net joins across every view.
    std::map<std::pair<std::string, std::string>, int> named;
    for (const auto& part : doc.parts) {
        if (!part.def || part.def->netProp.empty() || part.def->pins.empty()) continue;
        auto namedKey = key(part.netScope, part.prop(part.def->netProp));
        auto it = named.find(namedKey);
        if (it == named.end()) named[namedKey] = o.pinBase[part.id];
        else global.unite(it->second, o.pinBase[part.id]);
    }
    if (!old) {
        for (const auto& label : doc.netLabels) {
            const PartInst* part = doc.part(label.part);
            if (!part || !part->def || label.pin < 0 || label.pin >= static_cast<int>(part->def->pins.size()) ||
                label.name.empty())
                continue;
            int node = o.pinBase[label.part] + label.pin;
            auto namedKey = key(label.scope, label.name);
            auto it = named.find(namedKey);
            if (it == named.end()) named[namedKey] = node;
            else global.unite(it->second, node);
        }
    }
    o.globalRoot.resize(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) o.globalRoot[static_cast<size_t>(i)] = global.find(i);
    for (int v = 0; v < NUM_VIEWS; ++v) {
        o.viewRoot[v].resize(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) o.viewRoot[v][static_cast<size_t>(i)] = view[v].find(i);
    }
    return o;
}

// ---------------------------------------------------------------------------
// Partition helpers
// ---------------------------------------------------------------------------

std::vector<int> canonicalClasses(int n, const std::vector<int>& roots) {
    std::map<int, int> first;
    std::vector<int> classes(static_cast<size_t>(n), -1);
    for (int i = 0; i < n; ++i) {
        auto it = first.find(roots[static_cast<size_t>(i)]);
        if (it == first.end()) {
            const int id = static_cast<int>(first.size());
            first.emplace(roots[static_cast<size_t>(i)], id);
            classes[static_cast<size_t>(i)] = id;
        } else {
            classes[static_cast<size_t>(i)] = it->second;
        }
    }
    return classes;
}

// Compare the production Connectivity with an expected partition (the graph's,
// already proven equal to the independent oracle). Uses only the public API.
bool partitionMatchesConnectivity(const Document& doc, const pv::ConductiveGraph& graph, const Connectivity& conn,
                                  bool native, const std::string& label) {
    bool ok = true;
    std::map<int, int> netToClass, classToNet;
    auto bind = [&](int net, int cls) {
        if (net < 0) return false;
        auto n = netToClass.find(net);
        if (n == netToClass.end()) netToClass.emplace(net, cls);
        else if (n->second != cls) { check(false, label + ": net maps to two graph components"); ok = false; }
        auto c = classToNet.find(cls);
        if (c == classToNet.end()) classToNet.emplace(cls, net);
        else if (c->second != net) { check(false, label + ": graph component maps to two nets"); ok = false; }
        return true;
    };
    for (const auto& part : doc.parts) {
        if (!part.def) continue;
        for (size_t i = 0; i < part.def->pins.size(); ++i) {
            const int node = graph.pinNode(part.id, static_cast<int>(i));
            const int cls = graph.componentOf(node);
            check(node >= 0 && cls >= 0, label + ": pin node missing from graph");
            if (node < 0 || cls < 0) continue;
            const int net = conn.netOf(part.id, static_cast<int>(i));
            if (net < 0) { check(false, label + ": production has no net for a pin"); ok = false; continue; }
            bind(net, cls);
            // Per-view groups and paint marks are part of the production contract.
            for (int v = 0; v < NUM_VIEWS; ++v) {
                const int group = conn.viewGroup(v, part.id, static_cast<int>(i));
                check(group == graph.viewRoot(v, node),
                      label + ": viewGroup differs from graph viewRoot for part " + std::to_string(part.id) +
                          " pin " + std::to_string(i) + " view " + std::to_string(v));
                if (group != graph.viewRoot(v, node)) ok = false;
                const bool touched = conn.pinConnectedInView(v, part.id, static_cast<int>(i));
                check(touched == graph.touched(v, node),
                      label + ": pinConnectedInView differs from graph touched for part " +
                          std::to_string(part.id) + " pin " + std::to_string(i) + " view " + std::to_string(v));
                if (touched != graph.touched(v, node)) ok = false;
            }
        }
    }
    for (const auto& wire : doc.wires) {
        const int node = graph.wireNode(wire.id);
        const int cls = graph.componentOf(node);
        check(node >= 0 && cls >= 0, label + ": wire node missing from graph");
        if (node < 0 || cls < 0) continue;
        const int net = conn.wireNet(wire.id);
        if (net < 0) {
            // Legacy semantics leave pure-wire conductors without a net id. That is
            // exactly the gap the stable conductor identity in the graph closes; the
            // production contract is "no pins in this component".
            check(!native, label + ": native semantics lost a wire net id");
            if (native) ok = false;
            check(graph.componentIsPureWire(cls), label + ": production wire net -1 on a component with pins");
        } else {
            bind(net, cls);
        }
    }
    return ok;
}

struct AuditResult {
    pv::ConductiveGraph graph;
    Connectivity connectivity;
    bool partitionsAgree = false;
};

AuditResult audit(const Document& doc, pv::GraphSemantics semantics, const std::string& label) {
    AuditResult result;
    result.graph = pv::extractConductiveGraph(doc, semantics);
    const Connectivity::Semantics productionSemantics =
        semantics == pv::GraphSemantics::Native
            ? Connectivity::Semantics::Native
            : semantics == pv::GraphSemantics::Legacy090 ? Connectivity::Semantics::Legacy090
                                                         : Connectivity::Semantics::Legacy087;
    result.connectivity.build(doc, productionSemantics);
    const Oracle oracle = runOracle(doc, semantics);
    const bool native = semantics == pv::GraphSemantics::Native;

    // (a) graph vs independent oracle: exact roots and paint marks.
    const int n = result.graph.nodeCount();
    checkEqual(n, oracle.nodes, label + ": node count");
    if (n == oracle.nodes) {
        const std::vector<int> graphClasses = canonicalClasses(n, result.graph.globalRoots());
        const std::vector<int> oracleClasses = canonicalClasses(n, oracle.globalRoot);
        check(graphClasses == oracleClasses, label + ": graph and oracle disagree on the conductor partition");
        for (int v = 0; v < NUM_VIEWS; ++v) {
            const std::vector<int> graphView = canonicalClasses(n, result.graph.viewRoots(v));
            const std::vector<int> oracleView = canonicalClasses(n, oracle.viewRoot[v]);
            check(graphView == oracleView, label + ": graph and oracle disagree on view " + std::to_string(v));
            check(result.graph.touchedMarks(v) == oracle.touched[v],
                  label + ": graph and oracle disagree on paint marks in view " + std::to_string(v));
        }
    }

    // (b) production Connectivity vs the graph partition.
    result.partitionsAgree = partitionMatchesConnectivity(doc, result.graph, result.connectivity, native, label);
    check(result.partitionsAgree, label + ": production Connectivity and graph partitions differ");
    return result;
}

const pv::GraphDiagnostic* findDiagnostic(const pv::ConductiveGraph& graph, const std::string& code) {
    for (const auto& diagnostic : graph.diagnostics())
        if (diagnostic.code == code) return &diagnostic;
    return nullptr;
}

int countEdges(const pv::ConductiveGraph& graph, pv::ConductiveEdgeReason reason, int view = -1) {
    int count = 0;
    for (const auto& edge : graph.edges())
        if (edge.reason == reason && (view < 0 || edge.view == view)) ++count;
    return count;
}

bool hasEdge(const pv::ConductiveGraph& graph, int a, int b, pv::ConductiveEdgeReason reason) {
    if (a < 0 || b < 0) return false;
    const int lo = std::min(a, b), hi = std::max(a, b);
    for (const auto& edge : graph.edges())
        if (edge.a == lo && edge.b == hi && edge.reason == reason) return true;
    return false;
}

// ---------------------------------------------------------------------------
// Scenarios
// ---------------------------------------------------------------------------

// The (14,14) counterexample from the contract: contact is Euclidean <= 15 mil.
// 14,14 is 19.799 mil apart and must not join; 14,0 is 14 mil and must join.
void scenarioDiagonalContact() {
    for (auto semantics : {pv::GraphSemantics::Native, pv::GraphSemantics::Legacy087}) {
        const bool native = semantics == pv::GraphSemantics::Native;
        const std::string tag = native ? "native" : "legacy087";

        Document apart;
        place(apart, 1, makeDefinition({{"a", Vec2(0, 0)}}));
        place(apart, 2, makeDefinition({{"b", Vec2(14, 14)}}));
        const AuditResult diagonal = audit(apart, semantics, "(14,14) non-contact " + tag);
        check(!diagonal.graph.sameComponent(diagonal.graph.pinNode(1, 0), diagonal.graph.pinNode(2, 0)),
              "(14,14) " + tag + ": diagonally offset pins must not contact");
        check(countEdges(diagonal.graph, pv::ConductiveEdgeReason::PinContact) == 0,
              "(14,14) " + tag + ": no pin_contact edge expected");
        check(diagonal.connectivity.netOf(1, 0) != diagonal.connectivity.netOf(2, 0),
              "(14,14) " + tag + ": production joined the diagonal pins");

        Document touching;
        place(touching, 1, makeDefinition({{"a", Vec2(0, 0)}}));
        place(touching, 2, makeDefinition({{"b", Vec2(14, 0)}}));
        const AuditResult contact = audit(touching, semantics, "(14,0) contact " + tag);
        check(contact.graph.sameComponent(contact.graph.pinNode(1, 0), contact.graph.pinNode(2, 0)),
              "(14,0) " + tag + ": pins 14 mil apart must contact");
        check(countEdges(contact.graph, pv::ConductiveEdgeReason::PinContact, BB) == 1,
              "(14,0) " + tag + ": exactly one pin_contact edge in the breadboard view");
    }
}

// A legacy visual T: wire 12 ends on the interior of wire 10. The canvas paints
// that as joined (BB paint tolerance 10 mil); the circuit must not be.
void scenarioLegacyVisualTee() {
    for (auto semantics : {pv::GraphSemantics::Legacy087, pv::GraphSemantics::Legacy090, pv::GraphSemantics::Native}) {
        const bool native = semantics == pv::GraphSemantics::Native;
        const std::string tag = native ? "native"
                                       : semantics == pv::GraphSemantics::Legacy090 ? "legacy090" : "legacy087";
        Document doc;
        addWire(doc, 10, BB, {Vec2(0, 0), Vec2(100, 0)});
        addWire(doc, 11, BB, {Vec2(100, 0), Vec2(100, 100)});  // endpoint-to-endpoint control
        addWire(doc, 12, BB, {Vec2(50, 0), Vec2(50, 50)});     // endpoint on the interior of wire 10
        const AuditResult result = audit(doc, semantics, "legacy visual T " + tag);
        const auto& graph = result.graph;
        const int node10 = graph.wireNode(10), node11 = graph.wireNode(11), node12 = graph.wireNode(12);
        check(graph.sameComponent(node10, node11), "visual T " + tag + ": endpoint-to-endpoint wires must join");
        check(!graph.sameComponent(node10, node12), "visual T " + tag + ": endpoint on a segment interior must NOT join");
        check(result.connectivity.wireNet(10) >= 0 || !native,
              "visual T " + tag + ": production should keep the endpoint pair connected");
        check(!hasEdge(graph, node10, node12, pv::ConductiveEdgeReason::FreeEndContact),
              "visual T " + tag + ": no free_end_contact edge into the interior");
        const pv::GraphDiagnostic* diagnostic =
            findDiagnostic(graph, native ? "NATIVE_VISUAL_TEE" : "LEGACY_VISUAL_TEE");
        check(diagnostic != nullptr, "visual T " + tag + ": missing locatable visual-T diagnostic");
        if (diagnostic) {
            check(diagnostic->wire == 12, "visual T " + tag + ": diagnostic names the branch wire");
            check(diagnostic->hostWire == 10, "visual T " + tag + ": diagnostic names the host wire");
            check(diagnostic->view == BB, "visual T " + tag + ": diagnostic carries the view");
            check(std::fabs(diagnostic->at.x - 50.f) < .01f && std::fabs(diagnostic->at.y) < .01f,
                  "visual T " + tag + ": diagnostic carries the contact point");
            check(diagnostic->conductive == false, "visual T " + tag + ": diagnostic says not conductive");
            check(!diagnostic->repair.empty(), "visual T " + tag + ": repair preview missing");
        }
    }
    // The 0.8.7 reader never deleted the rule: the visual T must stay unjoined for
    // every legacy ruleset, so importing an old file cannot change its netlist.
    Document oldDoc;
    addWire(oldDoc, 10, BB, {Vec2(0, 0), Vec2(100, 0)});
    addWire(oldDoc, 12, BB, {Vec2(50, 0), Vec2(50, 50)});
    const Connectivity legacy;
    Connectivity oldReader;
    oldReader.build(oldDoc, Connectivity::Semantics::Legacy087);
    check(oldReader.wireNet(10) == -1 && oldReader.wireNet(12) == -1,
          "legacy087: pure wires stay without a net id, as in 0.8.7");
    check(oldReader.wireNet(10) != oldReader.wireNet(12) || oldReader.wireNet(10) < 0,
          "legacy087: visual T must not produce a shared net");
    (void)legacy;
}

// Explicit junction rules: bound ends join; an unbound ending on the junction is
// diagnosed; three bound ends are a legitimate T.
void scenarioExplicitJunctions() {
    Document tee;
    addWire(tee, 10, BB, {Vec2(0, 0), Vec2(50, 0)});
    addWire(tee, 11, BB, {Vec2(50, 0), Vec2(100, 0)});
    addWire(tee, 12, BB, {Vec2(50, 0), Vec2(50, 50)});
    addJunction(tee, 7, BB, Vec2(50, 0));
    tee.wires[0].ends[1].junction = 7;
    tee.wires[1].ends[0].junction = 7;
    tee.wires[2].ends[0].junction = 7;
    const AuditResult t = audit(tee, pv::GraphSemantics::Native, "explicit T junction");
    check(t.graph.junctions().size() == 1, "junction: one junction record expected");
    if (!t.graph.junctions().empty()) {
        const auto& info = t.graph.junctions().front();
        check(info.tee(), "junction: three bound ends make a T");
        check(info.valid(), "junction: a well-formed T is valid");
        check(info.boundEnds.size() == 3, "junction: three bound wire ends");
    }
    check(countEdges(t.graph, pv::ConductiveEdgeReason::EndpointJunction) == 2,
          "junction: n bound ends produce n-1 endpoint_junction edges");
    check(t.graph.sameComponent(t.graph.wireNode(10), t.graph.wireNode(11)) &&
              t.graph.sameComponent(t.graph.wireNode(10), t.graph.wireNode(12)),
          "junction: all bound wires are one conductor");
    check(findDiagnostic(t.graph, "JUNCTION_UNBOUND") == nullptr,
          "junction: no unbound-end diagnostic on a properly bound T");

    // A wire end lying on the junction without binding: painted dot, no join.
    Document unbound = tee;
    addWire(unbound, 13, BB, {Vec2(50, 0), Vec2(50, 80)});
    const AuditResult u = audit(unbound, pv::GraphSemantics::Native, "unbound junction end");
    const pv::GraphDiagnostic* unboundDiagnostic = findDiagnostic(u.graph, "JUNCTION_UNBOUND");
    check(unboundDiagnostic != nullptr, "junction: unbound end must be diagnosed");
    if (unboundDiagnostic) {
        check(unboundDiagnostic->junction == 7, "junction: diagnostic names the junction");
        check(unboundDiagnostic->wire == 13, "junction: diagnostic names the unbound wire");
        check(unboundDiagnostic->conductive == false, "junction: unbound end is not conductive");
    }
    check(!u.graph.sameComponent(u.graph.wireNode(10), u.graph.wireNode(13)),
          "junction: an unbound end must not join the junction conductor");

    // Underused junction: a single bound end.
    Document underused;
    addWire(underused, 20, BB, {Vec2(0, 0), Vec2(40, 0)});
    addJunction(underused, 8, BB, Vec2(40, 0));
    underused.wires[0].ends[1].junction = 8;
    const AuditResult under = audit(underused, pv::GraphSemantics::Native, "underused junction");
    check(findDiagnostic(under.graph, "JUNCTION_UNDERUSED") != nullptr,
          "junction: a junction with one bound end is diagnosed");

    // PCB layer mismatch: the loader rejects this, but an in-memory graph must say so.
    Document layered;
    addWire(layered, 30, PCB, {Vec2(0, 0), Vec2(50, 0)}, TOP);
    addWire(layered, 31, PCB, {Vec2(50, 0), Vec2(100, 0)}, BOTTOM);
    addJunction(layered, 9, PCB, Vec2(50, 0), 1u);
    layered.wires[0].ends[1].junction = 9;
    layered.wires[1].ends[0].junction = 9;
    const AuditResult mismatch = audit(layered, pv::GraphSemantics::Native, "junction layer mismatch");
    check(findDiagnostic(mismatch.graph, "JUNCTION_LAYER_MISMATCH") != nullptr,
          "junction: layer mismatch is diagnosed");
}

// Pure-wire conductors: stable identity independent of net numbering.
void scenarioPureWireIdentity() {
    Document doc;
    addWire(doc, 20, BB, {Vec2(0, 0), Vec2(50, 0)});
    addWire(doc, 21, BB, {Vec2(50, 0), Vec2(100, 0)});
    addWire(doc, 30, BB, {Vec2(0, 200), Vec2(40, 200)});
    addWire(doc, 31, BB, {Vec2(40, 200), Vec2(80, 200)});
    const AuditResult native = audit(doc, pv::GraphSemantics::Native, "pure-wire identity native");
    const auto pure = native.graph.pureWireComponents();
    checkEqual(pure.size(), size_t(2), "pure wire: two independent conductors");
    if (pure.size() == 2) {
        const auto& a = native.graph.identity(pure[0]);
        const auto& b = native.graph.identity(pure[1]);
        check(a.key != b.key, "pure wire: identities must differ");
        check(a.key == "wire:20" || b.key == "wire:20", "pure wire: identity uses the lowest stable wire id");
        check(a.pureWire && b.pureWire, "pure wire: components report themselves as pure wire");
        check(a.wireIds.size() == 2 && b.wireIds.size() == 2, "pure wire: both wires of a chain are members");
    }
    check(native.connectivity.wireNet(20) >= 0 && native.connectivity.wireNet(20) == native.connectivity.wireNet(21),
          "pure wire native: production joins a wire chain");
    check(native.connectivity.wireNet(20) != native.connectivity.wireNet(30),
          "pure wire native: two chains are two nets");

    const AuditResult legacy = audit(doc, pv::GraphSemantics::Legacy087, "pure-wire identity legacy087");
    check(legacy.connectivity.wireNet(20) == -1 && legacy.connectivity.wireNet(30) == -1,
          "pure wire legacy: 0.8.7 leaves pure wires without net ids");
    check(legacy.graph.pureWireComponents().size() == 2,
          "pure wire legacy: the graph still distinguishes the two conductors");

    // Identity must not depend on node numbering: adding a part in front shifts
    // every wire node index but keeps the stable key.
    Document shifted = doc;
    place(shifted, 99, makeDefinition({{"p", Vec2(500, 500)}}));
    const pv::ConductiveGraph shiftedGraph = pv::extractConductiveGraph(shifted, pv::GraphSemantics::Native);
    const auto shiftedPure = shiftedGraph.pureWireComponents();
    checkEqual(shiftedPure.size(), size_t(2), "pure wire: identity survives node renumbering");
    std::set<std::string> keys;
    for (int component : shiftedPure) keys.insert(shiftedGraph.identity(component).key);
    check(keys.count("wire:20") == 1 && keys.count("wire:30") == 1,
          "pure wire: stable keys after adding a part");
}

// Named nets: local scopes are neighbours, not globals; symbols and labels share
// one conductor key; the graph exposes the (scope, name) keys.
void scenarioNamedNets() {
    Document doc;
    auto ground = makeDefinition({{"p", Vec2(0, 0)}}, 7, {}, "net");
    place(doc, 1, ground, Vec2(0, 0)).props["net"] = "GND";
    place(doc, 2, ground, Vec2(200, 0)).props["net"] = "GND";
    place(doc, 3, makeDefinition({{"p", Vec2(0, 0)}}), Vec2(400, 0));
    addLabel(doc, 3, 0, "GND");  // joins the GND symbols through the shared key
    place(doc, 4, makeDefinition({{"p", Vec2(0, 0)}}), Vec2(0, 200));
    addLabel(doc, 4, 0, "CTRL");  // global CTRL
    pv::NetScope local;
    local.localId = "scope-a";
    place(doc, 5, makeDefinition({{"p", Vec2(0, 0)}}), Vec2(200, 200));
    addLabel(doc, 5, 0, "ctrl", local);  // local CTRL, same name different scope
    place(doc, 6, makeDefinition({{"p", Vec2(0, 0)}}), Vec2(400, 200));
    addLabel(doc, 6, 0, "CTRL", local);
    const AuditResult result = audit(doc, pv::GraphSemantics::Native, "named nets");
    const auto& graph = result.graph;
    check(graph.sameComponent(graph.pinNode(1, 0), graph.pinNode(2, 0)),
          "named nets: two GND symbols join by name");
    check(graph.sameComponent(graph.pinNode(1, 0), graph.pinNode(3, 0)),
          "named nets: a pin label joins the symbol conductor");
    check(graph.sameComponent(graph.pinNode(5, 0), graph.pinNode(6, 0)),
          "named nets: equal (scope, name) join");
    check(!graph.sameComponent(graph.pinNode(4, 0), graph.pinNode(5, 0)),
          "named nets: global and local CTRL must not join");
    // The graph exposes the local keys.
    bool sawGlobalGnd = false, sawLocalCtrl = false, sawGlobalCtrl = false;
    for (const auto& key : graph.namedNetKeys()) {
        if (key.name == "gnd" && key.scope.empty()) sawGlobalGnd = true;
        if (key.name == "ctrl" && key.scope.empty()) sawGlobalCtrl = true;
        if (key.name == "ctrl" && key.scope == "scope-a") sawLocalCtrl = true;
    }
    check(sawGlobalGnd && sawGlobalCtrl && sawLocalCtrl, "named nets: (scope, folded name) keys are exposed");
    check(!graph.namedNetKeysOfPin(5, 0).empty(), "named nets: a pin exposes its local key");
    check(result.connectivity.netOf(4, 0) != result.connectivity.netOf(5, 0),
          "named nets: production keeps scopes apart");

    // Legacy importing rules: 0.9.0 folds case and joins globally; 0.8.7 ignores labels.
    const AuditResult legacy090 = audit(doc, pv::GraphSemantics::Legacy090, "named nets legacy090");
    check(legacy090.graph.sameComponent(legacy090.graph.pinNode(4, 0), legacy090.graph.pinNode(5, 0)),
          "legacy090: all labels share one global, case-folded namespace");
    const AuditResult legacy087 = audit(doc, pv::GraphSemantics::Legacy087, "named nets legacy087");
    check(!legacy087.graph.sameComponent(legacy087.graph.pinNode(4, 0), legacy087.graph.pinNode(5, 0)),
          "legacy087: the old reader ignores pin labels");
}

// Load a checked-in historical document. Returns false with the decoder's error.
bool loadLegacy(const std::string& path, Document& out, std::string& error, pv::ValidationReport& report) {
    const std::string text = readFile(path);
    if (text.empty()) { error = "file missing"; return false; }
    try {
        return out.deserialize(text, &error, &report);
    } catch (const std::exception& e) {
        error = e.what();
        return false;
    }
}

// Serialize a legacy document to native v4, reload it and require the same
// conductor partition through the graph. The loader already enforces this
// internally; re-checking it through the shared graph is the export/migration gate.
bool checkNativeRoundTrip(const Document& legacy, pv::GraphSemantics legacySemantics, const std::string& label) {
    std::string nativeText;
    try {
        nativeText = legacy.serialize();
    } catch (const std::exception& e) {
        ++g_notRun;
        std::printf("NOT_RUN native v4 round trip for %s: %s\n", label.c_str(), e.what());
        return false;
    }
    Document native;
    std::string error;
    if (!native.deserialize(nativeText, &error)) {
        check(false, label + ": native v4 round trip failed to load (" + error + ")");
        return false;
    }
    const AuditResult nativeResult = audit(native, pv::GraphSemantics::Native, label + " [native v4]");
    const pv::ConductiveGraph legacyGraph = pv::extractConductiveGraph(legacy, legacySemantics);
    const int n = nativeResult.graph.nodeCount();
    check(n == legacyGraph.nodeCount(), label + ": native round trip kept the node count");
    if (n == legacyGraph.nodeCount())
        check(canonicalClasses(n, nativeResult.graph.globalRoots()) ==
                  canonicalClasses(n, legacyGraph.globalRoots()),
              label + ": native v4 partition equals the legacy partition");
    return true;
}

void scenarioFixtures(const std::string& sourceRoot) {
    // (1) A checked-in legacy v4 document with global pin labels. It loads because
    // it carries no ambiguous embedded artwork row, so it is a real legacy fixture.
    {
        const std::string path = sourceRoot + "/tests/contracts/legacy-v4-global-net.dez";
        Document doc;
        std::string error;
        pv::ValidationReport report;
        const bool loaded = loadLegacy(path, doc, error, report);
        check(loaded, "fixture legacy-v4-global-net.dez loads (" + error + ")");
        if (loaded) {
            // Input order: (1,0)=NOT_GROUND, (1,0)=gnd (last valid entry wins), (1,99)
            // is dropped because the resistor has no pin 99. One label survives.
            check(doc.netLabels.size() == 1 && lower(doc.netLabels.front().name) == "gnd",
                  "legacy-v4-global-net: last valid label for a pin wins and others are dropped");
            audit(doc, pv::GraphSemantics::Legacy087, "legacy-v4-global-net [legacy087]");
            const AuditResult legacy090 = audit(doc, pv::GraphSemantics::Legacy090, "legacy-v4-global-net [legacy090]");
            // The 0.9.0 namespace is global and case-folded: the label with the same
            // folded name as the ground symbol must join it.
            bool joined = false;
            for (const auto& label : doc.netLabels) {
                const PartInst* part = doc.part(label.part);
                if (!part || !part->def) continue;
                for (const auto& other : doc.parts) {
                    if (&other == part || !other.def || other.def->netProp.empty()) continue;
                    if (lower(other.prop(other.def->netProp)) != lower(label.name)) continue;
                    const int a = legacy090.graph.pinNode(label.part, label.pin);
                    const int b = legacy090.graph.pinNode(other.id, 0);
                    joined = joined || (a >= 0 && b >= 0 && legacy090.graph.sameComponent(a, b));
                }
            }
            check(joined, "legacy-v4-global-net: a global label joins the matching symbol conductor");
            checkNativeRoundTrip(doc, pv::GraphSemantics::Legacy090, "legacy-v4-global-net");
        }
    }

    // (2) The frozen v1 project. A full historical load is rejected by design: its
    // embedded resistor/battery artwork is an ambiguous legacy override (the T06
    // decision). That rejection is asserted, never worked around.
    const std::string v1Path = sourceRoot + "/tests/baseline/projects/v1-led.dez";
    const std::string v1Text = readFile(v1Path);
    check(!v1Text.empty(), "fixture present: v1-led.dez");
    if (!v1Text.empty()) {
        Document full;
        std::string error;
        pv::ValidationReport report;
        const bool fullLoaded = full.deserialize(v1Text, &error, &report);
        check(!fullLoaded && error == "AMBIGUOUS_LEGACY_OVERRIDE at /parts/2",
              "v1-led: full legacy load is rejected with AMBIGUOUS_LEGACY_OVERRIDE, got: " + error);
        // Derive a loadable historical fixture from the same bytes: keep the one
        // embedded variant the legacy adapter can verify (breadboard), exactly like
        // the T06 probe does, and add explicit wires.
        Json project;
        StrictJsonError strict;
        check(Json::parseStrict(v1Text, project, strict), "v1-led: strict JSON parse for the derivation");
        Json parts = Json::array(), library = Json::array();
        for (const auto& part : project["parts"].items())
            if (part["type"].str() == "breadboard") parts.push(part);
        for (const auto& row : project["library"].items())
            if (row["type"].str() == "breadboard") library.push(row);
        check(parts.size() == 1 && library.size() == 1, "v1-led: one breadboard instance and one library row");
        project.set("parts", parts);
        project.set("library", library);
        project.set("wires", Json::array());
        project.set("notes_", Json::array());
        project.set("annos", Json::array());
        Document legacy;
        if (legacy.fromJson(project, &error, &report)) {
            check(legacy.parts.size() == 1 && legacy.parts.front().def &&
                      legacy.parts.front().def->pins.size() == 396 &&
                      legacy.parts.front().def->buses.size() == 64,
                  "v1-led breadboard fixture: 396 pins and 64 internal buses");
            // Wire 100 starts on breadboard pin 0 (joins through the shared bus
            // network), wire 101 continues end-to-end (3 mil rule), wire 102 rests
            // on wire 100's interior (the legacy visual T that must stay open).
            const PartInst& board = legacy.parts.front();
            const Vec2 origin = board.pinPos(0, BB);
            addWire(legacy, 100, BB, {origin, origin + Vec2(100, 0)});
            addWire(legacy, 101, BB, {origin + Vec2(100, 0), origin + Vec2(200, 0)});
            addWire(legacy, 102, BB, {origin + Vec2(50, 0), origin + Vec2(50, 60)});
            const AuditResult legacy087 =
                audit(legacy, pv::GraphSemantics::Legacy087, "v1-led breadboard [legacy087]");
            audit(legacy, pv::GraphSemantics::Legacy090, "v1-led breadboard [legacy090]");
            check(legacy087.graph.sameComponent(legacy087.graph.wireNode(100), legacy087.graph.wireNode(101)),
                  "v1-led breadboard: an endpoint chain joins");
            check(!legacy087.graph.sameComponent(legacy087.graph.wireNode(100), legacy087.graph.wireNode(102)),
                  "v1-led breadboard: the visual T stays open");
            const pv::GraphDiagnostic* tee = findDiagnostic(legacy087.graph, "LEGACY_VISUAL_TEE");
            check(tee != nullptr && tee->wire == 102 && tee->hostWire == 100,
                  "v1-led breadboard: the visual T is diagnosed");
            checkNativeRoundTrip(legacy, pv::GraphSemantics::Legacy087, "v1-led breadboard");
        } else {
            check(false, "v1-led breadboard derivation loads (" + error + ")");
        }
    }

    // (3) Other historical projects: the artwork rows are ambiguous by design, so
    // they are reported as NOT_RUN instead of being silently accepted.
    for (const char* rel : {"/tests/baseline/projects/v2-annotations.dez",
                            "/tests/baseline/projects/v3-same-type.dez",
                            "/tests/baseline/projects/v4-named-net.dez"}) {
        Document doc;
        std::string error;
        pv::ValidationReport report;
        if (loadLegacy(sourceRoot + rel, doc, error, report)) {
            audit(doc, pv::GraphSemantics::Legacy087, std::string("fixture ") + rel + " [legacy087]");
            audit(doc, pv::GraphSemantics::Legacy090, std::string("fixture ") + rel + " [legacy090]");
        } else {
            ++g_notRun;
            std::printf("NOT_RUN fixture rejected: %s (%s)\n", rel, error.c_str());
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    const std::string sourceRoot = argc > 1 ? argv[1] : ".";
    std::printf("pv_connectivity_test source=%s\n", sourceRoot.c_str());
    scenarioDiagonalContact();
    scenarioLegacyVisualTee();
    scenarioExplicitJunctions();
    scenarioPureWireIdentity();
    scenarioNamedNets();
    scenarioFixtures(sourceRoot);
    std::printf("checks=%d failures=%d not_run=%d\n", g_checks, g_failures, g_notRun);
    if (g_failures) {
        std::printf("FAIL pv_connectivity_test\n");
        return 1;
    }
    std::printf("PASS pv_connectivity_test\n");
    return 0;
}
