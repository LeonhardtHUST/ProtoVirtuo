// ProtoVirtuo — assembly capture (T12, checkpoint A).
//
// See resources/assembly_bundle.h for the contract. This translation unit owns:
//   * the closure over the shared T10 ConductiveGraph,
//   * the required/physical support preview,
//   * the boundary ports (pin / wire-end) and named-net boundaries,
//   * the candidate assembly bundle payload and its exact closure rows,
//   * source-vs-candidate conductor partition verification,
//   * the deterministic capture manifest + digest,
//   * the assembly bundle domain validator.
//
// Everything is computed in local state and published only after the resource
// validator accepted the candidate, so a rejected capture cannot leak a partial
// bundle.
#include "resources/assembly_bundle.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "connectivity_graph.h"
#include "history.h"
#include "image.h"
#include "resources/template_model.h"

namespace pv {
namespace {

constexpr int kMaxClosureIterations = 64;

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

struct Closure {
    std::set<int> parts;
    std::set<int> wires;
    std::set<int> junctions;
    std::set<int> notes;
    std::set<int> annotations;
};

const Wire* findWire(const Document& document, int id) {
    for (const Wire& wire : document.wires)
        if (wire.id == id) return &wire;
    return nullptr;
}

const Note* findNote(const Document& document, int id) {
    for (const Note& note : document.notes)
        if (note.id == id) return &note;
    return nullptr;
}

const Anno* findAnno(const Document& document, int id) {
    for (const Anno& anno : document.annos)
        if (anno.id == id) return &anno;
    return nullptr;
}

const Junction* findJunction(const Document& document, int id) {
    for (const Junction& junction : document.junctions)
        if (junction.id == id) return &junction;
    return nullptr;
}

std::vector<unsigned char> includedNodes(const ConductiveGraph& graph, const Closure& closure) {
    std::vector<unsigned char> included(static_cast<std::size_t>(graph.nodeCount()), 0);
    for (int i = 0; i < graph.nodeCount(); ++i) {
        const GraphNode& node = graph.nodes()[static_cast<std::size_t>(i)];
        included[static_cast<std::size_t>(i)] =
            node.kind == GraphNode::Kind::Pin ? closure.parts.count(node.part) != 0
                                              : closure.wires.count(node.wire) != 0;
    }
    return included;
}

std::string pinIdOf(const PartInst& part, int pin) {
    if (part.def && pin >= 0 && pin < static_cast<int>(part.def->pins.size())) {
        const std::string& id = part.def->pins[static_cast<std::size_t>(pin)].id;
        if (!id.empty()) return id;
    }
    return std::to_string(pin);
}

std::string partName(const PartInst& part) {
    return part.label.empty() ? "P" + std::to_string(part.id) : part.label;
}

std::string pinRef(const PartInst& part, int pin) { return partName(part) + "/" + pinIdOf(part, pin); }

std::string wireRef(int wireId, int end) {
    return "wire#" + std::to_string(wireId) + "/end" + std::to_string(end);
}

Json pointJson(Vec2 p) {
    Json out = Json::array();
    out.push(static_cast<double>(p.x));
    out.push(static_cast<double>(p.y));
    return out;
}

std::string sanitizeLocalId(std::string base) {
    std::string out;
    for (char c : base) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
            out.push_back(c);
        } else if (!out.empty() && out.back() != '_') {
            out.push_back('_');
        }
    }
    while (!out.empty() && (out.back() == '_' || out.back() == '-')) out.pop_back();
    if (out.empty()) out = "obj";
    if (!(out.front() >= 'a' && out.front() <= 'z')) out.insert(out.begin(), 'p');
    if (out.size() > 96) {
        out.resize(96);
        while (!out.empty() && out.back() == '_') out.pop_back();
    }
    return out;
}

class LocalIds {
public:
    std::string allocate(const std::string& base) {
        const std::string clean = sanitizeLocalId(base);
        std::string candidate = clean;
        int suffix = 2;
        while (!used_.insert(candidate).second) candidate = clean + "_" + std::to_string(suffix++);
        return candidate;
    }

private:
    std::set<std::string> used_;
};

Json scopeJson(const NetScope& scope) {
    Json out = Json::object();
    out.set("kind", scope.global() ? "global" : "local");
    if (!scope.global()) out.set("id", scope.localId);
    return out;
}

Json stringProps(const Props& props) {
    Json out = Json::object();
    for (const auto& item : props) out.set(item.first, item.second);
    return out;
}

std::vector<std::string> sortedUnique(std::vector<std::string> values) {
    std::sort(values.begin(), values.end());
    values.erase(std::unique(values.begin(), values.end()), values.end());
    return values;
}

std::string jsonString(const Json& value, const char* key) { return value[key].str(); }

bool lowerHex(const std::string& value, std::size_t length) {
    if (value.size() != length) return false;
    for (char c : value)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}

// ---------------------------------------------------------------------------
// Closure
// ---------------------------------------------------------------------------

// Adds every wire conductively joined to an included pin or wire, plus every
// junction those wires bind, plus every wire bound to an included junction. The
// T10 graph already encodes the exact rules (attachment, free-end distance,
// layer, junction bindings), so no geometry is recomputed here. Unselected
// ordinary parts are never traversed; their internal buses are handled by the
// support preview.
bool growWireClosure(const Document& document, const ConductiveGraph& graph, Closure& closure,
                     ResourceIssues& issues) {
    bool changed = false;
    for (const Wire& wire : document.wires) {
        if (!closure.wires.count(wire.id)) continue;
        for (int end = 0; end < 2; ++end) {
            const int junctionId = wire.ends[end].junction;
            if (!junctionId) continue;
            if (!findJunction(document, junctionId)) {
                issues.add("ASSEMBLY_JUNCTION_UNRESOLVED", "/wires",
                           "wire " + std::to_string(wire.id) + " binds a junction that does not exist");
                return false;
            }
            changed |= closure.junctions.insert(junctionId).second;
        }
    }

    std::vector<unsigned char> included = includedNodes(graph, closure);
    for (const GraphEdge& edge : graph.edges()) {
        if (edge.reason != ConductiveEdgeReason::WireAttachment &&
            edge.reason != ConductiveEdgeReason::FreeEndContact &&
            edge.reason != ConductiveEdgeReason::EndpointJunction)
            continue;
        auto includeWireNode = [&](int nodeIndex) {
            const GraphNode& node = graph.nodes()[static_cast<std::size_t>(nodeIndex)];
            if (node.kind != GraphNode::Kind::Wire || closure.wires.count(node.wire)) return;
            closure.wires.insert(node.wire);
            included[static_cast<std::size_t>(nodeIndex)] = 1;
            changed = true;
        };
        if (included[static_cast<std::size_t>(edge.b)]) includeWireNode(edge.a);
        if (included[static_cast<std::size_t>(edge.a)]) includeWireNode(edge.b);
    }
    for (const Wire& wire : document.wires) {
        if (closure.wires.count(wire.id)) continue;
        for (int end = 0; end < 2; ++end) {
            if (wire.ends[end].junction && closure.junctions.count(wire.ends[end].junction)) {
                closure.wires.insert(wire.id);
                changed = true;
            }
        }
    }
    return changed;
}

// ---------------------------------------------------------------------------
// Support preview
// ---------------------------------------------------------------------------

struct SupportCandidate {
    int partId = 0;
    bool required = false;
    std::string reason;
    std::vector<std::string> contacts;
};

// A boundary port before local IDs exist.
struct BoundaryPort {
    bool wireEnd = false;
    int wireId = 0;
    int end = 0;
    int partId = 0;
    int pin = 0;
    std::string name;
    std::string anchor;
    std::string external;
};

