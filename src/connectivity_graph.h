// ProtoVirtuo — shared conductive graph.
//
// The single source of truth for "what is electrically joined" in a document.
// Connectivity::build() consumes this graph instead of running its own spatial
// queries, so the production partition and the graph used by export / assembly
// boundary analysis / diagnostics cannot drift apart.
//
// Header-only on purpose: T10's file lease does not include CMakeLists.txt, so the
// product source list cannot grow here. The established T06 pattern
// (src/document_resources.h) is the same: a header-only domain module that the
// consuming translation unit includes.
//
// Semantics
// ---------
// Three historical rulesets are reproduced exactly, because the migration oracle
// (Document::fromJson / Document::exportLegacyV3) compares the old reader's
// partition with the native one:
//   Native      — current v4 rules: scoped (scope, folded name) nets, explicit
//                 pin/junction bindings, free endpoint proximity, PCB layers.
//   Legacy090   — designElectronics 0.9.0: net labels join, names case-folded,
//                 all names live in one global namespace.
//   Legacy087   — designElectronics 0.8.7: net labels ignored, names matched
//                 verbatim, wire endpoints join within 3 mil regardless of an
//                 explicit pin attachment.
//
// Edge reasons follow the frozen plan vocabulary (specs/GEOMETRY.md §5):
// internal_bus, pin_contact, wire_attachment, free_end_contact,
// endpoint_junction, scoped_named_net. A wire body is itself one conductor node,
// so "wire segment" edges are not emitted between pins; a free wire endpoint that
// meets another endpoint is a free_end_contact edge.
//
// Visual vs conductive
// --------------------
// The canvas paints "connected" when a wire endpoint is near a pin, an endpoint
// or another wire's *segment* (App::wireEndConnected / WireGrid::touches). Only
// the endpoint and pin cases are conductive. In particular an endpoint resting on
// the interior of another wire — the legacy "visual T" — is NOT a connection and
// must never be silently joined. The extractor reports that case as a locatable
// diagnostic with a repair preview (split the host segment at the shared point and
// materialize an explicit junction); it never adds an edge for it.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "doc.h"