// A part the capture did not include but that the included conductors touch.
// `required` means the part's own pins join at least two otherwise separate
// included conductors, so dropping it would silently split the selection.
std::map<int, SupportCandidate> detectSupports(const Document& document, const ConductiveGraph& graph,
                                               const Closure& closure) {
    std::map<int, SupportCandidate> candidates;
    const std::vector<unsigned char> included = includedNodes(graph, closure);
    const int nodeCount = graph.nodeCount();

    // Union only the *included* nodes: a path through an external part must not
    // look like an existing internal connection.
    std::vector<int> parent(static_cast<std::size_t>(nodeCount));
    for (int i = 0; i < nodeCount; ++i) parent[static_cast<std::size_t>(i)] = i;
    auto find = [&](int x) {
        while (parent[static_cast<std::size_t>(x)] != x) {
            parent[static_cast<std::size_t>(x)] =
                parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(x)])];
            x = parent[static_cast<std::size_t>(x)];
        }
        return x;
    };
    for (const GraphEdge& edge : graph.edges()) {
        if (!included[static_cast<std::size_t>(edge.a)] || !included[static_cast<std::size_t>(edge.b)]) continue;
        const int a = find(edge.a), b = find(edge.b);
        if (a != b) parent[static_cast<std::size_t>(std::max(a, b))] = std::min(a, b);
    }

    // (unselected part) -> (its pin) -> distinct included conductors it touches.
    std::map<int, std::map<int, std::set<int>>> adjacency;
    std::map<int, std::vector<std::string>> contacts;
    auto consider = [&](int uNode, int otherNode) {
        if (!included[static_cast<std::size_t>(otherNode)]) return;
        const GraphNode& u = graph.nodes()[static_cast<std::size_t>(uNode)];
        const GraphNode& other = graph.nodes()[static_cast<std::size_t>(otherNode)];
        if (u.kind != GraphNode::Kind::Pin) return;
        if (closure.parts.count(u.part)) return;
        if (!document.part(u.part)) return;
        adjacency[u.part][u.pin].insert(find(otherNode));
        if (other.kind == GraphNode::Kind::Pin) {
            if (const PartInst* owner = document.part(other.part)) contacts[u.part].push_back(pinRef(*owner, other.pin));
        } else {
            contacts[u.part].push_back("wire#" + std::to_string(other.wire));
        }
    };
    for (const GraphEdge& edge : graph.edges()) {
        if (edge.reason != ConductiveEdgeReason::PinContact &&
            edge.reason != ConductiveEdgeReason::WireAttachment &&
            edge.reason != ConductiveEdgeReason::FreeEndContact)
            continue;
        consider(edge.a, edge.b);
        consider(edge.b, edge.a);
    }

    for (const auto& entry : adjacency) {
        const PartInst* part = document.part(entry.first);
        if (!part || !part->def) continue;
        std::vector<int> busOf(part->def->pins.size(), -1);
        for (std::size_t b = 0; b < part->def->buses.size(); ++b)
            for (int pin : part->def->buses[b])
                if (pin >= 0 && pin < static_cast<int>(busOf.size()))
                    busOf[static_cast<std::size_t>(pin)] = static_cast<int>(b);
        std::map<int, std::set<int>> rootsByGroup;
        for (const auto& pinEntry : entry.second) {
            const int group = busOf[static_cast<std::size_t>(pinEntry.first)] >= 0
                                  ? busOf[static_cast<std::size_t>(pinEntry.first)]
                                  : -1 - pinEntry.first;
            rootsByGroup[group].insert(pinEntry.second.begin(), pinEntry.second.end());
        }
        bool required = false;
        for (const auto& group : rootsByGroup)
            if (group.second.size() >= 2) required = true;
        const bool supportLike =
            part->def->isBreadboard || part->def->isBoard || !part->def->buses.empty();
        // An ordinary part that merely touches one included conductor is a
        // boundary terminal, not a support.
        if (!required && !supportLike) continue;
        SupportCandidate candidate;
        candidate.partId = entry.first;
        candidate.required = required;
        candidate.reason = required ? "partition_join" : "physical_support";
        candidate.contacts = sortedUnique(contacts[entry.first]);
        candidates.emplace(candidate.partId, std::move(candidate));
    }
    return candidates;
}

// ---------------------------------------------------------------------------
// Named-net boundaries
// ---------------------------------------------------------------------------

struct NamedNetBoundary {
    std::string name;
    std::string scope;
    std::string anchor;
    std::string external;
};

// A named net that also binds a foreign pin is a cut. It never pulls that pin's
// part into the closure: the bundle keeps the name in its own scope instead.
std::vector<NamedNetBoundary> namedNetBoundaries(const Document& document, const ConductiveGraph& graph,
                                                 const Closure& closure) {
    std::vector<NamedNetBoundary> boundaries;
    const auto& keys = graph.namedNetKeys();
    for (std::size_t keyIndex = 0; keyIndex < keys.size(); ++keyIndex) {
        std::string anchor, external;
        bool hasIncluded = false, hasExternal = false;
        for (const PartInst& part : document.parts) {
            if (!part.def) continue;
            const int pinCount = static_cast<int>(part.def->pins.size());
            for (int pin = 0; pin < pinCount; ++pin) {
                const std::vector<int> bound = graph.namedNetKeysOfPin(part.id, pin);
                if (std::find(bound.begin(), bound.end(), static_cast<int>(keyIndex)) == bound.end()) continue;
                if (closure.parts.count(part.id)) {
                    if (!hasIncluded) anchor = pinRef(part, pin);
                    hasIncluded = true;
                } else {
                    if (!hasExternal) external = pinRef(part, pin);
                    hasExternal = true;
                }
            }
        }
        if (!hasIncluded || !hasExternal) continue;
        NamedNetBoundary boundary;
        boundary.name = keys[keyIndex].spelling;
        boundary.scope = keys[keyIndex].scope;
        boundary.anchor = anchor;
        boundary.external = external;
        boundaries.push_back(std::move(boundary));
    }
    return boundaries;
}

// ---------------------------------------------------------------------------
// Values that must be representable
// ---------------------------------------------------------------------------

bool geometryOverride(const ResourceSnapshot& definition, const Props& properties) {
    if (!definition) return false;
    const Json& frozen = definition->projection()["variant"]["geometry_properties"];
    for (const auto& item : frozen.members()) {
        auto found = properties.find(item.first);
        if (found != properties.end() && found->second != item.second.str()) return true;
    }
    return false;
}

}  // namespace

// ---------------------------------------------------------------------------
// Assembly bundle domain validation
// ---------------------------------------------------------------------------

void validateAssemblyBundleDomain(ResourceKind kind, const Json& document, ResourceIssues& issues,
                                  const std::string& pointer) {
    if (kind != ResourceKind::AssemblyBundle) return;
    const auto assemblyPath = pointerChild(pointer, "assembly");
    const Json& assembly = document["assembly"];
    if (!assembly.isObject()) {
        issues.add("ASSEMBLY_OBJECT", assemblyPath);
        return;
    }

    // Closure rows: definition ref key -> part document (for pin reference
    // integrity only; the validator already verified the rows themselves).
    std::map<std::string, Json> documentsByRef;
    const Json& rows = document["resources"];
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const Json& row = rows[i];
        Json identity = row;
        identity.erase("document");
        DefinitionRef ref;
        if (!readDefinitionRef(identity, ref) || !row.has("document")) continue;
        const std::string key = std::to_string(static_cast<int>(ref.kind)) + "|" + ref.id + "|" + ref.contentHash +
                                "|" + ref.variant;
        documentsByRef.emplace(key, row["document"]);
    }

    std::map<std::string, std::set<std::string>> pinsByPart;
    std::set<std::string> wireIds, junctionIds;
    for (const Json& wire : assembly["wires"].items()) wireIds.insert(jsonString(wire, "local_id"));
    for (const Json& junction : assembly["junctions"].items()) junctionIds.insert(jsonString(junction, "local_id"));

    const std::vector<std::string> views = {"breadboard", "schematic", "pcb"};
    auto isView = [&](const std::string& view) {
        return std::find(views.begin(), views.end(), view) != views.end();
    };
    auto validScope = [&](const Json& scope) {
        return scope.isObject() &&
               ((jsonString(scope, "kind") == "global" && scope.size() == 1) ||
                (jsonString(scope, "kind") == "local" && scope.size() == 2 && logicalId(jsonString(scope, "id"))));
    };

    if (assembly.has("origins")) {
        if (!assembly["origins"].isObject()) {
            issues.add("ASSEMBLY_ORIGINS", pointerChild(assemblyPath, "origins"));
        } else {
            for (const auto& origin : assembly["origins"].members()) {
                if (!isView(origin.first) || !origin.second.isArray() || origin.second.size() != 2)
                    issues.add("ASSEMBLY_ORIGINS", pointerChild(pointerChild(assemblyPath, "origins"), origin.first));
            }
        }
    }

    const Json& parts = assembly["parts"];
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const Json& part = parts[i];
        const auto path = pointerChild(pointerChild(assemblyPath, "parts"), i);
        DefinitionRef ref;
        if (!readDefinitionRef(part["definition"], ref)) {
            issues.add("ASSEMBLY_DEFINITION_REF", pointerChild(path, "definition"));
            continue;
        }
        const std::string key = std::to_string(static_cast<int>(ref.kind)) + "|" + ref.id + "|" + ref.contentHash +
                                "|" + ref.variant;
        auto found = documentsByRef.find(key);
        if (found == documentsByRef.end()) {
            issues.add("ASSEMBLY_DEFINITION_UNRESOLVED", pointerChild(path, "definition"));
            continue;
        }
        const Json& partDocument = found->second["part"];
        std::set<std::string> pinIdsOfDefinition;
        std::set<std::string> definitionViews;
        for (const auto& view : partDocument["views"].items())
            if (view.isString()) definitionViews.insert(view.str());
        for (const auto& pin : partDocument["pins"].items())
            if (pin["id"].isString()) pinIdsOfDefinition.insert(pin["id"].str());
        pinsByPart.emplace(jsonString(part, "local_id"), std::move(pinIdsOfDefinition));
        const Json& placement = part["placement"];
        if (!placement.isObject() || placement.size() == 0) {
            issues.add("ASSEMBLY_PLACEMENT_REQUIRED", pointerChild(path, "placement"));
            continue;
        }
        for (const auto& pose : placement.members()) {
            const auto posePath = pointerChild(pointerChild(path, "placement"), pose.first);
            if (!isView(pose.first) || !definitionViews.count(pose.first)) {
                issues.add("ASSEMBLY_PLACEMENT_VIEW", posePath);
                continue;
            }
            const Json& at = pose.second["at"];
            if (!at.isArray() || at.size() != 2 || !at[std::size_t{0}].isNumber() || !at[std::size_t{1}].isNumber())
                issues.add("ASSEMBLY_PLACEMENT_POINT", pointerChild(posePath, "at"));
            const Json& rotation = pose.second["rotation"];
            if (!rotation.exactSafeInteger() || rotation.num() < 0 || rotation.num() > 270 ||
                std::fmod(rotation.num(), 90) != 0)
                issues.add("ASSEMBLY_PLACEMENT_ROTATION", pointerChild(posePath, "rotation"));
            if (!pose.second["flip"].isNull() && pose.second["flip"].type() != Json::Bool)
                issues.add("ASSEMBLY_PLACEMENT_FLIP", pointerChild(posePath, "flip"));
        }
        // A netProp symbol owns a scope; no other part may carry one.
        const bool needsScope = !partDocument["netProp"].str().empty();
        if (part.has("net_scope")) {
            if (!needsScope || !validScope(part["net_scope"]))
                issues.add("ASSEMBLY_PART_NET_SCOPE", pointerChild(path, "net_scope"));
        } else if (needsScope) {
            issues.add("ASSEMBLY_PART_NET_SCOPE", pointerChild(path, "net_scope"));
        }
        if (part.has("code") && !part["code"].isString()) issues.add("ASSEMBLY_PART_CODE", pointerChild(path, "code"));
        if (part.has("label") && !part["label"].isString())
            issues.add("ASSEMBLY_PART_LABEL", pointerChild(path, "label"));
    }

    auto resolvePin = [&](const Json& binding, std::string& partId, std::string& pinId) -> bool {
        partId = jsonString(binding, "part");
        pinId = jsonString(binding, "pin");
        auto found = pinsByPart.find(partId);
        return found != pinsByPart.end() && found->second.count(pinId) != 0;
    };

    const Json& junctions = assembly["junctions"];
    std::map<std::string, std::string> junctionViews;
    for (std::size_t i = 0; i < junctions.size(); ++i) {
        const Json& junction = junctions[i];
        const auto path = pointerChild(pointerChild(assemblyPath, "junctions"), i);
        const std::string view = jsonString(junction, "view");
        if (!isView(view)) issues.add("ASSEMBLY_JUNCTION_VIEW", pointerChild(path, "view"));
        junctionViews.emplace(jsonString(junction, "local_id"), view);
        const Json& at = junction["at"];
        if (!at.isArray() || at.size() != 2) issues.add("ASSEMBLY_JUNCTION_POINT", pointerChild(path, "at"));
        if (view == "pcb") {
            unsigned layers = 0;
            const Json& list = junction["layers"];
            if (!list.isArray()) issues.add("ASSEMBLY_JUNCTION_LAYERS", pointerChild(path, "layers"));
            for (const auto& layer : list.items()) {
                const std::string name = layer.str();
                if (name == "top") layers |= 1u;
                else if (name == "bottom") layers |= 2u;
                else issues.add("ASSEMBLY_JUNCTION_LAYERS", pointerChild(path, "layers"));
            }
            if (!layers || (layers == 3u) != junction["via"].boolean())
                issues.add("ASSEMBLY_JUNCTION_LAYERS", pointerChild(path, "layers"));
        } else if (junction.has("layers") || junction.has("via")) {
            issues.add("ASSEMBLY_JUNCTION_LAYERS", pointerChild(path, "layers"));
        }
    }

    const Json& wires = assembly["wires"];
    for (std::size_t i = 0; i < wires.size(); ++i) {
        const Json& wire = wires[i];
        const auto path = pointerChild(pointerChild(assemblyPath, "wires"), i);
        const std::string view = jsonString(wire, "view");
        if (!isView(view)) {
            issues.add("ASSEMBLY_WIRE_VIEW", pointerChild(path, "view"));
            continue;
        }
        const Json& points = wire["points"];
        if (!points.isArray() || points.size() < 2) {
            issues.add("ASSEMBLY_WIRE_POINTS", pointerChild(path, "points"));
            continue;
        }
        for (std::size_t p = 0; p < points.size(); ++p) {
            const Json& point = points[p];
            if (!point.isArray() || point.size() != 2 || !point[std::size_t{0}].isNumber() ||
                !point[std::size_t{1}].isNumber()) {
                issues.add("ASSEMBLY_WIRE_POINT", pointerChild(pointerChild(path, "points"), p));
                break;
            }
        }
        if (view == "pcb") {
            const std::string layer = jsonString(wire, "layer");
            if (layer != "top" && layer != "bottom")
                issues.add("ASSEMBLY_WIRE_LAYER", pointerChild(path, "layer"));
        } else if (wire.has("layer")) {
            issues.add("ASSEMBLY_WIRE_LAYER", pointerChild(path, "layer"));
        }
        if (wire.has("color") && !wire["color"].isString()) issues.add("ASSEMBLY_WIRE_COLOR", pointerChild(path, "color"));
        if (wire.has("width") && (!wire["width"].isNumber() || wire["width"].num() < 0))
            issues.add("ASSEMBLY_WIRE_WIDTH", pointerChild(path, "width"));
        const Json& firstPoint = points[std::size_t{0}];
        const Json& lastPoint = points[points.size() - 1];
        const Vec2 first(static_cast<float>(firstPoint[std::size_t{0}].num()),
                         static_cast<float>(firstPoint[std::size_t{1}].num()));
        const Vec2 last(static_cast<float>(lastPoint[std::size_t{0}].num()),
                        static_cast<float>(lastPoint[std::size_t{1}].num()));
        for (int end = 0; end < 2; ++end) {
            const char* key = end == 0 ? "from" : "to";
            if (!wire.has(key) || wire[key].isNull()) continue;
            const Json& binding = wire[key];
            const auto bindingPath = pointerChild(path, key);
            if (!binding.isObject()) {
                issues.add("ASSEMBLY_WIRE_BINDING", bindingPath);
                continue;
            }
            if (jsonString(binding, "kind") == "pin") {
                std::string partId, pinId;
                if (binding.size() != 3 || !resolvePin(binding, partId, pinId))
                    issues.add("ASSEMBLY_WIRE_BINDING", bindingPath);
            } else if (jsonString(binding, "kind") == "junction") {
                const std::string junctionId = jsonString(binding, "junction");
                if (binding.size() != 2) issues.add("ASSEMBLY_WIRE_BINDING", bindingPath);
                auto found = junctionViews.find(junctionId);
                if (found == junctionViews.end() || found->second != view) {
                    issues.add("ASSEMBLY_WIRE_BINDING", bindingPath);
                    continue;
                }
                for (std::size_t j = 0; j < junctions.size(); ++j) {
                    if (jsonString(junctions[j], "local_id") != junctionId) continue;
                    const Json& at = junctions[j]["at"];
                    if (!at.isArray() || at.size() != 2) break;
                    const Vec2 junctionAt(static_cast<float>(at[std::size_t{0}].num()),
                                          static_cast<float>(at[std::size_t{1}].num()));
                    if (dist(junctionAt, end == 0 ? first : last) > .01f)
                        issues.add("ASSEMBLY_WIRE_BINDING", bindingPath);
                    break;
                }
            } else {
                issues.add("ASSEMBLY_WIRE_BINDING", bindingPath);
            }
        }
    }

    const Json& ports = assembly["ports"];
    for (std::size_t i = 0; i < ports.size(); ++i) {
        const Json& port = ports[i];
        const auto path = pointerChild(pointerChild(assemblyPath, "ports"), i);
        if (!port["name"].isString()) issues.add("ASSEMBLY_PORT_NAME", pointerChild(path, "name"));
        const Json& binding = port["binding"];
        if (!binding.isObject()) {
            issues.add("ASSEMBLY_PORT_BINDING", pointerChild(path, "binding"));
            continue;
        }
        if (jsonString(binding, "kind") == "pin") {
            std::string partId, pinId;
            if (!resolvePin(binding, partId, pinId)) issues.add("ASSEMBLY_PORT_BINDING", pointerChild(path, "binding"));
        } else if (jsonString(binding, "kind") == "wire_end") {
            const std::string wireId = jsonString(binding, "wire");
            const Json& end = binding["end"];
            if (!wireIds.count(wireId) || !end.exactSafeInteger() || (end.num() != 0 && end.num() != 1))
                issues.add("ASSEMBLY_PORT_BINDING", pointerChild(path, "binding"));
        } else {
            issues.add("ASSEMBLY_PORT_BINDING", pointerChild(path, "binding"));
        }
    }

    const Json& namedNets = assembly["named_nets"];
    for (std::size_t i = 0; i < namedNets.size(); ++i) {
        const Json& label = namedNets[i];
        const auto path = pointerChild(pointerChild(assemblyPath, "named_nets"), i);
        std::string partId, pinId;
        if (!resolvePin(label, partId, pinId)) issues.add("ASSEMBLY_NAMED_NET_PIN", path);
        const std::string name = jsonString(label, "name");
        std::string canonical;
        const bool validName = !name.empty() && name.size() <= 48 && name.front() != ' ' && name.back() != ' ' &&
                               std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; }) &&
                               Json(name).canonicalize(canonical);
        if (!validName) issues.add("ASSEMBLY_NAMED_NET_NAME", pointerChild(path, "name"));
        if (!validScope(label["net_scope"])) issues.add("ASSEMBLY_NAMED_NET_SCOPE", pointerChild(path, "net_scope"));
    }

    // Pictures are inlined content-addressed bytes: a bundle never leaks a path.
    const Json& images = assembly["images"];
    if (assembly.has("images")) {
        if (!images.isObject()) {
            issues.add("ASSEMBLY_IMAGES", pointerChild(assemblyPath, "images"));
        } else {
            for (const auto& image : images.members()) {
                const auto path = pointerChild(pointerChild(assemblyPath, "images"), image.first);
                if (!lowerHex(image.first, 40)) issues.add("ASSEMBLY_IMAGE_KEY", path);
                const Json& row = image.second;
                if (!row.isObject() || !row["mime"].isString() || row["mime"].str().empty())
                    issues.add("ASSEMBLY_IMAGE_MIME", pointerChild(path, "mime"));
                if (!row["w"].exactSafeInteger() || row["w"].num() < 1 || !row["h"].exactSafeInteger() ||
                    row["h"].num() < 1)
                    issues.add("ASSEMBLY_IMAGE_SIZE", path);
                if (!row["data"].isString() || row["data"].str().empty())
                    issues.add("ASSEMBLY_IMAGE_DATA", pointerChild(path, "data"));
            }
        }
    }

    // Expected partition is capture evidence; every entry must resolve.
    if (assembly.has("expected_partition")) {
        const Json& partition = assembly["expected_partition"];
        if (!partition.isArray()) {
            issues.add("ASSEMBLY_EXPECTED_PARTITION", pointerChild(assemblyPath, "expected_partition"));
        } else {
            std::set<std::string> seen;
            for (std::size_t i = 0; i < partition.size(); ++i) {
                const auto groupPath = pointerChild(pointerChild(assemblyPath, "expected_partition"), i);
                if (!partition[i].isArray()) {
                    issues.add("ASSEMBLY_EXPECTED_PARTITION", groupPath);
                    continue;
                }
                for (std::size_t j = 0; j < partition[i].size(); ++j) {
                    const auto memberPath = pointerChild(groupPath, j);
                    const std::string member = partition[i][j].str();
                    bool resolved = wireIds.count(member) != 0;
                    if (!resolved) {
                        const std::size_t slash = member.find('/');
                        if (slash != std::string::npos) {
                            Json binding = Json::object();
                            binding.set("part", member.substr(0, slash));
                            binding.set("pin", member.substr(slash + 1));
                            std::string partId, pinId;
                            resolved = resolvePin(binding, partId, pinId);
                        }
                    }
                    if (!resolved) issues.add("ASSEMBLY_EXPECTED_PARTITION_MEMBER", memberPath);
                    else if (!seen.insert(member).second)
                        issues.add("ASSEMBLY_EXPECTED_PARTITION_DUPLICATE", memberPath);
                }
            }
        }
    }
}