namespace pv {

// ---------------------------------------------------------------------------
// Vocabulary
// ---------------------------------------------------------------------------

enum class GraphSemantics { Native, Legacy090, Legacy087 };

enum class ConductiveEdgeReason {
    InternalBus = 0,      // pins joined by the part definition's own bus
    PinContact,           // two pins of different parts within the contact distance
    WireAttachment,       // a wire end explicitly bound to a pin
    FreeEndContact,       // a free wire end touching a pin or another wire end
    EndpointJunction,     // two wire ends bound to the same explicit junction
    ScopedNamedNet,       // same (scope, folded name): netProp symbol and/or pin label
};

inline const char* conductiveEdgeReasonName(ConductiveEdgeReason reason) {
    switch (reason) {
        case ConductiveEdgeReason::InternalBus: return "internal_bus";
        case ConductiveEdgeReason::PinContact: return "pin_contact";
        case ConductiveEdgeReason::WireAttachment: return "wire_attachment";
        case ConductiveEdgeReason::FreeEndContact: return "free_end_contact";
        case ConductiveEdgeReason::EndpointJunction: return "endpoint_junction";
        case ConductiveEdgeReason::ScopedNamedNet: return "scoped_named_net";
    }
    return "unknown";
}

// The default geometric rules. They are constants of the electrical model, not
// tuning knobs: the migration oracle depends on the old reader's exact values.
inline constexpr float kPinContactDistance = 15.f;   // mils, pin <-> anything physical
inline constexpr float kWireEndContactDistance = 3.f; // mils, free end <-> free end
inline constexpr float kJunctionBindEpsilon = .01f;   // mils, loader already enforces this

// Mirrors App::wireJoinTol (canvas.cpp). The extractor cannot include the App
// drawing code, so the value is duplicated here as the shared "what the canvas
// paints as joined" tolerance. T13/UI adoption should replace both with this one.
inline float visualWireJoinTolerance(int view) {
    return view == PCB ? 4.f : view == SCH ? 6.f : 10.f;
}

// ASCII-only case fold used by every conductor name key. This is the exact rule of
// the legacy cleanNetName path: A–Z only, never locale-dependent.
inline std::string foldNetName(const std::string& s) {
    std::string out = s;
    for (char& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return out;
}

// ---------------------------------------------------------------------------
// Small records
// ---------------------------------------------------------------------------

struct GraphNode {
    enum class Kind { Pin, Wire };
    Kind kind = Kind::Pin;
    int part = -1;  // Pin: owner part id
    int pin = -1;   // Pin: pin index
    int wire = -1;  // Wire: wire id
};

// A conductive edge. `view` is 0..NUM_VIEWS-1 for physical edges in one view and
// -1 for a global named-net join (the same name joins across views).
// `touched` marks the endpoints the canvas should paint as physically contacted
// (1 = node a, 2 = node b); it mirrors Connectivity::pinConnectedInView.
struct GraphEdge {
    int a = -1;  // lower node index
    int b = -1;  // higher node index
    int view = -1;
    ConductiveEdgeReason reason = ConductiveEdgeReason::PinContact;
    unsigned touched = 0;
    int namedNet = -1;  // index into namedNetKeys() for ScopedNamedNet
};

// One local named net: the conductor key is (scope, folded name). `spelling` keeps
// the first spelling seen (a netProp symbol is authoritative for display); it is
// not part of the key.
struct NamedNetKey {
    std::string scope;     // empty = global / legacy unscoped
    std::string name;      // ASCII-case-folded conductor name
    std::string spelling;  // first spelling seen, display only
    bool explicitLabel = false;
    bool operator==(const NamedNetKey& o) const { return scope == o.scope && name == o.name; }
};

enum class GraphDiagnosticKind {
    VisualTee,              // endpoint on another wire's interior: painted, not conductive
    VisualEndpointGap,      // endpoint near another endpoint inside the paint tolerance but not conductive
    JunctionUnbound,        // junction sits on/near a wire end that is not bound to it
    JunctionUnderused,      // junction with fewer than two bound wire ends
    JunctionLayerMismatch,  // bound PCB wire layer not declared by the junction (loader rejects this)
};

// A locatable finding. `conductive` records the current electrical behaviour: the
// extractor never changes topology, so a repair must be explicit.
struct GraphDiagnostic {
    GraphDiagnosticKind kind = GraphDiagnosticKind::VisualTee;
    std::string code;      // stable machine code, e.g. "LEGACY_VISUAL_TEE"
    int view = -1;
    int wire = -1;         // primary wire (the end that visually touches)
    int end = -1;          // 0 = first point, 1 = last point
    int hostWire = -1;     // the wire whose segment/end is touched
    int junction = -1;
    Vec2 at;               // contact point
    float distance = 0;    // distance from the wire end to the contact point
    bool conductive = false;
    std::vector<Vec2> repair;  // explicit repair preview (split point / junction position)
    std::string detail;
};

// An explicit junction and the wire ends bound to it. A `tee()` junction is one
// that joins three or more wire ends: new T branches must be created by splitting
// the host segment into two wires that terminate here (contract §Document).
struct JunctionInfo {
    int junction = -1;
    int view = -1;
    Vec2 at;
    unsigned layers = 0;  // PCB bit mask (1 top, 2 bottom); 0 for non-PCB
    bool via = false;
    std::vector<std::pair<int, int>> boundEnds;  // (wire id, end)
    bool layerMismatch = false;
    bool valid() const { return boundEnds.size() >= 2 && !layerMismatch; }
    bool tee() const { return boundEnds.size() >= 3; }
};

// Stable conductor identity. Pure-wire components are the ones the export and
// assembly path must number independently: -1 in the legacy net table does not
// mean "one net". The key is derived from stable object ids, never from node
// indices, union-find roots or net numbering order.
struct ConductorIdentity {
    bool pureWire = false;
    std::string key;  // "wire:<lowest wire id>" or "pin:<part id>:<stable pin id>"
    int component = -1;
    std::vector<int> wireIds;       // sorted, pure-wire components carry all wires
    std::vector<PinRef> pins;       // sorted by (part, pin)
};

struct ConductiveGraphRules {
    float pinContact = kPinContactDistance;
    float wireEndContact = kWireEndContactDistance;
    // Diagnostics only inspect the finished graph; they never change topology.
    // Production builds the partition without them (per-edit cost) and consumers
    // that need locatable T/junction findings pass a rules object with them on.
    bool diagnostics = true;
    bool visualDiagnostics = true;
    // Physical simulation uses breadboard contacts and wires. Labels remain
    // available for display and reference selection, but cannot bridge a gap.
    bool breadboardOnly = false;
};

// ---------------------------------------------------------------------------
// ConductiveGraph
// ---------------------------------------------------------------------------

class ConductiveGraph {
public:
    // Extract the graph for one semantics ruleset. The document is not modified.
    static ConductiveGraph extract(const Document& doc, GraphSemantics semantics,
                                   const ConductiveGraphRules& rules = ConductiveGraphRules()) {
        ConductiveGraph g;
        g.build(doc, semantics, rules);
        return g;
    }

    GraphSemantics semantics() const { return semantics_; }

    int nodeCount() const { return static_cast<int>(nodes_.size()); }
    const std::vector<GraphNode>& nodes() const { return nodes_; }
    const std::vector<GraphEdge>& edges() const { return edges_; }

    // Node lookup, identical to the historical Connectivity node numbering:
    // parts in document order (pins in pin order), then wires in document order.
    int pinBase(int partId) const {
        auto it = partSpans_.find(partId);
        return it == partSpans_.end() ? -1 : it->second.first;
    }
    int pinCount(int partId) const {
        auto it = partSpans_.find(partId);
        return it == partSpans_.end() ? 0 : it->second.second;
    }
    int pinNode(int partId, int pin) const {
        auto it = partSpans_.find(partId);
        if (it == partSpans_.end() || pin < 0 || pin >= it->second.second) return -1;
        return it->second.first + pin;
    }
    int wireNode(int wireId) const {
        auto it = wireNodes_.find(wireId);
        return it == wireNodes_.end() ? -1 : it->second;
    }

    // Union-find results (roots are the lowest node index, like the historical UF).
    const std::vector<int>& globalRoots() const { return globalRoots_; }
    int globalRoot(int node) const {
        return node >= 0 && node < static_cast<int>(globalRoots_.size()) ? globalRoots_[static_cast<size_t>(node)] : -1;
    }
    const std::vector<int>& viewRoots(int view) const { return viewRoots_[view]; }
    int viewRoot(int view, int node) const {
        if (view < 0 || view >= NUM_VIEWS) return -1;
        const auto& roots = viewRoots_[view];
        return node >= 0 && node < static_cast<int>(roots.size()) ? roots[static_cast<size_t>(node)] : -1;
    }
    const std::vector<unsigned char>& touchedMarks(int view) const { return touched_[view]; }
    bool touched(int view, int node) const {
        if (view < 0 || view >= NUM_VIEWS) return false;
        const auto& marks = touched_[view];
        return node >= 0 && node < static_cast<int>(marks.size()) && marks[static_cast<size_t>(node)] != 0;
    }

    // Components (connected conductors), in ascending root order.
    int componentCount() const { return static_cast<int>(identities_.size()); }
    int componentOf(int node) const {
        return node >= 0 && node < static_cast<int>(componentOf_.size()) ? componentOf_[static_cast<size_t>(node)] : -1;
    }
    const std::vector<int>& componentNodes(int component) const {
        static const std::vector<int> none;
        return component >= 0 && component < static_cast<int>(componentNodes_.size())
                   ? componentNodes_[static_cast<size_t>(component)]
                   : none;
    }
    const ConductorIdentity& identity(int component) const {
        static const ConductorIdentity none;
        return component >= 0 && component < static_cast<int>(identities_.size())
                   ? identities_[static_cast<size_t>(component)]
                   : none;
    }
    const std::vector<ConductorIdentity>& identities() const { return identities_; }
    bool componentIsPureWire(int component) const { return identity(component).pureWire; }
    bool sameComponent(int a, int b) const {
        return a >= 0 && b >= 0 && globalRoot(a) == globalRoot(b);
    }

    // Local named nets. Keys are (scope, folded name); the same key can be fed by
    // netProp symbols and by explicit pin labels on the same conductor.
    const std::vector<NamedNetKey>& namedNetKeys() const { return namedNetKeys_; }
    int namedNetComponent(int keyIndex) const {
        return keyIndex >= 0 && keyIndex < static_cast<int>(namedNetComponents_.size())
                   ? namedNetComponents_[static_cast<size_t>(keyIndex)]
                   : -1;
    }
    // Keys that bind this pin (a netProp symbol and an explicit label may both).
    std::vector<int> namedNetKeysOfPin(int partId, int pin) const {
        const int node = pinNode(partId, pin);
        auto it = nodeNamedNets_.find(node);
        return it == nodeNamedNets_.end() ? std::vector<int>() : it->second;
    }

    const std::vector<GraphDiagnostic>& diagnostics() const { return diagnostics_; }
    const std::vector<JunctionInfo>& junctions() const { return junctions_; }

    // Pure-wire components in ascending identity order (stable, independent of net ids).
    std::vector<int> pureWireComponents() const {
        std::vector<int> out;
        for (int i = 0; i < componentCount(); ++i)
            if (identities_[static_cast<size_t>(i)].pureWire) out.push_back(i);
        return out;
    }

private:
    typedef std::pair<std::string, std::string> NamedKey;

    struct Dsu {
        std::vector<int> parent;
        explicit Dsu(int n = 0) : parent(static_cast<size_t>(std::max(0, n))) {
            for (int i = 0; i < n; ++i) parent[static_cast<size_t>(i)] = i;
        }
        int find(int x) {
            while (parent[static_cast<size_t>(x)] != x) {
                parent[static_cast<size_t>(x)] = parent[static_cast<size_t>(parent[static_cast<size_t>(x)])];
                x = parent[static_cast<size_t>(x)];
            }
            return x;
        }
        // Same union rule as the historical Connectivity::build: the smaller index
        // becomes the root, so roots are canonical and independent of edge order.
        void unite(int a, int b) {
            a = find(a);
            b = find(b);
            if (a == b) return;
            parent[static_cast<size_t>(std::max(a, b))] = std::min(a, b);
        }
    };

    struct SpatialHash {
        float cell = 100;
        std::unordered_map<uint64_t, std::vector<std::pair<Vec2, int>>> cells;
        static uint64_t key(int x, int y) { return (uint64_t(uint32_t(x)) << 32) | uint32_t(y); }
        void add(Vec2 p, int id) { cells[key(cellOf(p.x), cellOf(p.y))].push_back({p, id}); }
        template <class F>
        void query(Vec2 p, float r, F f) const {
            const int x0 = cellOf(p.x - r), x1 = cellOf(p.x + r);
            const int y0 = cellOf(p.y - r), y1 = cellOf(p.y + r);
            for (int x = x0; x <= x1; ++x)
                for (int y = y0; y <= y1; ++y) {
                    auto it = cells.find(key(x, y));
                    if (it == cells.end()) continue;
                    for (const auto& entry : it->second)
                        if (dist(entry.first, p) <= r) f(entry.second);
                }
        }
        int cellOf(float v) const { return static_cast<int>(std::floor(v / cell)); }
    };

    // Uniform grid over wire segments, used only by the visual-connection
    // diagnostics. Cells are indexed by the segment bounding box.
    struct SegmentGrid {
        struct Segment {
            Vec2 a, b;
            int wire = -1;
        };
        float cell = 200;
        std::vector<Segment> segments;
        std::unordered_map<uint64_t, std::vector<int>> cells;
        static uint64_t key(int x, int y) { return (uint64_t(uint32_t(x)) << 32) | uint32_t(y); }
        int cellOf(float v) const { return static_cast<int>(std::floor(v / cell)); }
        void add(Vec2 a, Vec2 b, int wire) {
            const int index = static_cast<int>(segments.size());
            segments.push_back({a, b, wire});
            const int x0 = cellOf(std::min(a.x, b.x)), x1 = cellOf(std::max(a.x, b.x));
            const int y0 = cellOf(std::min(a.y, b.y)), y1 = cellOf(std::max(a.y, b.y));
            for (int x = x0; x <= x1; ++x)
                for (int y = y0; y <= y1; ++y) cells[key(x, y)].push_back(index);
        }
        template <class F>
        void query(Vec2 p, float r, F f) const {
            const int x0 = cellOf(p.x - r), x1 = cellOf(p.x + r);
            const int y0 = cellOf(p.y - r), y1 = cellOf(p.y + r);
            std::vector<int> hit;
            for (int x = x0; x <= x1; ++x)
                for (int y = y0; y <= y1; ++y) {
                    auto it = cells.find(key(x, y));
                    if (it == cells.end()) continue;
                    for (int index : it->second) hit.push_back(index);
                }
            std::sort(hit.begin(), hit.end());
            hit.erase(std::unique(hit.begin(), hit.end()), hit.end());
            for (int index : hit) f(index);
        }
    };

    // ---- extraction -------------------------------------------------------

    void build(const Document& doc, GraphSemantics semantics, const ConductiveGraphRules& rules) {
        semantics_ = semantics;
        rules_ = rules;
        const bool native = semantics == GraphSemantics::Native;
        const bool legacy087 = semantics == GraphSemantics::Legacy087;

        // 1. Node numbering: exactly the historical order, so every stored root and
        // every net id stays valid for the existing callers.
        int n = 0;
        for (const auto& part : doc.parts) {
            const int count = part.def ? static_cast<int>(part.def->pins.size()) : 0;
            partSpans_.emplace(part.id, std::make_pair(n, count));
            for (int i = 0; i < count; ++i) {
                GraphNode node;
                node.kind = GraphNode::Kind::Pin;
                node.part = part.id;
                node.pin = i;
                nodes_.push_back(node);
            }
            n += count;
        }
        for (const auto& wire : doc.wires) {
            wireNodes_[wire.id] = n;
            GraphNode node;
            node.kind = GraphNode::Kind::Wire;
            node.wire = wire.id;
            nodes_.push_back(node);
            ++n;
        }
        globalDsu_ = Dsu(n);
        for (int v = 0; v < NUM_VIEWS; ++v) viewDsu_[v] = Dsu(n);
        for (int v = 0; v < NUM_VIEWS; ++v) touched_[v].assign(static_cast<size_t>(n), 0);

        // 2. Native PCB pin layers: a surface-mount pad is only on its component
        // side; through-hole pins are on both layers (bit 0 top, bit 1 bottom).
        std::vector<unsigned> pinLayers(static_cast<size_t>(n), 3u);
        if (native) {
            for (const auto& part : doc.parts) {
                if (!part.inView(PCB)) continue;
                const int base = pinBase(part.id);
                for (size_t i = 0; i < part.def->pins.size(); ++i)
                    if (part.def->pins[i].smd()) pinLayers[static_cast<size_t>(base) + i] = part.place[PCB].flip ? 2u : 1u;
            }
        }
        auto haveCommonLayer = [&](int view, int node, unsigned mask) {
            return !native || view != PCB || (pinLayers[static_cast<size_t>(node)] & mask) != 0;
        };

        // 3. Per-view physical edges.
        for (int v = 0; v < NUM_VIEWS; ++v) {
            if (rules_.breadboardOnly && v != BB) continue;
            // 3a. Declared internal buses.
            SpatialHash pinGrid;
            pinGrid.cell = 100;
            for (const auto& part : doc.parts) {
                if (!part.inView(v)) continue;
                const int base = pinBase(part.id);
                const int count = pinCount(part.id);
                for (const auto& bus : part.def->buses) {
                    if (bus.size() < 2) continue;
                    const int first = bus[0];
                    if (first < 0 || first >= count) continue;
                    for (size_t i = 1; i < bus.size(); ++i) {
                        const int other = bus[i];
                        if (other < 0 || other >= count) continue;
                        addEdge(base + first, base + other, ConductiveEdgeReason::InternalBus, v, 0);
                    }
                }
                for (int i = 0; i < count; ++i)
                    if (!native || !part.raisedSocket(v, i)) pinGrid.add(part.pinPos(i, v), base + i);
            }
            // 3b. Pins of different parts physically touching (headers, breadboards).
            for (const auto& part : doc.parts) {
                if (!part.inView(v)) continue;
                const int base = pinBase(part.id);
                const int count = pinCount(part.id);
                for (int i = 0; i < count; ++i) {
                    if (native && part.raisedSocket(v, i)) continue;
                    const int me = base + i;
                    const Vec2 p = part.pinPos(i, v);
                    pinGrid.query(p, rules_.pinContact, [&](int other) {
                        if (other >= base && other < base + count) return;
                        // Front-panel jacks sit above the board. A probe may clip
                        // to one, but a coincident board hole isn't a patch cord.
                        if (native && v == BB) {
                            const auto* peer = doc.part(nodes_[other].part);
                            if ((part.benchInstrument() && peer->type != "test_probe") ||
                                (peer->benchInstrument() && part.type != "test_probe")) return;
                        }
                        if (!haveCommonLayer(v, other, pinLayers[static_cast<size_t>(me)])) return;
                        addEdge(me, other, ConductiveEdgeReason::PinContact, v, 3u);
                    });
                }
            }
            // 3c. Named nets inside the view: symbols and explicit labels share one map.
            std::map<std::pair<std::string, std::string>, int> namedInView;
            for (const auto& part : doc.parts) {
                if (!part.inView(v) || part.def->netProp.empty() || part.def->pins.empty()) continue;
                const std::string spelling = part.prop(part.def->netProp);
                const auto key = namedKey(part.netScope, spelling);
                const int node = pinBase(part.id);
                addNamedEdge(namedInView, key, node, v, spelling, false);
            }
            if (!legacy087) {
                for (const auto& label : doc.netLabels) {
                    const int node = labelNode(doc, label);
                    if (node < 0) continue;
                    const PartInst* part = doc.part(label.part);
                    if (!part->inView(v)) continue;
                    const auto key = namedKey(label.scope, label.name);
                    addNamedEdge(namedInView, key, node, v, label.name, true);
                }
            }
            // 3d. Wires. The two passes are intentional: every free end must be in
            // the grid before endpoint proximity is evaluated.
            SpatialHash ends[2];
            ends[0].cell = ends[1].cell = 100;
            std::map<int, int> junctionWire;
            for (const auto& wire : doc.wires) {
                if (wire.view != v || wire.pts.size() < 2) continue;
                const int wn = wireNode(wire.id);
                const int layer = native && v == PCB && wire.layer == BOTTOM ? 1 : 0;
                for (int e = 0; e < 2; ++e) {
                    const Vec2 pt = e == 0 ? wire.pts.front() : wire.pts.back();
                    if (!native || wire.ends[e].free()) ends[layer].add(pt, wn);
                    if (native && wire.ends[e].junction) {
                        auto joined = junctionWire.emplace(wire.ends[e].junction, wn);
                        if (!joined.second)
                            addEdge(wn, joined.first->second, ConductiveEdgeReason::EndpointJunction, v, 0);
                    } else if (wire.ends[e].attached()) {
                        const int pn = pinNode(wire.ends[e].part, wire.ends[e].pin);
                        if (pn >= 0 && haveCommonLayer(v, pn, 1u << layer)) {
                            // touched bit 2 = the pin node; the wire body itself is not "touched".
                            addEdge(wn, pn, ConductiveEdgeReason::WireAttachment, v, 2u);
                        }
                    } else {
                        pinGrid.query(pt, rules_.pinContact, [&](int pn) {
                            if (!haveCommonLayer(v, pn, 1u << layer)) return;
                            addEdge(wn, pn, ConductiveEdgeReason::FreeEndContact, v, 2u);
                        });
                    }
                }
            }
            for (const auto& wire : doc.wires) {
                if (wire.view != v || wire.pts.size() < 2) continue;
                const int wn = wireNode(wire.id);
                const int layer = native && v == PCB && wire.layer == BOTTOM ? 1 : 0;
                for (int e = 0; e < 2; ++e) {
                    if (native && !wire.ends[e].free()) continue;
                    const Vec2 pt = e == 0 ? wire.pts.front() : wire.pts.back();
                    ends[layer].query(pt, rules_.wireEndContact, [&](int other) {
                        addEdge(wn, other, ConductiveEdgeReason::FreeEndContact, v, 0);
                    });
                }
            }
        }

        // 4. Global named-net joins: a name joins conductors across every view.
        std::map<std::pair<std::string, std::string>, int> namedGlobal;
        for (const auto& part : doc.parts) {
            if (!part.def || part.def->netProp.empty() || part.def->pins.empty()) continue;
            const std::string spelling = part.prop(part.def->netProp);
            const auto key = namedKey(part.netScope, spelling);
            addNamedEdge(namedGlobal, key, pinBase(part.id), -1, spelling, false);
        }
        if (!legacy087) {
            for (const auto& label : doc.netLabels) {
                const int node = labelNode(doc, label);
                if (node < 0) continue;
                const auto key = namedKey(label.scope, label.name);
                addNamedEdge(namedGlobal, key, node, -1, label.name, true);
            }
        }

        // 5. Canonical roots, components and stable identities.
        globalRoots_.resize(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) globalRoots_[static_cast<size_t>(i)] = globalDsu_.find(i);
        for (int v = 0; v < NUM_VIEWS; ++v) {
            viewRoots_[v].resize(static_cast<size_t>(n));
            for (int i = 0; i < n; ++i) viewRoots_[v][static_cast<size_t>(i)] = viewDsu_[v].find(i);
        }
        buildComponents(doc);
        namedNetComponents_.assign(namedNetKeys_.size(), -1);
        for (size_t i = 0; i < namedNetKeys_.size(); ++i) {
            auto it = namedKeyNodes_.find(i);
            if (it != namedKeyNodes_.end() && it->second >= 0) namedNetComponents_[i] = componentOf(it->second);
        }
        if (rules_.diagnostics) buildDiagnostics(doc);
    }

    NamedKey namedKey(const NetScope& scope, const std::string& name) const {
        if (semantics_ == GraphSemantics::Native) return {scope.localId, foldNetName(name)};
        if (semantics_ == GraphSemantics::Legacy087) return {std::string(), name};
        return {std::string(), foldNetName(name)};
    }

    // Resolve a stored label to its node; invalid/empty labels are skipped exactly
    // like Connectivity::build does (the decoder already reports them).
    int labelNode(const Document& doc, const NetLabel& label) const {
        const PartInst* part = doc.part(label.part);
        if (!part || !part->def || label.pin < 0 || label.pin >= static_cast<int>(part->def->pins.size()) ||
            label.name.empty())
            return -1;
        return pinBase(label.part) + label.pin;
    }

    int namedKeyIndex(const NamedKey& key, const std::string& spelling, bool explicitLabel) {
        auto found = namedKeyIndex_.find(key);
        int index;
        if (found == namedKeyIndex_.end()) {
            index = static_cast<int>(namedNetKeys_.size());
            namedKeyIndex_.emplace(key, index);
            NamedNetKey record;
            record.scope = key.first;
            record.name = key.second;
            record.spelling = spelling;
            record.explicitLabel = explicitLabel;
            namedNetKeys_.push_back(record);
        } else {
            index = found->second;
            if (explicitLabel) namedNetKeys_[static_cast<size_t>(index)].explicitLabel = true;
        }
        return index;
    }

    // Join one pin into its named-net class. The first occurrence in the map is the
    // representative for that view; every further occurrence gets an edge from it,
    // exactly like the historical build loop.
    void addNamedEdge(std::map<NamedKey, int>& representatives, const NamedKey& key, int node, int view,
                      const std::string& spelling, bool explicitLabel) {
        if (rules_.breadboardOnly) return;
        const int keyIndex = namedKeyIndex(key, spelling, explicitLabel);
        auto keyNode = namedKeyNodes_.find(static_cast<size_t>(keyIndex));
        if (keyNode == namedKeyNodes_.end() || node < keyNode->second)
            namedKeyNodes_[static_cast<size_t>(keyIndex)] = node;
        auto inserted = representatives.emplace(key, node);
        if (inserted.second) {
            addNodeNamedKey(node, keyIndex);
            return;
        }
        const int representative = inserted.first->second;
        if (representative != node) {
            addNodeNamedKey(representative, keyIndex);
            addNodeNamedKey(node, keyIndex);
            addEdge(representative, node, ConductiveEdgeReason::ScopedNamedNet, view, 0, keyIndex);
        }
    }

    void addNodeNamedKey(int node, int keyIndex) {
        auto& keys = nodeNamedNets_[node];
        if (std::find(keys.begin(), keys.end(), keyIndex) == keys.end()) keys.push_back(keyIndex);
    }

    // Canonical edge insertion: dedupe by (a, b, reason, view) and OR the touched
    // marks, then union the nodes in the matching DSU(s).
    void addEdge(int a, int b, ConductiveEdgeReason reason, int view, unsigned touched, int namedNet = -1) {
        const int n = static_cast<int>(nodes_.size());
        if (a < 0 || b < 0 || a >= n || b >= n || a == b) return;
        unsigned marks = touched;
        if (a > b) {
            std::swap(a, b);
            marks = ((marks & 1u) ? 2u : 0u) | ((marks & 2u) ? 1u : 0u);
        }
        const EdgeKey key{a, b, view, static_cast<int>(reason)};
        auto found = edgeIndex_.find(key);
        if (found != edgeIndex_.end()) {
            edges_[static_cast<size_t>(found->second)].touched |= marks;
            if (namedNet >= 0) edges_[static_cast<size_t>(found->second)].namedNet = namedNet;
        } else {
            GraphEdge edge;
            edge.a = a;
            edge.b = b;
            edge.view = view;
            edge.reason = reason;
            edge.touched = marks;
            edge.namedNet = namedNet;
            edgeIndex_.emplace(key, static_cast<int>(edges_.size()));
            edges_.push_back(edge);
        }
        if (view >= 0) {
            viewDsu_[view].unite(a, b);
            touched_[view][static_cast<size_t>(a)] = touched_[view][static_cast<size_t>(a)] || (marks & 1u);
            touched_[view][static_cast<size_t>(b)] = touched_[view][static_cast<size_t>(b)] || (marks & 2u);
        }
        globalDsu_.unite(a, b);
    }

    void buildComponents(const Document& doc) {
        const int n = nodeCount();
        std::map<int, int> rootToComponent;
        componentOf_.assign(static_cast<size_t>(n), -1);
        for (int i = 0; i < n; ++i) {
            const int root = globalRoots_[static_cast<size_t>(i)];
            auto found = rootToComponent.find(root);
            int component;
            if (found == rootToComponent.end()) {
                component = static_cast<int>(componentNodes_.size());
                rootToComponent.emplace(root, component);
                componentNodes_.emplace_back();
                identities_.emplace_back();
            } else {
                component = found->second;
            }
            componentOf_[static_cast<size_t>(i)] = component;
            componentNodes_[static_cast<size_t>(component)].push_back(i);
        }
        // Fill the stable identity of every component from stable object ids.
        for (int c = 0; c < static_cast<int>(componentNodes_.size()); ++c) {
            ConductorIdentity identity;
            identity.component = c;
            for (int node : componentNodes_[static_cast<size_t>(c)]) {
                const GraphNode& rec = nodes_[static_cast<size_t>(node)];
                if (rec.kind == GraphNode::Kind::Pin) identity.pins.push_back(PinRef{rec.part, rec.pin});
                else identity.wireIds.push_back(rec.wire);
            }
            std::sort(identity.pins.begin(), identity.pins.end());
            std::sort(identity.wireIds.begin(), identity.wireIds.end());
            identity.pureWire = identity.pins.empty();
            if (identity.pureWire) {
                identity.key = "wire:" +
                               std::to_string(identity.wireIds.empty() ? -1 : identity.wireIds.front());
            } else {
                const PinRef& pin = identity.pins.front();
                const PartInst* part = doc.part(pin.part);
                std::string pinId = std::to_string(pin.pin);
                if (part && part->def && pin.pin >= 0 && pin.pin < static_cast<int>(part->def->pins.size()) &&
                    !part->def->pins[static_cast<size_t>(pin.pin)].id.empty())
                    pinId = part->def->pins[static_cast<size_t>(pin.pin)].id;
                identity.key = "pin:" + std::to_string(pin.part) + ":" + pinId;
            }
            identities_[static_cast<size_t>(c)] = std::move(identity);
        }
    }

    // ---- diagnostics ------------------------------------------------------

    void buildDiagnostics(const Document& doc) {
        const bool native = semantics_ == GraphSemantics::Native;
        if (rules_.visualDiagnostics) {
            for (int v = 0; v < NUM_VIEWS; ++v) {
                SegmentGrid grid;
                grid.cell = std::max(200.f, visualWireJoinTolerance(v) * 8.f);
                for (const auto& wire : doc.wires) {
                    if (wire.view != v || wire.pts.size() < 2) continue;
                    for (size_t k = 0; k + 1 < wire.pts.size(); ++k) grid.add(wire.pts[k], wire.pts[k + 1], wire.id);
                }
                if (grid.segments.empty()) continue;
                const float paintTolerance = visualWireJoinTolerance(v);
                for (const auto& wire : doc.wires) {
                    if (wire.view != v || wire.pts.size() < 2) continue;
                    const int wn = wireNode(wire.id);
                    for (int e = 0; e < 2; ++e) {
                        const Vec2 p = e == 0 ? wire.pts.front() : wire.pts.back();
                        int bestHost = -1;
                        float bestDistance = 0;
                        Vec2 bestAt;
                        bool bestInterior = false;
                        grid.query(p, paintTolerance, [&](int segmentIndex) {
                            const auto& segment = grid.segments[static_cast<size_t>(segmentIndex)];
                            if (segment.wire == wire.id) return;
                            const float d = distPointSeg(p, segment.a, segment.b);
                            if (d > paintTolerance) return;
                            const Vec2 at = closestOnSeg(p, segment.a, segment.b);
                            const bool interior =
                                dist(at, segment.a) > kJunctionBindEpsilon && dist(at, segment.b) > kJunctionBindEpsilon;
                            const bool better = bestHost < 0 || (interior && !bestInterior) ||
                                                (interior == bestInterior && d < bestDistance);
                            if (!better) return;
                            bestHost = segment.wire;
                            bestDistance = d;
                            bestAt = at;
                            bestInterior = interior;
                        });
                        if (bestHost < 0) continue;
                        if (sameComponent(wn, wireNode(bestHost))) continue;  // already conductive, no topology change
                        GraphDiagnostic diagnostic;
                        diagnostic.view = v;
                        diagnostic.wire = wire.id;
                        diagnostic.end = e;
                        diagnostic.hostWire = bestHost;
                        diagnostic.at = bestAt;
                        diagnostic.distance = bestDistance;
                        diagnostic.conductive = false;
                        if (bestInterior) {
                            diagnostic.kind = GraphDiagnosticKind::VisualTee;
                            diagnostic.code = native ? "NATIVE_VISUAL_TEE" : "LEGACY_VISUAL_TEE";
                            diagnostic.detail = "wire end rests on another wire's interior; no explicit junction, "
                                                "so the conductors are not joined";
                            // Repair preview: split the host segment at this point, add an
                            // explicit junction, and terminate both wires there.
                            diagnostic.repair.push_back(bestAt);
                        } else {
                            diagnostic.kind = GraphDiagnosticKind::VisualEndpointGap;
                            diagnostic.code = native ? "NATIVE_VISUAL_ENDPOINT_GAP" : "LEGACY_VISUAL_ENDPOINT_GAP";
                            diagnostic.detail = "wire ends are painted as joined but are farther apart than the "
                                                "conductive endpoint distance";
                            diagnostic.repair.push_back(bestAt);
                        }
                        diagnostics_.push_back(std::move(diagnostic));
                    }
                }
            }
        }
        if (native) buildJunctionDiagnostics(doc);
    }

    void buildJunctionDiagnostics(const Document& doc) {
        for (const auto& junction : doc.junctions) {
            JunctionInfo info;
            info.junction = junction.id;
            info.view = junction.view;
            info.at = junction.at;
            info.layers = junction.layers;
            info.via = junction.view == PCB && junction.layers == 3u;
            for (const auto& wire : doc.wires) {
                if (wire.view != junction.view || wire.pts.size() < 2) continue;
                for (int e = 0; e < 2; ++e) {
                    if (wire.ends[e].junction == junction.id) {
                        info.boundEnds.push_back({wire.id, e});
                        if (junction.view == PCB && (junction.layers & (1u << wire.layer)) == 0) {
                            info.layerMismatch = true;
                            GraphDiagnostic diagnostic;
                            diagnostic.kind = GraphDiagnosticKind::JunctionLayerMismatch;
                            diagnostic.code = "JUNCTION_LAYER_MISMATCH";
                            diagnostic.view = junction.view;
                            diagnostic.wire = wire.id;
                            diagnostic.end = e;
                            diagnostic.junction = junction.id;
                            diagnostic.at = junction.at;
                            diagnostic.conductive = true;  // the in-memory graph still joins it
                            diagnostic.detail = "bound wire layer is not declared by the junction; the file "
                                                "loader rejects this binding";
                            diagnostics_.push_back(std::move(diagnostic));
                        }
                        continue;
                    }
                    // A wire end sitting on the junction without an explicit binding is
                    // the "visual junction" case: the canvas shows a dot but the model
                    // does not join it. New T branches must bind or split first.
                    const Vec2 p = e == 0 ? wire.pts.front() : wire.pts.back();
                    if (dist(p, junction.at) > kJunctionBindEpsilon) continue;
                    GraphDiagnostic diagnostic;
                    diagnostic.kind = GraphDiagnosticKind::JunctionUnbound;
                    diagnostic.code = "JUNCTION_UNBOUND";
                    diagnostic.view = junction.view;
                    diagnostic.wire = wire.id;
                    diagnostic.end = e;
                    diagnostic.junction = junction.id;
                    diagnostic.at = junction.at;
                    diagnostic.distance = dist(p, junction.at);
                    diagnostic.conductive = false;
                    diagnostic.detail = "wire end sits on an explicit junction but is not bound to it";
                    diagnostic.repair.push_back(junction.at);
                    diagnostics_.push_back(std::move(diagnostic));
                }
            }
            if (info.boundEnds.size() < 2) {
                GraphDiagnostic diagnostic;
                diagnostic.kind = GraphDiagnosticKind::JunctionUnderused;
                diagnostic.code = "JUNCTION_UNDERUSED";
                diagnostic.view = junction.view;
                diagnostic.junction = junction.id;
                diagnostic.at = junction.at;
                diagnostic.conductive = false;
                diagnostic.detail = "junction has fewer than two bound wire ends";
                diagnostics_.push_back(std::move(diagnostic));
            }
            junctions_.push_back(std::move(info));
        }
    }

    // ---- data -------------------------------------------------------------

    struct EdgeKey {
        int a, b, view, reason;
        bool operator<(const EdgeKey& o) const {
            return std::tie(a, b, view, reason) < std::tie(o.a, o.b, o.view, o.reason);
        }
    };

    GraphSemantics semantics_ = GraphSemantics::Native;
    ConductiveGraphRules rules_;
    std::vector<GraphNode> nodes_;
    std::unordered_map<int, std::pair<int, int>> partSpans_;  // part id -> (node base, pin count)
    std::unordered_map<int, int> wireNodes_;                 // wire id -> node
    std::vector<GraphEdge> edges_;
    std::map<EdgeKey, int> edgeIndex_;
    Dsu globalDsu_;
    Dsu viewDsu_[NUM_VIEWS];
    std::vector<int> globalRoots_;
    std::vector<int> viewRoots_[NUM_VIEWS];
    std::vector<unsigned char> touched_[NUM_VIEWS];
    std::vector<int> componentOf_;
    std::vector<std::vector<int>> componentNodes_;
    std::vector<ConductorIdentity> identities_;
    std::vector<NamedNetKey> namedNetKeys_;
    std::map<NamedKey, int> namedKeyIndex_;
    std::unordered_map<int, std::vector<int>> nodeNamedNets_;  // node -> named key indices
    std::map<size_t, int> namedKeyNodes_;                      // key index -> lowest node bound to it
    std::vector<int> namedNetComponents_;                      // key index -> component
    std::vector<GraphDiagnostic> diagnostics_;
    std::vector<JunctionInfo> junctions_;
};

// Convenience free function; mirrors Connectivity::build's entry point.
inline ConductiveGraph extractConductiveGraph(const Document& doc, GraphSemantics semantics,
                                              const ConductiveGraphRules& rules = ConductiveGraphRules()) {
    return ConductiveGraph::extract(doc, semantics, rules);
}

}  // namespace pv