ResourceValidationOptions assemblyBundleValidationOptions() {
    ResourceValidationOptions options;
    // A capture is derived from a document snapshot, so its closure rows are
    // already validated resolved descriptors and may carry the frozen
    // `compatibility.legacy_type` identity from the document. That is an exact
    // document projection, not author-supplied alias registration, which is why
    // the trusted-resolved-legacy switch is on here and the legacy input path
    // (allowLegacyComponent) stays off.
    options.allowResolvedLegacy = true;
    options.knownBuiltinLegacyType = [](std::string_view type) { return isBuiltinPartType(std::string(type)); };
    options.normalizeTemplate = pv::normalizeTemplate;
    options.validateDomain = &validateAssemblyBundleDomain;
    return options;
}

// ---------------------------------------------------------------------------
// Capture
// ---------------------------------------------------------------------------

bool captureAssemblySelection(const Document& document, const AssemblySelection& selection,
                              const AssemblyCaptureOptions& options, AssemblyCapture& capture,
                              ResourceIssues& issues) {
    capture = AssemblyCapture{};
    auto reject = [&]() {
        capture.ok = false;
        capture.ref = DefinitionRef{};
        capture.bundle = Json();
        capture.canonical.clear();
        capture.manifest = Json();
        capture.manifestDigest.clear();
        return false;
    };
    auto rejectWith = [&](const char* code, const std::string& pointer, std::string message = {}) {
        issues.add(code, pointer, std::move(message));
        return reject();
    };

    if (!logicalId(options.bundleId))
        return rejectWith("ASSEMBLY_BUNDLE_ID", "/meta/id", "bundle_id must match the logical ID pattern");

    // ---- selection -------------------------------------------------------
    for (std::size_t i = 0; i < selection.parts.size(); ++i) {
        const auto pointer = pointerChild(pointerChild("/selection", "parts"), i);
        const int id = selection.parts[i];
        const PartInst* part = document.part(id);
        if (!part) return rejectWith("ASSEMBLY_SELECTION_UNKNOWN", pointer, "no part with id " + std::to_string(id));
        if (!capture.partLocalIds.emplace(id, std::string()).second)
            return rejectWith("ASSEMBLY_SELECTION_DUPLICATE", pointer, "part selected twice");
        ++capture.summary.selectedParts;
    }
    for (std::size_t i = 0; i < selection.wires.size(); ++i) {
        const auto pointer = pointerChild(pointerChild("/selection", "wires"), i);
        const int id = selection.wires[i];
        if (!findWire(document, id))
            return rejectWith("ASSEMBLY_SELECTION_UNKNOWN", pointer, "no wire with id " + std::to_string(id));
        if (!capture.wireLocalIds.emplace(id, std::string()).second)
            return rejectWith("ASSEMBLY_SELECTION_DUPLICATE", pointer, "wire selected twice");
        ++capture.summary.selectedWires;
    }
    for (std::size_t i = 0; i < selection.notes.size(); ++i) {
        const auto pointer = pointerChild(pointerChild("/selection", "notes"), i);
        if (!findNote(document, selection.notes[i]))
            return rejectWith("ASSEMBLY_SELECTION_UNKNOWN", pointer,
                              "no note with id " + std::to_string(selection.notes[i]));
    }
    for (std::size_t i = 0; i < selection.annotations.size(); ++i) {
        const auto pointer = pointerChild(pointerChild("/selection", "annotations"), i);
        if (!findAnno(document, selection.annotations[i]))
            return rejectWith("ASSEMBLY_SELECTION_UNKNOWN", pointer,
                              "no annotation with id " + std::to_string(selection.annotations[i]));
    }
    if (selection.parts.empty() && selection.wires.empty() && selection.notes.empty() &&
        selection.annotations.empty())
        return rejectWith("ASSEMBLY_SELECTION_EMPTY", "/selection", "select at least one object");

    // ---- closure ---------------------------------------------------------
    ConductiveGraphRules rules;
    rules.diagnostics = false;
    rules.visualDiagnostics = false;
    const ConductiveGraph graph = ConductiveGraph::extract(document, GraphSemantics::Native, rules);

    Closure closure;
    for (int id : selection.parts) closure.parts.insert(id);
    for (int id : selection.wires) closure.wires.insert(id);
    for (int id : selection.notes) closure.notes.insert(id);
    for (int id : selection.annotations) closure.annotations.insert(id);

    std::map<int, AssemblyCaptureSupport> preview;
    for (int iteration = 0; iteration < kMaxClosureIterations; ++iteration) {
        bool changed = growWireClosure(document, graph, closure, issues);
        if (issues.report().errorCount != 0) return reject();
        const std::map<int, SupportCandidate> candidates = detectSupports(document, graph, closure);
        bool added = false;
        for (const auto& entry : candidates) {
            const PartInst* part = document.part(entry.first);
            if (!part) continue;
            AssemblyCaptureSupport& record = preview[entry.first];
            record.partId = entry.first;
            record.label = part->label;
            record.type = part->def ? part->def->type : part->type;
            record.breadboard = part->def && part->def->isBreadboard;
            record.board = part->def && part->def->isBoard;
            record.required = entry.second.required;
            record.reason = entry.second.reason;
            record.contacts = entry.second.contacts;
            const bool named = std::find(options.acceptedSupportParts.begin(), options.acceptedSupportParts.end(),
                                         entry.first) != options.acceptedSupportParts.end();
            const bool include = options.supportPolicy == AssemblySupportPolicy::IncludeAll ||
                                 (entry.second.required &&
                                  options.supportPolicy == AssemblySupportPolicy::IncludeRequired) ||
                                 named;
            if (include && !closure.parts.count(entry.first)) {
                closure.parts.insert(entry.first);
                added = true;
            }
        }
        if (!changed && !added) break;
        if (iteration == kMaxClosureIterations - 1)
            return rejectWith("ASSEMBLY_CLOSURE_UNSTABLE", "/selection", "support closure did not converge");
    }

    // Exact definitions are a precondition for every included member (selected
    // and support alike): a self-contained bundle cannot fall back to a live
    // registry lookup, and a PCB substrate is document-only.
    for (int partId : closure.parts) {
        const PartInst* part = document.part(partId);
        const auto pointer = pointerChild("/assembly/parts", std::to_string(partId));
        if (!part || !part->def)
            return rejectWith("ASSEMBLY_DEFINITION_UNRESOLVED", pointer, "included part has no definition");
        if (!part->definition)
            return rejectWith("ASSEMBLY_DEFINITION_UNRESOLVED", pointer,
                              "the part has no exact definition snapshot; save or reopen the document first");
        if (part->definition->documentOnly() || part->def->isBoard)
            return rejectWith("ASSEMBLY_SUBSTRATE_NOT_CAPTURABLE", pointer,
                              "a PCB substrate is document-only and cannot be an assembly member");
        const ResourceKind kind = part->definition->ref().kind;
        if (kind != ResourceKind::Component && kind != ResourceKind::Template)
            return rejectWith("ASSEMBLY_DEFINITION_UNRESOLVED", pointer,
                              "definition kind is not a component or template");
        if (geometryOverride(part->definition, part->props))
            return rejectWith("ASSEMBLY_GEOMETRY_OVERRIDE_UNREPRESENTABLE", pointer,
                              "instance properties contradict the frozen definition variant");
    }

    for (auto& entry : preview) entry.second.accepted = closure.parts.count(entry.first) != 0;
    bool rejectedSupport = false;
    for (const auto& entry : preview) {
        if (!entry.second.required || entry.second.accepted) continue;
        rejectedSupport = true;
        issues.add("ASSEMBLY_SUPPORT_REQUIRED", "/assembly/parts",
                   "support part " + entry.second.label + " (#" + std::to_string(entry.first) +
                       ") is required to keep the selected conductors joined; accept it or deselect its contacts");
    }
    capture.support.clear();
    for (auto& entry : preview) capture.support.push_back(entry.second);
    capture.summary.supportRequired = static_cast<int>(std::count_if(
        capture.support.begin(), capture.support.end(),
        [](const AssemblyCaptureSupport& item) { return item.required; }));
    capture.summary.supportIncluded = static_cast<int>(std::count_if(
        capture.support.begin(), capture.support.end(),
        [](const AssemblyCaptureSupport& item) { return item.accepted; }));
    capture.summary.supportOptional =
        static_cast<int>(capture.support.size()) - capture.summary.supportRequired;
    if (rejectedSupport) return reject();

    // ---- candidate document ---------------------------------------------
    // Bundle-local scopes: local scopes are always renamed, global names are
    // isolated unless the caller explicitly keeps them global.
    std::map<std::string, std::string> scopeIds;
    int scopeSerial = 0;
    auto mappedScope = [&](const NetScope& scope) -> NetScope {
        const std::string key = scope.global() ? std::string("\x01global") : scope.localId;
        auto found = scopeIds.find(key);
        if (found != scopeIds.end()) return found->second.empty() ? NetScope{} : NetScope{found->second};
        if (scope.global() && options.preserveGlobalNamedNets) {
            scopeIds.emplace(key, std::string());
            return NetScope{};
        }
        const std::string id = "s" + std::to_string(++scopeSerial);
        scopeIds.emplace(key, id);
        return NetScope{id};
    };

    Document candidate;
    candidate.uid = document.uid;
    candidate.title = document.title;
    candidate.nextId = document.nextId;
    candidate.nextGroup = document.nextGroup;
    candidate.revision = document.revision;

    LocalIds localIds;
    for (const PartInst& part : document.parts) {
        if (!closure.parts.count(part.id)) continue;
        candidate.parts.push_back(part);
        capture.partLocalIds[part.id] =
            localIds.allocate(part.label.empty() ? "part" + std::to_string(part.id) : part.label);
    }
    for (PartInst& part : candidate.parts) {
        if (!part.def || part.def->netProp.empty()) continue;
        part.netScope = mappedScope(part.netScope);
    }
    for (const Wire& wire : document.wires) {
        if (!closure.wires.count(wire.id)) continue;
        Wire copy = wire;
        for (int end = 0; end < 2; ++end) {
            if (copy.ends[end].attached() && !closure.parts.count(copy.ends[end].part)) copy.ends[end] = WireEnd();
        }
        candidate.wires.push_back(copy);
        capture.wireLocalIds[wire.id] = localIds.allocate("w" + std::to_string(wire.id));
    }
    for (const Junction& junction : document.junctions) {
        if (!closure.junctions.count(junction.id)) continue;
        candidate.junctions.push_back(junction);
        capture.junctionLocalIds[junction.id] = localIds.allocate("j" + std::to_string(junction.id));
    }
    for (const NetLabel& label : document.netLabels) {
        if (!closure.parts.count(label.part)) continue;
        const PartInst* owner = document.part(label.part);
        if (!owner || !owner->def || label.pin < 0 || label.pin >= static_cast<int>(owner->def->pins.size()))
            return rejectWith("ASSEMBLY_NAMED_NET_UNRESOLVED", "/named_nets",
                              "a selected named net no longer resolves to its part pin");
        NetLabel copy = label;
        copy.scope = mappedScope(label.scope);
        candidate.netLabels.push_back(copy);
    }
    for (int id : selection.notes) candidate.notes.push_back(*findNote(document, id));
    for (int id : selection.annotations) candidate.annos.push_back(*findAnno(document, id));
    for (const Anno& anno : candidate.annos) {
        if (anno.kind != AnnoKind::Image) continue;
        const ImageBlob* blob = document.image(anno.image);
        if (!blob)
            return rejectWith("ASSEMBLY_IMAGE_UNRESOLVED", "/assembly/images",
                              "image annotation " + std::to_string(anno.id) + " has no picture in the document");
        candidate.images.emplace(anno.image, *blob);
    }

    // ---- boundary ports ---------------------------------------------------
    std::vector<BoundaryPort> boundaryPorts;
    std::vector<std::vector<std::pair<int, ConductiveEdgeReason>>> adjacency(
        static_cast<std::size_t>(graph.nodeCount()));
    for (const GraphEdge& edge : graph.edges()) {
        adjacency[static_cast<std::size_t>(edge.a)].emplace_back(edge.b, edge.reason);
        adjacency[static_cast<std::size_t>(edge.b)].emplace_back(edge.a, edge.reason);
    }

    for (const Wire& wire : candidate.wires) {
        const Wire* source = findWire(document, wire.id);
        if (!source) return rejectWith("ASSEMBLY_CAPTURE_INTERNAL", "/assembly/wires", "wire disappeared");
        for (int end = 0; end < 2; ++end) {
            if (source->ends[end].attached() && !document.part(source->ends[end].part))
                return rejectWith("ASSEMBLY_WIRE_BINDING_INVALID", "/assembly/wires",
                                  "wire " + std::to_string(wire.id) + " attaches to a part that does not exist");
            BoundaryPort port;
            port.wireEnd = true;
            port.wireId = wire.id;
            port.end = end;
            port.anchor = wireRef(wire.id, end);
            if (source->ends[end].attached() && !closure.parts.count(source->ends[end].part)) {
                const PartInst* external = document.part(source->ends[end].part);
                if (!external) continue;
                if (source->ends[end].pin < 0 ||
                    source->ends[end].pin >= static_cast<int>(external->def->pins.size()))
                    return rejectWith("ASSEMBLY_WIRE_BINDING_INVALID", "/assembly/wires",
                                      "wire " + std::to_string(wire.id) + " attaches to an unknown pin");
                port.external = pinRef(*external, source->ends[end].pin);
                port.name = partName(*external) + "-" + pinIdOf(*external, source->ends[end].pin);
                boundaryPorts.push_back(std::move(port));
                continue;
            }
            if (!source->ends[end].free()) continue;  // bound to an included pin or junction
            const int wireNode = graph.wireNode(wire.id);
            if (wireNode < 0) continue;
            std::vector<std::pair<int, int>> contacts;
            for (const auto& neighbour : adjacency[static_cast<std::size_t>(wireNode)]) {
                if (neighbour.second != ConductiveEdgeReason::FreeEndContact) continue;
                const GraphNode& node = graph.nodes()[static_cast<std::size_t>(neighbour.first)];
                if (node.kind != GraphNode::Kind::Pin || closure.parts.count(node.part)) continue;
                contacts.emplace_back(node.part, node.pin);
            }
            if (contacts.empty()) continue;
            std::sort(contacts.begin(), contacts.end());
            const PartInst* external = document.part(contacts.front().first);
            if (!external || !external->def || contacts.front().second < 0 ||
                contacts.front().second >= static_cast<int>(external->def->pins.size()))
                return rejectWith("ASSEMBLY_WIRE_BINDING_INVALID", "/assembly/wires",
                                  "free wire endpoint contacts an unknown pin");
            port.external = pinRef(*external, contacts.front().second);
            port.name = partName(*external) + "-" + pinIdOf(*external, contacts.front().second);
            boundaryPorts.push_back(std::move(port));
        }
    }
    for (const PartInst& part : candidate.parts) {
        for (int pin = 0; pin < static_cast<int>(part.def->pins.size()); ++pin) {
            const int nodeIndex = graph.pinNode(part.id, pin);
            if (nodeIndex < 0) continue;
            std::vector<int> externalPins;
            for (const auto& neighbour : adjacency[static_cast<std::size_t>(nodeIndex)]) {
                if (neighbour.second != ConductiveEdgeReason::PinContact) continue;
                const GraphNode& node = graph.nodes()[static_cast<std::size_t>(neighbour.first)];
                if (node.kind == GraphNode::Kind::Pin && !closure.parts.count(node.part))
                    externalPins.push_back(neighbour.first);
            }
            if (externalPins.empty()) continue;
            std::sort(externalPins.begin(), externalPins.end());
            const GraphNode& node = graph.nodes()[static_cast<std::size_t>(externalPins.front())];
            const PartInst* external = document.part(node.part);
            if (!external) continue;
            BoundaryPort port;
            port.partId = part.id;
            port.pin = pin;
            port.anchor = pinRef(part, pin);
            port.external = pinRef(*external, node.pin);
            port.name = partName(part) + "-" + pinIdOf(part, pin);
            boundaryPorts.push_back(std::move(port));
        }
    }
    // Port names are display strings but stay unique and deterministic.
    std::set<std::string> usedNames;
    for (BoundaryPort& port : boundaryPorts) {
        const std::string name = port.name.empty() ? std::string("port") : port.name;
        std::string unique = name;
        int suffix = 2;
        while (!usedNames.insert(unique).second) unique = name + "-" + std::to_string(suffix++);
        port.name = unique;
    }
    std::vector<std::string> portLocalIds;
    for (std::size_t i = 0; i < boundaryPorts.size(); ++i) {
        const BoundaryPort& port = boundaryPorts[i];
        DocumentPort item;
        item.id = static_cast<int>(i) + 1;
        item.name = port.name;
        if (port.wireEnd) {
            item.wire = port.wireId;
            item.end = port.end;
        } else {
            item.pin.part = port.partId;
            item.pin.pin = port.pin;
        }
        candidate.ports.push_back(item);
        portLocalIds.push_back(localIds.allocate("port" + std::to_string(i + 1)));
    }

    // ---- partition verification ------------------------------------------
    const ConductiveGraph candidateGraph = ConductiveGraph::extract(candidate, GraphSemantics::Native, rules);
    struct Member {
        int sourceNode = -1;
        int candidateNode = -1;
        std::string ref;
    };
    std::vector<Member> members;
    for (const PartInst& part : candidate.parts) {
        for (int pin = 0; pin < static_cast<int>(part.def->pins.size()); ++pin) {
            Member member;
            member.sourceNode = graph.pinNode(part.id, pin);
            member.candidateNode = candidateGraph.pinNode(part.id, pin);
            member.ref = pinRef(part, pin);
            if (member.sourceNode < 0 || member.candidateNode < 0)
                return rejectWith("ASSEMBLY_CAPTURE_INTERNAL", "/assembly/parts", "a pin node disappeared");
            members.push_back(std::move(member));
        }
    }
    for (const Wire& wire : candidate.wires) {
        Member member;
        member.sourceNode = graph.wireNode(wire.id);
        member.candidateNode = candidateGraph.wireNode(wire.id);
        member.ref = "wire#" + std::to_string(wire.id);
        if (member.sourceNode < 0 || member.candidateNode < 0)
            return rejectWith("ASSEMBLY_CAPTURE_INTERNAL", "/assembly/wires", "a wire node disappeared");
        members.push_back(std::move(member));
    }
    std::map<int, int> sourceToCandidate, candidateToSource;
    std::string mismatch;
    for (const Member& member : members) {
        const int sourceRoot = graph.globalRoot(member.sourceNode);
        const int candidateRoot = candidateGraph.globalRoot(member.candidateNode);
        auto forward = sourceToCandidate.emplace(sourceRoot, candidateRoot);
        if (!forward.second && forward.first->second != candidateRoot && mismatch.empty())
            mismatch = member.ref + " splits away from its source conductor";
        auto backward = candidateToSource.emplace(candidateRoot, sourceRoot);
        if (!backward.second && backward.first->second != sourceRoot && mismatch.empty())
            mismatch = member.ref + " is newly shorted in the candidate";
    }
    if (!mismatch.empty())
        return rejectWith("ASSEMBLY_PARTITION_MISMATCH", "/assembly/parts",
                          "source and candidate conductor partitions differ: " + mismatch);
    capture.summary.conductors = static_cast<int>(candidateToSource.size());

    // ---- bundle payload ---------------------------------------------------
    std::map<DefinitionRef, ResourceSnapshot> definitions;
    for (const PartInst& part : candidate.parts) {
        if (!part.definition) return rejectWith("ASSEMBLY_DEFINITION_UNRESOLVED", "/assembly/parts");
        definitions.emplace(part.definition->ref(), part.definition);
        // Presentation-only data is reported instead of dropped silently.
        if (part.group > 0) ++capture.summary.displayGroupsOmitted;
        if (part.locked) ++capture.summary.lockedOmitted;
    }
    for (AssemblyCaptureSupport& support : capture.support)
        if (support.accepted) support.localId = capture.partLocalIds[support.partId];

    Json bundle = Json::object();
    bundle.set("format", kBundleFormat);
    bundle.set("version", kBundleVersion);
    bundle.set("kind", "assembly");
    Json meta = Json::object();
    meta.set("id", options.bundleId);
    if (!options.bundleName.empty()) meta.set("name", options.bundleName);
    if (!options.bundleVersion.empty()) meta.set("version", options.bundleVersion);
    bundle.set("meta", std::move(meta));

    Json rows = Json::array();
    for (const auto& entry : definitions) {
        Json row = definitionRefJson(entry.first);
        row.set("document", entry.second->projection());
        rows.push(std::move(row));
    }
    bundle.set("resources", std::move(rows));

    Json assembly = Json::object();
    Json origins = Json::object();
    for (int view = 0; view < NUM_VIEWS; ++view) origins.set(viewKey(view), pointJson(Vec2(0, 0)));
    assembly.set("origins", std::move(origins));

    Json partRows = Json::array();
    for (const PartInst& part : candidate.parts) {
        Json row = Json::object();
        row.set("local_id", capture.partLocalIds[part.id]);
        row.set("definition", definitionRefJson(part.definition->ref()));
        row.set("label", part.label);
        row.set("properties", stringProps(part.props));
        if (!part.def->netProp.empty()) row.set("net_scope", scopeJson(part.netScope));
        if (!part.code.empty()) row.set("code", part.code);
        Json placement = Json::object();
        for (int view = 0; view < NUM_VIEWS; ++view) {
            if (!part.inView(view)) continue;
            Json pose = Json::object();
            pose.set("at", pointJson(part.place[view].pos));
            pose.set("rotation", ((part.place[view].rot % 4 + 4) % 4) * 90);
            pose.set("flip", part.place[view].flip);
            if (part.hiddenIn(view)) pose.set("hidden", true);
            placement.set(viewKey(view), std::move(pose));
        }
        row.set("placement", std::move(placement));
        partRows.push(std::move(row));
    }
    assembly.set("parts", std::move(partRows));

    Json wireRows = Json::array();
    for (const Wire& wire : candidate.wires) {
        Json row = Json::object();
        row.set("local_id", capture.wireLocalIds[wire.id]);
        row.set("view", viewKey(wire.view));
        Json points = Json::array();
        for (const Vec2& point : wire.pts) points.push(pointJson(point));
        row.set("points", std::move(points));
        for (int end = 0; end < 2; ++end) {
            const WireEnd& binding = wire.ends[end];
            Json out = Json::object();
            if (binding.attached()) {
                const PartInst* part = document.part(binding.part);
                if (!part) continue;
                out.set("kind", "pin");
                out.set("part", capture.partLocalIds[binding.part]);
                out.set("pin", pinIdOf(*part, binding.pin));
            } else if (binding.junction) {
                out.set("kind", "junction");
                out.set("junction", capture.junctionLocalIds[binding.junction]);
            } else {
                continue;  // free endpoint
            }
            row.set(end == 0 ? "from" : "to", std::move(out));
        }
        if (wire.view == BB) row.set("color", colorToHex(wire.color));
        if (wire.view == PCB) {
            row.set("width", static_cast<double>(wire.width));
            row.set("layer", wire.layer == TOP ? "top" : "bottom");
        }
        if (wire.autorouted) row.set("autorouted", true);
        if (wire.tidy) row.set("tidy", true);
        wireRows.push(std::move(row));
    }
    assembly.set("wires", std::move(wireRows));

    Json junctionRows = Json::array();
    for (const Junction& junction : candidate.junctions) {
        Json row = Json::object();
        row.set("local_id", capture.junctionLocalIds[junction.id]);
        row.set("view", viewKey(junction.view));
        row.set("at", pointJson(junction.at));
        if (junction.view == PCB) {
            Json layers = Json::array();
            if (junction.layers & 1u) layers.push("top");
            if (junction.layers & 2u) layers.push("bottom");
            row.set("layers", std::move(layers));
            if (junction.layers == 3u) row.set("via", true);
        }
        junctionRows.push(std::move(row));
    }
    assembly.set("junctions", std::move(junctionRows));

    Json portRows = Json::array();
    for (std::size_t i = 0; i < boundaryPorts.size(); ++i) {
        const BoundaryPort& port = boundaryPorts[i];
        Json row = Json::object();
        row.set("local_id", portLocalIds[i]);
        row.set("name", port.name);
        Json binding = Json::object();
        if (port.wireEnd) {
            binding.set("kind", "wire_end");
            binding.set("wire", capture.wireLocalIds[port.wireId]);
            binding.set("end", port.end);
        } else {
            const PartInst* part = document.part(port.partId);
            binding.set("kind", "pin");
            binding.set("part", capture.partLocalIds[port.partId]);
            binding.set("pin", part ? pinIdOf(*part, port.pin) : std::to_string(port.pin));
        }
        row.set("binding", std::move(binding));
        portRows.push(std::move(row));
    }
    assembly.set("ports", std::move(portRows));

    Json labelRows = Json::array();
    for (const NetLabel& label : candidate.netLabels) {
        const PartInst* part = document.part(label.part);
        if (!part) continue;
        Json row = Json::object();
        row.set("part", capture.partLocalIds[label.part]);
        row.set("pin", pinIdOf(*part, label.pin));
        row.set("name", label.name);
        row.set("net_scope", scopeJson(label.scope));
        labelRows.push(std::move(row));
    }
    assembly.set("named_nets", std::move(labelRows));

    Json noteRows = Json::array();
    for (const Note& note : candidate.notes) {
        Json row = Json::object();
        row.set("local_id", localIds.allocate("note" + std::to_string(note.id)));
        row.set("view", viewKey(note.view));
        row.set("at", pointJson(note.pos));
        row.set("size", pointJson(note.size));
        row.set("text", note.text);
        if (note.textSize != kNoteTextSize) row.set("textSize", static_cast<double>(note.textSize));
        if (note.hidden) row.set("hidden", true);
        if (note.layer) row.set("layer", note.layer);
        noteRows.push(std::move(row));
    }
    assembly.set("notes", std::move(noteRows));

    Json annotationRows = Json::array();
    for (const Anno& anno : candidate.annos) {
        Json row = annoToJson(anno);
        row.erase("id");
        row.set("local_id", localIds.allocate("anno" + std::to_string(anno.id)));
        annotationRows.push(std::move(row));
    }
    assembly.set("annotations", std::move(annotationRows));

    Json images = Json::object();
    for (const auto& image : candidate.images) {
        Json row = Json::object();
        row.set("mime", image.second.mime);
        row.set("w", image.second.w);
        row.set("h", image.second.h);
        row.set("data", github::base64Encode(image.second.bytes));
        images.set(image.first, std::move(row));
    }
    assembly.set("images", std::move(images));
    assembly.set("groups", Json::array());

    // Conductor evidence: sorted groups of local references. This is manifest
    // evidence, never an input to wiring or insertion.
    {
        std::map<int, std::vector<std::string>> groups;
        for (const PartInst& part : candidate.parts) {
            for (int pin = 0; pin < static_cast<int>(part.def->pins.size()); ++pin) {
                const int node = candidateGraph.pinNode(part.id, pin);
                if (node < 0) continue;
                groups[candidateGraph.globalRoot(node)].push_back(capture.partLocalIds[part.id] + "/" +
                                                                  pinIdOf(part, pin));
            }
        }
        for (const Wire& wire : candidate.wires) {
            const int node = candidateGraph.wireNode(wire.id);
            if (node < 0) continue;
            groups[candidateGraph.globalRoot(node)].push_back(capture.wireLocalIds[wire.id]);
        }
        std::vector<std::vector<std::string>> sorted;
        for (auto& group : groups) {
            std::sort(group.second.begin(), group.second.end());
            sorted.push_back(std::move(group.second));
        }
        std::sort(sorted.begin(), sorted.end());
        Json partition = Json::array();
        for (const auto& group : sorted) {
            Json members = Json::array();
            for (const auto& member : group) members.push(member);
            partition.push(std::move(members));
        }
        assembly.set("expected_partition", std::move(partition));
    }
    bundle.set("assembly", std::move(assembly));

    // Validate the candidate exactly as a library import would. A failure here
    // means the capture is not representable; nothing is published.
    ValidatedInput validated = validateResource(bundle, issues, assemblyBundleValidationOptions());
    if (!validated.root) return reject();
    if (validated.root->ref().kind != ResourceKind::AssemblyBundle) return reject();

    capture.bundle = validated.root->projection();
    capture.canonical = validated.root->canonicalBytes();
    capture.ref = validated.root->ref();

    // ---- deterministic manifest ------------------------------------------
    capture.summary.parts = static_cast<int>(candidate.parts.size());
    capture.summary.wires = static_cast<int>(candidate.wires.size());
    capture.summary.junctions = static_cast<int>(candidate.junctions.size());
    capture.summary.ports = static_cast<int>(candidate.ports.size());
    capture.summary.notes = static_cast<int>(candidate.notes.size());
    capture.summary.annotations = static_cast<int>(candidate.annos.size());
    capture.summary.images = static_cast<int>(candidate.images.size());
    capture.summary.scopes = scopeSerial;
    capture.summary.boundaryPorts = static_cast<int>(boundaryPorts.size());

    capture.boundary.clear();
    for (std::size_t i = 0; i < boundaryPorts.size(); ++i) {
        const BoundaryPort& port = boundaryPorts[i];
        AssemblyCaptureBoundary record;
        record.kind = port.wireEnd ? "port_wire_end" : "port_pin";
        record.portId = portLocalIds[i];
        record.name = port.name;
        record.anchor = port.anchor;
        record.external = port.external;
        capture.boundary.push_back(std::move(record));
    }
    const std::vector<NamedNetBoundary> namedCuts = namedNetBoundaries(document, graph, closure);
    for (const NamedNetBoundary& cut : namedCuts) {
        AssemblyCaptureBoundary record;
        record.kind = "named_net";
        record.name = cut.name;
        record.anchor = cut.anchor;
        record.external = cut.external;
        capture.boundary.push_back(std::move(record));
    }
    capture.summary.namedNetBoundaries = static_cast<int>(namedCuts.size());

    Json manifest = Json::object();
    manifest.set("capture_version", 1);
    Json source = Json::object();
    source.set("uid", document.uid);
    source.set("epoch", document.epoch());
    source.set("revision", static_cast<int64_t>(document.liveRevision()));
    try {
        source.set("digest", sha256(document.snapshot()));
    } catch (const std::exception&) {
        issues.add("ASSEMBLY_SOURCE_DIGEST_UNAVAILABLE", "/selection",
                   "the source document cannot be serialized exactly; the capture digest excludes its bytes",
                   Severity::Warning);
        source.set("digest", std::string());
    }
    manifest.set("source", std::move(source));
    Json selected = Json::object();
    Json selectedParts = Json::array(), selectedWires = Json::array(), selectedNotes = Json::array(),
         selectedAnnotations = Json::array();
    for (int id : selection.parts) selectedParts.push(id);
    for (int id : selection.wires) selectedWires.push(id);
    for (int id : selection.notes) selectedNotes.push(id);
    for (int id : selection.annotations) selectedAnnotations.push(id);
    selected.set("parts", std::move(selectedParts));
    selected.set("wires", std::move(selectedWires));
    selected.set("notes", std::move(selectedNotes));
    selected.set("annotations", std::move(selectedAnnotations));
    manifest.set("selection", std::move(selected));
    manifest.set("bundle", definitionRefJson(capture.ref));
    Json summary = Json::object();
    summary.set("parts", capture.summary.parts);
    summary.set("wires", capture.summary.wires);
    summary.set("junctions", capture.summary.junctions);
    summary.set("ports", capture.summary.ports);
    summary.set("notes", capture.summary.notes);
    summary.set("annotations", capture.summary.annotations);
    summary.set("images", capture.summary.images);
    summary.set("scopes", capture.summary.scopes);
    summary.set("conductors", capture.summary.conductors);
    summary.set("support_required", capture.summary.supportRequired);
    summary.set("support_included", capture.summary.supportIncluded);
    summary.set("support_optional", capture.summary.supportOptional);
    summary.set("boundary_ports", capture.summary.boundaryPorts);
    summary.set("named_net_boundaries", capture.summary.namedNetBoundaries);
    summary.set("display_groups_omitted", capture.summary.displayGroupsOmitted);
    summary.set("locked_omitted", capture.summary.lockedOmitted);
    manifest.set("summary", std::move(summary));
    Json supports = Json::array();
    for (const AssemblyCaptureSupport& support : capture.support) {
        Json row = Json::object();
        row.set("part_id", support.partId);
        row.set("local_id", support.localId);
        row.set("label", support.label);
        row.set("type", support.type);
        row.set("breadboard", support.breadboard);
        row.set("board", support.board);
        row.set("required", support.required);
        row.set("accepted", support.accepted);
        row.set("reason", support.reason);
        Json contacts = Json::array();
        for (const auto& contact : support.contacts) contacts.push(contact);
        row.set("contacts", std::move(contacts));
        supports.push(std::move(row));
    }
    manifest.set("support", std::move(supports));
    Json boundaries = Json::array();
    for (const AssemblyCaptureBoundary& boundary : capture.boundary) {
        Json row = Json::object();
        row.set("kind", boundary.kind);
        if (!boundary.portId.empty()) row.set("port", boundary.portId);
        row.set("name", boundary.name);
        row.set("anchor", boundary.anchor);
        row.set("external", boundary.external);
        boundaries.push(std::move(row));
    }
    manifest.set("boundary", std::move(boundaries));
    Json scopes = Json::array();
    for (const auto& scope : scopeIds) {
        Json row = Json::object();
        row.set("source", scope.first == "\x01global" ? std::string() : scope.first);
        row.set("bundle", scope.second);
        scopes.push(std::move(row));
    }
    manifest.set("scopes", std::move(scopes));

    // The digest identifies the capture content, not the session: the volatile
    // epoch/revision/uid of the source document stay in the manifest for
    // provenance but are excluded from the digested view, so two sessions that
    // open the same bytes and select the same objects produce the same digest.
    Json digestView = manifest;
    if (Json* sourceView = digestView.findMember("source")) {
        sourceView->erase("uid");
        sourceView->erase("epoch");
        sourceView->erase("revision");
    }
    std::string manifestBytes;
    if (!digestView.canonicalize(manifestBytes)) {
        capture.manifest = Json();
        return rejectWith("ASSEMBLY_CAPTURE_NOT_CANONICAL", "/selection",
                          "the capture manifest is not canonical JSON");
    }
    capture.manifest = std::move(manifest);
    capture.manifestDigest = sha256(manifestBytes);
    capture.ok = true;
    return true;
}

}  // namespace pv
