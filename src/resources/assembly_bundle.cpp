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
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "connectivity_graph.h"
#include "wire_path.h"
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
        if ((wire.has("freehand") && wire["freehand"].type() != Json::Bool) ||
            (wire["freehand"].boolean() && (view == "pcb" || wire["tidy"].boolean() || wire["autorouted"].boolean())))
            issues.add("ASSEMBLY_WIRE_FREEHAND", pointerChild(path, "freehand"));
        for (const char* key : {"from", "to"}) {
            const auto order = std::string(key) + "_order";
            if (!wire.has(order.c_str())) continue;
            const auto& rank = wire[order];
            if (view == "pcb" || wire[key].isNull() || !rank.isNumber() || !(rank.num() >= 1 &&
                rank.num() <= Document::kMaxObjectId && std::floor(rank.num()) == rank.num()))
                issues.add("ASSEMBLY_WIRE_ATTACHMENT_ORDER", pointerChild(path, order));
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

    // Display groups: optional rows, visual z-order only. A capture currently
    // emits an empty array; an authored bundle may group its members. Membership
    // and scopes are separate namespaces, so a group never influences conduction.
    if (assembly.has("groups")) {
        const Json& groups = assembly["groups"];
        if (!groups.isArray()) {
            issues.add("ASSEMBLY_GROUPS", pointerChild(assemblyPath, "groups"));
        } else {
            std::set<std::string> groupIds, groupedParts;
            for (std::size_t i = 0; i < groups.size(); ++i) {
                const Json& group = groups[i];
                const auto path = pointerChild(pointerChild(assemblyPath, "groups"), i);
                const std::string localId = jsonString(group, "local_id");
                if (!logicalId(localId) || !groupIds.insert(localId).second) {
                    issues.add("ASSEMBLY_GROUP", pointerChild(path, "local_id"));
                    continue;
                }
                const Json& members = group["parts"];
                if (!members.isArray() || members.size() < 2) {
                    issues.add("ASSEMBLY_GROUP", pointerChild(path, "parts"));
                    continue;
                }
                for (std::size_t j = 0; j < members.size(); ++j) {
                    const std::string member = members[j].str();
                    if (!pinsByPart.count(member) || !groupedParts.insert(member).second)
                        issues.add("ASSEMBLY_GROUP", pointerChild(pointerChild(path, "parts"), j));
                }
            }
        }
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
            if (supportsFreehand(wire.view) && binding.attachmentOrder > 0)
                row.set(end == 0 ? "from_order" : "to_order", binding.attachmentOrder);
            row.set(end == 0 ? "from" : "to", std::move(out));
        }
        if (wire.view == BB) row.set("color", colorToHex(wire.color));
        if (wire.view == PCB) {
            row.set("width", static_cast<double>(wire.width));
            row.set("layer", wire.layer == TOP ? "top" : "bottom");
        }
        if (wire.freehand && supportsFreehand(wire.view)) row.set("freehand", true);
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

// ---------------------------------------------------------------------------
// Insertion (checkpoint B)
// ---------------------------------------------------------------------------

namespace {

int normQuarter(int quarterTurns) { return ((quarterTurns % 4) + 4) % 4; }

int viewIndexFromKey(const std::string& key) {
    for (int v = 0; v < NUM_VIEWS; ++v)
        if (key == viewKey(v)) return v;
    return -1;
}

bool readPoint2(const Json& value, Vec2& out) {
    if (!value.isArray() || value.size() != 2 || !value[std::size_t{0}].isNumber() ||
        !value[std::size_t{1}].isNumber())
        return false;
    out = Vec2(value[std::size_t{0}].f(), value[std::size_t{1}].f());
    return true;
}

bool readPose(const Json& pose, Xform& out, bool& hidden) {
    Vec2 at;
    if (!readPoint2(pose["at"], at)) return false;
    const Json& rotation = pose["rotation"];
    if (!rotation.exactSafeInteger() || rotation.num() < 0 || rotation.num() > 270 ||
        std::fmod(rotation.num(), 90) != 0)
        return false;
    out.pos = at;
    out.rot = static_cast<int>(rotation.num() / 90);
    out.flip = pose["flip"].boolean();
    hidden = pose["hidden"].boolean();
    return true;
}

bool readNetScopeJson(const Json& value, NetScope& out) {
    if (!value.isObject()) return false;
    if (value["kind"].str() == "global" && value.size() == 1) {
        out = NetScope{};
        return true;
    }
    const std::string id = value["id"].str();
    if (value["kind"].str() == "local" && value.size() == 2 && logicalId(id)) {
        out = NetScope{id};
        return true;
    }
    return false;
}

// Exact-coordinate lookup with a 10 mil cell: the 3x3 neighbourhood of a query
// always covers every point within the 15 mil pin-contact radius.
class PointIndex {
public:
    void add(Vec2 point, int value) { cells_[cellKey(point)].push_back(value); }

    template <class Fn>
    void near(Vec2 point, float radius, Fn fn) const {
        const long long x0 = cellCoord(point.x - radius), x1 = cellCoord(point.x + radius);
        const long long y0 = cellCoord(point.y - radius), y1 = cellCoord(point.y + radius);
        for (long long x = x0; x <= x1; ++x) {
            for (long long y = y0; y <= y1; ++y) {
                auto found = cells_.find({x, y});
                if (found == cells_.end()) continue;
                for (int value : found->second) fn(value);
            }
        }
    }

    bool empty() const { return cells_.empty(); }

private:
    static constexpr float kCell = 10.f;
    static long long cellCoord(float value) { return static_cast<long long>(std::floor(value / kCell)); }
    static std::pair<long long, long long> cellKey(Vec2 point) {
        return {cellCoord(point.x), cellCoord(point.y)};
    }
    std::map<std::pair<long long, long long>, std::vector<int>> cells_;
};

struct HostPinRecord {
    int part = 0;
    int pin = 0;
    int view = 0;
    Vec2 at;
    bool support = false;  // board / breadboard pin: a socket, not an occupant
};

struct HostWireEndRecord {
    int wire = 0;
    int end = 0;
    Vec2 at;
};

struct HostMaps {
    std::vector<HostPinRecord> pins;
    std::vector<HostWireEndRecord> wireEnds;
    PointIndex pinIndex[NUM_VIEWS];
    PointIndex wireEndIndex[NUM_VIEWS];
};

void collectHostMaps(const Document& document, HostMaps& maps) {
    for (const PartInst& part : document.parts) {
        if (!part.def) continue;
        const bool support = part.def->isBoard || part.def->isBreadboard;
        for (int v = 0; v < NUM_VIEWS; ++v) {
            if (!part.inView(v)) continue;
            for (int pin = 0; pin < static_cast<int>(part.def->pins.size()); ++pin) {
                HostPinRecord record;
                record.part = part.id;
                record.pin = pin;
                record.view = v;
                record.at = part.pinPos(pin, v);
                record.support = support;
                maps.pinIndex[v].add(record.at, static_cast<int>(maps.pins.size()));
                maps.pins.push_back(record);
            }
        }
    }
    for (const Wire& wire : document.wires) {
        if (wire.pts.size() < 2) continue;
        for (int end = 0; end < 2; ++end) {
            HostWireEndRecord record;
            record.wire = wire.id;
            record.end = end;
            record.at = end == 0 ? wire.pts.front() : wire.pts.back();
            maps.wireEndIndex[wire.view].add(record.at, static_cast<int>(maps.wireEnds.size()));
            maps.wireEnds.push_back(record);
        }
    }
}

// The host breadboard's socket lattice (100 mil pitch) may be phase-shifted by
// the board instance's own placement, so the phase is derived from the host's
// support pins instead of assuming the world origin.
struct HostGrid {
    bool known = false;
    bool ambiguous = false;
    Vec2 phase;
};

HostGrid hostBreadboardGrid(const HostMaps& maps) {
    HostGrid grid;
    std::vector<Vec2> phases;
    for (const HostPinRecord& pin : maps.pins) {
        if (!pin.support || pin.view != BB) continue;
        Vec2 phase(std::fmod(pin.at.x, kTemplatePitchMil), std::fmod(pin.at.y, kTemplatePitchMil));
        if (phase.x < 0) phase.x += kTemplatePitchMil;
        if (phase.y < 0) phase.y += kTemplatePitchMil;
        bool seen = false;
        for (const Vec2& existing : phases)
            if (dist(existing, phase) <= .01f) seen = true;
        if (!seen) phases.push_back(phase);
        if (phases.size() > 1) {
            grid.ambiguous = true;
            return grid;
        }
    }
    if (phases.size() == 1) {
        grid.known = true;
        grid.phase = phases.front();
    }
    return grid;
}

// X_world = T_outer ∘ T_inner with the documented order flip → quarter-turn →
// translation, per view.
Xform composeXform(const Xform& outer, Vec2 origin, const Xform& inner) {
    Xform out;
    out.flip = outer.flip != inner.flip;
    out.rot = normQuarter(outer.rot + (outer.flip ? -inner.rot : inner.rot));
    out.pos = outer.pos + outer.dir(inner.pos - origin);
    return out;
}

struct BundlePartRow {
    std::string localId;
    DefinitionRef ref;
    Props props;
    std::string label, code;
    bool hasScope = false;
    NetScope scope;
    Xform bundlePose[NUM_VIEWS];
    Xform worldPose[NUM_VIEWS];
    bool placed[NUM_VIEWS] = {false, false, false};
    bool hidden[NUM_VIEWS] = {false, false, false};
    ResourceSnapshot definition;
    PartDefPtr def;
    int id = 0;
};

struct BundleWireRow {
    std::string localId;
    int view = BB;
    std::vector<Vec2> points;
    bool hasFrom = false, hasTo = false;
    Json from, to;
    uint32_t color = rgba(65, 140, 225);
    float width = 24;
    int layer = TOP;
    bool autorouted = false, tidy = false, freehand = false;
    int order[2]{};
    int id = 0;
};

struct BundleJunctionRow {
    std::string localId;
    int view = BB;
    Vec2 at;
    unsigned layers = 0;
    bool via = false;
    int id = 0;
};

struct BundleNoteRow {
    std::string localId;
    int view = BB;
    Vec2 pos, size;
    std::string text;
    float textSize = kNoteTextSize;
    bool hidden = false;
    int layer = 0;
    int id = 0;
};

struct BundleAnnoRow {
    std::string localId;
    int view = BB;
    Anno anno;
    int id = 0;
};

struct BundlePortRow {
    std::string localId;
    std::string name;
    std::string bindingKind;  // "pin" | "wire_end"
    int part = 0;
    std::string pin;
    int wire = 0;
    int end = 0;
    int id = 0;
};

struct BundleGroupRow {
    std::string localId;
    std::vector<std::string> parts;
    int id = 0;
};

struct BundleNamedNetRow {
    std::string part;
    std::string pin;
    std::string name;
    NetScope scope;
};

// One explicit port binding resolved against the base document and, after ID
// allocation, against the inserted objects.
struct ResolvedPortTarget {
    std::string port;
    bool wirePort = false;   // the bundle port binds a wire end
    int view = -1;
    // Host target.
    bool hostIsPin = false;
    int hostPart = 0;
    int hostPin = 0;
    int hostWire = 0;
    int hostEnd = 0;
    // Present when the target wire end is itself attached to a pin/junction.
    bool targetPinAttached = false;
    int targetAttachedPart = 0;
    int targetAttachedPin = 0;
    int targetJunction = 0;
};

bool makeResultCode(AssemblyInsertResult& result, ResourceIssues& issues, const char* fallback) {
    result.ok = false;
    result.code = issues.report().issues.empty() ? fallback : issues.report().issues.front().code;
    return false;
}

}  // namespace

bool makeAssemblyBundle(const AssemblyCapture& capture, AssemblyBundle& out) {
    out = AssemblyBundle{};
    if (!capture.ok || !capture.bundle.isObject() || capture.ref.kind != ResourceKind::AssemblyBundle)
        return false;
    out.ref = capture.ref;
    out.document = capture.bundle;
    out.canonical = capture.canonical;
    return true;
}

bool readAssemblyBundle(const Json& document, AssemblyBundle& out, ResourceIssues& issues) {
    out = AssemblyBundle{};
    Json payload = document;
    if (document.isObject() && document.has("document")) {
        if (!document["document"].isObject()) {
            issues.add("ASSEMBLY_BUNDLE_INVALID", "/document");
            return false;
        }
        payload = document["document"];
    }
    ResourceIssues local;
    const ValidatedInput validated = validateResource(payload, local, assemblyBundleValidationOptions());
    if (!validated.root) {
        auto report = local.report();
        for (const ValidationIssue& issue : report.issues) issues.add(issue.code, issue.jsonPointer, issue.message);
        if (report.issues.empty()) issues.add("ASSEMBLY_BUNDLE_INVALID", "/assembly");
        return false;
    }
    if (validated.root->ref().kind != ResourceKind::AssemblyBundle) {
        issues.add("ASSEMBLY_BUNDLE_KIND", "/kind");
        return false;
    }
    if (document.isObject() && document.has("ref")) {
        DefinitionRef claimed;
        if (!readDefinitionRef(document["ref"], claimed) || !(claimed == validated.root->ref())) {
            issues.add("ASSEMBLY_BUNDLE_IDENTITY", "/ref");
            return false;
        }
    }
    out.ref = validated.root->ref();
    out.document = validated.root->projection();
    out.canonical = validated.root->canonicalBytes();
    return true;
}

bool buildAssemblyInsertion(const Document& base, const AssemblyBundle& bundle,
                            const AssemblyInsertOptions& options, Document& candidate,
                            AssemblyInsertResult& result, ResourceIssues& issues) {
    result = AssemblyInsertResult{};
    result.bundle = bundle.ref;
    result.before = base.liveRevision();

    auto fail = [&](const std::string& code, const std::string& pointer,
                    const std::string& message = std::string()) {
        result.ok = false;
        result.code = code;
        issues.add(code, pointer, message);
        return false;
    };
    auto warn = [&](std::string message) { result.warnings.push_back(std::move(message)); };

    if (!bundle.valid()) return fail("ASSEMBLY_BUNDLE_INVALID", "/bundle", "not a validated assembly bundle");

    // ---- 1. Validate the bundle and its exact definition closure -----------
    ResourceIssues bundleIssues;
    const ValidatedInput validated = validateResource(bundle.document, bundleIssues, assemblyBundleValidationOptions());
    if (!validated.root) {
        auto report = bundleIssues.report();
        for (const ValidationIssue& issue : report.issues) issues.add(issue.code, issue.jsonPointer, issue.message);
        return makeResultCode(result, issues, "ASSEMBLY_BUNDLE_INVALID");
    }
    if (validated.root->ref().kind != ResourceKind::AssemblyBundle)
        return fail("ASSEMBLY_BUNDLE_KIND", "/kind", "the payload is not an assembly bundle");
    if (!(validated.root->ref() == bundle.ref))
        return fail("ASSEMBLY_BUNDLE_IDENTITY", "/meta/id", "the bundle bytes no longer match their reference");

    const Json& bundleDocument = validated.root->projection();
    const Json& assembly = bundleDocument["assembly"];
    std::map<DefinitionRef, ResourceSnapshot> definitions;
    DocumentResources allDefinitions;
    for (const ResourceSnapshot& dependency : validated.dependencies) {
        definitions.emplace(dependency->ref(), dependency);
        allDefinitions.add(dependency);
    }

    // ---- 2. Bundle origins and per-view transforms -------------------------
    Vec2 bundleOrigin[NUM_VIEWS];
    const Json& origins = assembly["origins"];
    if (origins.isObject()) {
        for (const auto& origin : origins.members()) {
            const int view = viewIndexFromKey(origin.first);
            if (view < 0) continue;
            Vec2 point;
            if (!readPoint2(origin.second, point))
                return fail("ASSEMBLY_ORIGINS", pointerChild("/assembly/origins", origin.first));
            bundleOrigin[view] = point;
        }
    }

    Xform viewPose[NUM_VIEWS];
    bool derivedTranslation[NUM_VIEWS] = {false, false, false};
    for (int view = 0; view < NUM_VIEWS; ++view) {
        const AssemblyViewTransform& transform = options.view[view];
        if (transform.rotation % 90 != 0 || transform.rotation < -360 || transform.rotation > 360)
            return fail("ASSEMBLY_VIEW_ROTATION", pointerChild("/views", viewKey(view)),
                        "the view rotation must be a multiple of 90 degrees");
        viewPose[view].pos = transform.anchor;
        viewPose[view].rot = normQuarter(transform.rotation / 90);
        viewPose[view].flip = transform.flip;
    }
    const HostMaps hostMaps = [&] {
        HostMaps maps;
        collectHostMaps(base, maps);
        return maps;
    }();
    if (options.snapBreadboardToHostGrid) {
        const HostGrid grid = hostBreadboardGrid(hostMaps);
        if (grid.ambiguous) {
            // Several host boards with different phases: the socket grid is not
            // well defined. An explicit anchor is the caller's decision; without
            // one the exact landing cannot be promised.
            if (options.requireExactHostGrid && !options.view[BB].explicitAnchor)
                return fail("ASSEMBLY_HOST_GRID_AMBIGUOUS", "/views/breadboard",
                            "the host boards do not share one 100 mil socket lattice");
            warn("host boards disagree about the socket lattice; the explicit breadboard anchor is used as-is");
        } else {
            const Vec2 phase = grid.known ? grid.phase : Vec2(0, 0);
            const Vec2 snapped = phase + snapv(viewPose[BB].pos - phase, kTemplatePitchMil);
            if (dist(snapped, viewPose[BB].pos) > .01f) {
                warn(grid.known ? "breadboard anchor snapped to the host board's socket lattice"
                                : "breadboard anchor snapped to the 100 mil lattice");
                viewPose[BB].pos = snapped;
            }
        }
    }

    // ---- 3. Read the bundle rows ------------------------------------------
    std::vector<BundlePartRow> parts;
    std::map<std::string, std::size_t> partByLocalId;
    const Json& partRows = assembly["parts"];
    parts.reserve(partRows.size());
    for (std::size_t i = 0; i < partRows.size(); ++i) {
        const Json& row = partRows[i];
        const auto path = pointerChild("/assembly/parts", i);
        BundlePartRow part;
        part.localId = row["local_id"].str();
        if (!readDefinitionRef(row["definition"], part.ref))
            return fail("ASSEMBLY_BUNDLE_DEFINITION", pointerChild(path, "definition"));
        auto found = definitions.find(part.ref);
        if (found == definitions.end())
            return fail("ASSEMBLY_BUNDLE_DEFINITION_UNRESOLVED", pointerChild(path, "definition"),
                        "the bundle closure does not carry this definition");
        part.definition = found->second;
        const DocumentDefinition* resolved = allDefinitions.resolve(part.ref);
        if (!resolved || !resolved->part())
            return fail("ASSEMBLY_BUNDLE_DEFINITION_UNRESOLVED", pointerChild(path, "definition"));
        part.def = resolved->part();
        for (const auto& property : row["properties"].members())
            part.props[property.first] = property.second.str();
        part.label = row["label"].str();
        part.code = row["code"].str();
        if (row.has("net_scope")) {
            if (!readNetScopeJson(row["net_scope"], part.scope))
                return fail("ASSEMBLY_PART_NET_SCOPE", pointerChild(path, "net_scope"));
            part.hasScope = true;
        }
        const Json& placement = row["placement"];
        for (int view = 0; view < NUM_VIEWS; ++view) {
            if (!part.def->inView(view)) continue;
            const std::string key = viewKey(view);
            if (!placement.has(key.c_str()))
                return fail("ASSEMBLY_INSERT_PLACEMENT_MISSING", pointerChild(path, "placement"),
                            "the bundle omits the " + key + " placement of this definition");
            bool hidden = false;
            if (!readPose(placement[key.c_str()], part.bundlePose[view], hidden))
                return fail("ASSEMBLY_INSERT_PLACEMENT_INVALID", pointerChild(pointerChild(path, "placement"), key));
            part.placed[view] = true;
            part.hidden[view] = hidden;
        }
        partByLocalId.emplace(part.localId, parts.size());
        parts.push_back(std::move(part));
    }

    std::vector<BundleJunctionRow> junctions;
    const Json& junctionRows = assembly["junctions"];
    for (std::size_t i = 0; i < junctionRows.size(); ++i) {
        const Json& row = junctionRows[i];
        const auto path = pointerChild("/assembly/junctions", i);
        BundleJunctionRow junction;
        junction.localId = row["local_id"].str();
        junction.view = viewIndexFromKey(row["view"].str());
        if (junction.view < 0) return fail("ASSEMBLY_JUNCTION_VIEW", pointerChild(path, "view"));
        if (!readPoint2(row["at"], junction.at)) return fail("ASSEMBLY_JUNCTION_POINT", pointerChild(path, "at"));
        for (const Json& layer : row["layers"].items()) {
            if (layer.str() == "top") junction.layers |= 1u;
            else if (layer.str() == "bottom") junction.layers |= 2u;
        }
        junction.via = row["via"].boolean();
        junctions.push_back(std::move(junction));
    }
    std::map<std::string, std::size_t> junctionByLocalId;
    for (std::size_t i = 0; i < junctions.size(); ++i) junctionByLocalId.emplace(junctions[i].localId, i);

    std::vector<BundleWireRow> wires;
    const Json& wireRows = assembly["wires"];
    for (std::size_t i = 0; i < wireRows.size(); ++i) {
        const Json& row = wireRows[i];
        const auto path = pointerChild("/assembly/wires", i);
        BundleWireRow wire;
        wire.localId = row["local_id"].str();
        wire.view = viewIndexFromKey(row["view"].str());
        if (wire.view < 0) return fail("ASSEMBLY_WIRE_VIEW", pointerChild(path, "view"));
        for (const Json& point : row["points"].items()) {
            Vec2 value;
            if (!readPoint2(point, value)) return fail("ASSEMBLY_WIRE_POINT", pointerChild(path, "points"));
            wire.points.push_back(value);
        }
        if (wire.points.size() < 2) return fail("ASSEMBLY_WIRE_POINTS", pointerChild(path, "points"));
        if (row.has("from") && !row["from"].isNull()) {
            wire.hasFrom = true;
            wire.from = row["from"];
        }
        if (row.has("to") && !row["to"].isNull()) {
            wire.hasTo = true;
            wire.to = row["to"];
        }
        wire.color = row.has("color") ? parseColor(row["color"].str(), wire.color) : wire.color;
        wire.width = row.has("width") ? row["width"].f(wire.width) : wire.width;
        const std::string layer = row["layer"].str();
        if (wire.view == PCB && layer == "bottom") wire.layer = BOTTOM;
        wire.autorouted = row["autorouted"].boolean();
        wire.tidy = row["tidy"].boolean();
        wire.freehand = row["freehand"].boolean();
        wire.order[0] = row["from_order"].i();
        wire.order[1] = row["to_order"].i();
        wires.push_back(std::move(wire));
    }
    std::map<std::string, std::size_t> wireByLocalId;
    for (std::size_t i = 0; i < wires.size(); ++i) wireByLocalId.emplace(wires[i].localId, i);

    std::vector<BundleNoteRow> notes;
    for (const Json& row : assembly["notes"].items()) {
        BundleNoteRow note;
        note.localId = row["local_id"].str();
        note.view = viewIndexFromKey(row["view"].str());
        if (note.view < 0) return fail("ASSEMBLY_NOTE_VIEW", "/assembly/notes");
        if (!readPoint2(row["at"], note.pos) || !readPoint2(row["size"], note.size))
            return fail("ASSEMBLY_NOTE_POINT", "/assembly/notes");
        note.text = row["text"].str();
        note.textSize = row.has("textSize") ? row["textSize"].f(kNoteTextSize) : kNoteTextSize;
        note.hidden = row["hidden"].boolean();
        note.layer = row["layer"].i();
        notes.push_back(std::move(note));
    }

    std::vector<BundleAnnoRow> annotations;
    for (const Json& row : assembly["annotations"].items()) {
        BundleAnnoRow annotation;
        annotation.localId = row["local_id"].str();
        annotation.view = viewIndexFromKey(row["view"].str());
        if (annotation.view < 0) return fail("ASSEMBLY_ANNOTATION_VIEW", "/assembly/annotations");
        Json parsed = row;
        parsed.set("id", 1);
        if (!annoFromJson(parsed, &annotation.anno))
            return fail("ASSEMBLY_ANNOTATION_INVALID", "/assembly/annotations");
        annotation.anno.id = 0;
        annotation.anno.view = annotation.view;
        annotations.push_back(std::move(annotation));
    }

    std::map<std::string, ImageBlob> bundleImages;
    const Json& imageRows = assembly["images"];
    for (const auto& image : imageRows.members()) {
        ImageBlob blob;
        blob.mime = image.second["mime"].str();
        blob.bytes = github::base64Decode(image.second["data"].str());
        if (!image.second["w"].exactSafeInteger() || !image.second["h"].exactSafeInteger())
            return fail("ASSEMBLY_IMAGE_SIZE", pointerChild("/assembly/images", image.first));
        blob.w = static_cast<int>(image.second["w"].num());
        blob.h = static_cast<int>(image.second["h"].num());
        const char* sniffed = imageMimeFromBytes(blob.bytes, blob.mime == "image/x-tga" ? "x.tga" : "");
        if (!sniffed || !*sniffed) return fail("ASSEMBLY_IMAGE_CONTENT", pointerChild("/assembly/images", image.first));
        blob.mime = sniffed;
        blob.vector = blob.mime == "image/svg+xml";
        if (blob.bytes.size() > (blob.vector ? kMaxSvgBytes : kMaxImageBytes))
            return fail("ASSEMBLY_IMAGE_CONTENT", pointerChild("/assembly/images", image.first));
        if (imageKey(blob) != image.first)
            return fail("ASSEMBLY_IMAGE_CONTENT", pointerChild("/assembly/images", image.first),
                        "the picture bytes do not match their content key");
        bundleImages.emplace(image.first, std::move(blob));
    }
    for (const BundleAnnoRow& annotation : annotations) {
        if (annotation.anno.kind != AnnoKind::Image) continue;
        if (annotation.anno.image.empty() || !bundleImages.count(annotation.anno.image))
            return fail("ASSEMBLY_IMAGE_UNRESOLVED", "/assembly/annotations",
                        "an image annotation references a picture the bundle does not carry");
    }

    std::vector<BundlePortRow> ports;
    for (const Json& row : assembly["ports"].items()) {
        BundlePortRow port;
        port.localId = row["local_id"].str();
        port.name = row["name"].str();
        const Json& binding = row["binding"];
        port.bindingKind = binding["kind"].str();
        if (port.bindingKind == "pin") {
            port.part = -1;
            auto found = partByLocalId.find(binding["part"].str());
            if (found == partByLocalId.end()) return fail("ASSEMBLY_PORT_BINDING", "/assembly/ports");
            port.part = static_cast<int>(found->second);
            port.pin = binding["pin"].str();
            if (parts[static_cast<std::size_t>(port.part)].def->pinIndex(port.pin) < 0)
                return fail("ASSEMBLY_PORT_BINDING", "/assembly/ports");
        } else {
            auto found = wireByLocalId.find(binding["wire"].str());
            if (found == wireByLocalId.end()) return fail("ASSEMBLY_PORT_BINDING", "/assembly/ports");
            port.wire = static_cast<int>(found->second);
            port.end = binding["end"].i(0);
        }
        ports.push_back(std::move(port));
    }
    std::map<std::string, std::size_t> portByLocalId;
    for (std::size_t i = 0; i < ports.size(); ++i) {
        if (!portByLocalId.emplace(ports[i].localId, i).second)
            return fail("ASSEMBLY_PORT_DUPLICATE", "/assembly/ports");
    }

    std::vector<BundleGroupRow> groups;
    for (const Json& row : assembly["groups"].items()) {
        BundleGroupRow group;
        group.localId = row["local_id"].str();
        for (const Json& member : row["parts"].items()) group.parts.push_back(member.str());
        if (group.parts.size() < 2) return fail("ASSEMBLY_GROUP", "/assembly/groups");
        for (const std::string& member : group.parts)
            if (!partByLocalId.count(member)) return fail("ASSEMBLY_GROUP", "/assembly/groups");
        groups.push_back(std::move(group));
    }

    std::vector<BundleNamedNetRow> namedNets;
    for (const Json& row : assembly["named_nets"].items()) {
        BundleNamedNetRow net;
        net.part = row["part"].str();
        net.pin = row["pin"].str();
        net.name = row["name"].str();
        if (!readNetScopeJson(row["net_scope"], net.scope))
            return fail("ASSEMBLY_NAMED_NET_SCOPE", "/assembly/named_nets");
        if (!partByLocalId.count(net.part)) return fail("ASSEMBLY_NAMED_NET_PIN", "/assembly/named_nets");
        if (parts[partByLocalId[net.part]].def->pinIndex(net.pin) < 0)
            return fail("ASSEMBLY_NAMED_NET_PIN", "/assembly/named_nets");
        namedNets.push_back(std::move(net));
    }

    // ---- 4. Resolve explicit port bindings (and the view translation they fix)
    std::vector<ResolvedPortTarget> targets;
    for (std::size_t i = 0; i < options.portBindings.size(); ++i) {
        const AssemblyPortTarget& request = options.portBindings[i];
        const auto pointer = pointerChild("/port_bindings", i);
        auto foundPort = portByLocalId.find(request.port);
        if (foundPort == portByLocalId.end())
            return fail("ASSEMBLY_PORT_BINDING_PORT", pointer, "no bundle port has local_id " + request.port);
        const BundlePortRow& port = ports[foundPort->second];
        ResolvedPortTarget target;
        target.port = port.localId;
        target.wirePort = port.bindingKind == "wire_end";
        const bool hasHostPin = request.hostPart > 0 || !request.hostPin.empty();
        const bool hasHostWire = request.hostWire > 0;
        if (hasHostPin == hasHostWire)
            return fail("ASSEMBLY_PORT_BINDING_TARGET", pointer,
                        "a port binding names exactly one host pin or host wire end");

        // Bundle-local anchor position in the port's view.
        int anchorView = request.view;
        Vec2 anchorPoint;
        if (!target.wirePort) {
            const BundlePartRow& part = parts[static_cast<std::size_t>(port.part)];
            const int pin = part.def->pinIndex(port.pin);
            int common = -1;
            const PartInst* hostPart = hasHostPin ? base.part(request.hostPart) : nullptr;
            if (hasHostPin && !hostPart)
                return fail("ASSEMBLY_PORT_BINDING_TARGET", pointer, "the host pin's part does not exist");
            for (int view = 0; view < NUM_VIEWS; ++view) {
                if (!part.placed[view]) continue;
                if (hasHostPin && !hostPart->inView(view)) continue;
                if (anchorView >= 0 && view != anchorView) continue;
                common = view;
                break;
            }
            if (common < 0)
                return fail("ASSEMBLY_PORT_BINDING_VIEW", pointer,
                            "the port and the host target share no view");
            anchorView = common;
            anchorPoint = part.bundlePose[anchorView].apply(part.def->pins[static_cast<std::size_t>(pin)].pos[anchorView]);
        } else {
            if (anchorView < 0) anchorView = wires[static_cast<std::size_t>(port.wire)].view;
            if (wires[static_cast<std::size_t>(port.wire)].view != anchorView)
                return fail("ASSEMBLY_PORT_BINDING_VIEW", pointer, "a wire-end port lives in one view");
            const BundleWireRow& wire = wires[static_cast<std::size_t>(port.wire)];
            anchorPoint = port.end == 0 ? wire.points.front() : wire.points.back();
        }
        if (anchorView < 0 || anchorView >= NUM_VIEWS)
            return fail("ASSEMBLY_PORT_BINDING_VIEW", pointer);
        target.view = anchorView;

        // Host target position.
        Vec2 targetPoint;
        if (hasHostPin) {
            const PartInst* hostPart = base.part(request.hostPart);
            if (!hostPart || !hostPart->def)
                return fail("ASSEMBLY_PORT_BINDING_TARGET", pointer, "the host pin's part does not exist");
            const int hostPin = hostPart->def->pinIndex(request.hostPin);
            if (hostPin < 0)
                return fail("ASSEMBLY_PORT_BINDING_TARGET", pointer, "the host pin does not exist");
            if (!hostPart->inView(anchorView))
                return fail("ASSEMBLY_PORT_BINDING_VIEW", pointer, "the host pin is not in this view");
            target.hostIsPin = true;
            target.hostPart = hostPart->id;
            target.hostPin = hostPin;
            targetPoint = hostPart->pinPos(hostPin, anchorView);
        } else {
            const Wire* hostWire = findWire(base, request.hostWire);
            if (!hostWire || hostWire->pts.size() < 2)
                return fail("ASSEMBLY_PORT_BINDING_TARGET", pointer, "the host wire does not exist");
            if (hostWire->view != anchorView)
                return fail("ASSEMBLY_PORT_BINDING_VIEW", pointer, "the host wire end is in another view");
            target.hostWire = hostWire->id;
            target.hostEnd = request.hostEnd == 1 ? 1 : 0;
            targetPoint = target.hostEnd == 0 ? hostWire->pts.front() : hostWire->pts.back();
            const WireEnd& hostEnd = hostWire->ends[target.hostEnd];
            if (hostEnd.attached()) {
                target.targetPinAttached = true;
                target.targetAttachedPart = hostEnd.part;
                target.targetAttachedPin = hostEnd.pin;
            } else if (hostEnd.junction) {
                target.targetJunction = hostEnd.junction;
            }
        }

        if (!target.wirePort) {
            // A pin is rigid: the whole view translation is fixed so the pin lands
            // exactly on the host contact.
            if (hasHostWire && target.targetJunction)
                return fail("ASSEMBLY_PORT_BINDING_TARGET", pointer,
                            "a pin cannot bind to a junction-bound wire end");
            const Vec2 wanted = targetPoint - viewPose[anchorView].dir(anchorPoint - bundleOrigin[anchorView]);
            if (!derivedTranslation[anchorView]) {
                if (options.view[anchorView].explicitAnchor &&
                    dist(viewPose[anchorView].pos, wanted) > .01f)
                    warn(std::string("port binding overrides the explicit ") + viewKey(anchorView) + " anchor");
                viewPose[anchorView].pos = wanted;
                derivedTranslation[anchorView] = true;
            } else {
                const Vec2 current =
                    viewPose[anchorView].pos + viewPose[anchorView].dir(anchorPoint - bundleOrigin[anchorView]);
                if (dist(current, targetPoint) > .01f)
                    return fail("ASSEMBLY_PORT_BINDING_CONFLICT", pointer,
                                "two port bindings in the same view disagree about its translation");
            }
        }
        targets.push_back(std::move(target));
    }

    // ---- 5. Per-view member placement -------------------------------------
    auto placeParts = [&]() {
        for (BundlePartRow& part : parts) {
            for (int view = 0; view < NUM_VIEWS; ++view) {
                if (!part.placed[view]) continue;
                part.worldPose[view] = composeXform(viewPose[view], bundleOrigin[view], part.bundlePose[view]);
            }
        }
    };
    placeParts();

    // Host grid refinement: when the members are within the pin-contact distance
    // of host board sockets but not exactly on them, shift the whole view by the
    // common delta. An inconsistent delta means the internal lattice does not fit
    // the host and is reported instead of silently landing between holes.
    if (!derivedTranslation[BB] && options.snapBreadboardToHostGrid) {
        std::vector<Vec2> deltas;
        for (const BundlePartRow& part : parts) {
            if (!part.placed[BB]) continue;
            for (int pin = 0; pin < static_cast<int>(part.def->pins.size()); ++pin) {
                const Vec2 world = part.worldPose[BB].apply(part.def->pins[static_cast<std::size_t>(pin)].pos[BB]);
                hostMaps.pinIndex[BB].near(world, kPinContactDistance, [&](int index) {
                    const HostPinRecord& host = hostMaps.pins[static_cast<std::size_t>(index)];
                    if (!host.support) return;
                    if (dist(host.at, world) > kPinContactDistance) return;
                    if (dist(host.at, world) <= .01f) return;
                    deltas.push_back(host.at - world);
                });
            }
        }
        if (!deltas.empty()) {
            bool consistent = true;
            for (const Vec2& delta : deltas)
                if (dist(delta, deltas.front()) > .01f) consistent = false;
            if (consistent && len(deltas.front()) <= kPinContactDistance + .01f) {
                if (len(deltas.front()) > .01f) {
                    warn("host contact refinement shifted the breadboard view onto the socket lattice");
                    viewPose[BB].pos += deltas.front();
                    placeParts();
                }
            } else if (options.requireExactHostGrid) {
                return fail("ASSEMBLY_HOST_GRID_UNALIGNED", "/views/breadboard",
                            "the assembly does not fit the host's socket lattice exactly");
            } else {
                warn("host contacts are not exact: the assembly does not fit the host socket lattice");
            }
        }
    }

    // Placement support for the resolved part definitions (a template may forbid
    // a rotation or a mirror; the native file reader rejects it, so insert must
    // too, with a locatable code).
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const BundlePartRow& part = parts[i];
        if (!(part.ref.kind == ResourceKind::Template)) continue;
        const Json& grid = part.definition->projection()["grid"];
        const auto& rotations = grid["rotations"].items();
        for (int view = 0; view < NUM_VIEWS; ++view) {
            if (!part.placed[view]) continue;
            const Xform& pose = part.worldPose[view];
            if ((pose.flip && !grid["mirror"].boolean()) ||
                std::none_of(rotations.begin(), rotations.end(),
                             [&](const Json& allowed) { return allowed.i() == pose.rot * 90; }))
                return fail("ASSEMBLY_TEMPLATE_PLACEMENT_UNSUPPORTED",
                            pointerChild(pointerChild("/assembly/parts", i), "placement"),
                            "the composed placement is not one the template supports");
        }
    }

    // ---- 6. Build the candidate -------------------------------------------
    Document next = base;
    std::vector<int> insertedParts, insertedWires, insertedJunctions, insertedNotes, insertedAnnotations,
        insertedPorts;
    std::map<std::string, int> newPartId, newWireId, newJunctionId, newNoteId, newAnnoId, newPortId, newGroupId;
    std::vector<std::string> ownedScopes;

    // Fresh local scopes: every insertion gets its own ids, so two insertions can
    // never short through CLK/GND by name.
    std::set<std::string> usedScopes;
    for (const PartInst& part : base.parts)
        if (!part.netScope.global()) usedScopes.insert(part.netScope.localId);
    for (const NetLabel& label : base.netLabels)
        if (!label.scope.global()) usedScopes.insert(label.scope.localId);
    for (const AssemblyInstance& instance : base.assemblyInstances)
        for (const std::string& scope : instance.scopeIds) usedScopes.insert(scope);
    std::string scopePrefix;
    for (int serial = 1;; ++serial) {
        const std::string candidate = "asm" + std::to_string(serial);
        bool clash = false;
        for (const std::string& used : usedScopes)
            if (used.rfind(candidate + "_", 0) == 0) {
                clash = true;
                break;
            }
        if (!clash) {
            scopePrefix = candidate;
            break;
        }
    }
    int scopeSerial = 0;
    std::map<std::string, NetScope> mappedScopes;
    auto mappedScope = [&](const NetScope& scope) -> NetScope {
        const std::string key = scope.global() ? std::string("\x01global") : scope.localId;
        auto found = mappedScopes.find(key);
        if (found != mappedScopes.end()) return found->second;
        NetScope mapped;
        if (scope.global() && options.globalNamedNets == AssemblyGlobalNamedNets::KeepGlobal) {
            mapped = NetScope{};
        } else {
            mapped = NetScope{scopePrefix + "_s" + std::to_string(++scopeSerial)};
            ownedScopes.push_back(mapped.localId);
        }
        mappedScopes.emplace(key, mapped);
        return mapped;
    };

    auto newId = [&](const char* pointer) -> int {
        try {
            return next.newId();
        } catch (...) {
            return 0;
        }
    };

    try {
        // Groups first: their ids are independent of object ids.
        for (BundleGroupRow& group : groups) {
            int id = 0;
            try {
                id = next.newGroupId();
            } catch (...) {
                id = 0;
            }
            if (id <= 0)
                return fail("ASSEMBLY_OBJECT_ID_EXHAUSTED", "/assembly/groups", "no group id is available");
            group.id = id;
            newGroupId.emplace(group.localId, id);
            AssemblyInsertedObject record;
            record.kind = "group";
            record.localId = group.localId;
            record.id = id;
            result.objects.push_back(std::move(record));
        }

        for (std::size_t i = 0; i < parts.size(); ++i) {
            BundlePartRow& bundlePart = parts[i];
            PartInst part;
            part.id = newId("/assembly/parts");
            if (part.id <= 0)
                return fail("ASSEMBLY_OBJECT_ID_EXHAUSTED", "/assembly/parts", "no object id is available");
            bundlePart.id = part.id;
            newPartId.emplace(bundlePart.localId, part.id);
            part.label = bundlePart.label;
            part.props = bundlePart.props;
            part.code = bundlePart.code;
            const DocumentDefinition* resolved = allDefinitions.resolve(bundlePart.ref);
            if (!resolved || !part.bindDefinition(*resolved))
                return fail("ASSEMBLY_BUNDLE_DEFINITION_UNRESOLVED", "/assembly/parts");
            for (int view = 0; view < NUM_VIEWS; ++view) {
                if (!bundlePart.placed[view]) continue;
                part.place[view] = bundlePart.worldPose[view];
                if (bundlePart.hidden[view]) part.hidden |= 1u << view;
            }
            if (bundlePart.hasScope) part.netScope = mappedScope(bundlePart.scope);
            next.parts.push_back(part);
            insertedParts.push_back(part.id);
            AssemblyInsertedObject record;
            record.kind = "part";
            record.localId = bundlePart.localId;
            record.id = part.id;
            record.label = bundlePart.label;
            result.objects.push_back(std::move(record));
        }

        for (BundleJunctionRow& bundleJunction : junctions) {
            Junction junction;
            junction.id = newId("/assembly/junctions");
            if (junction.id <= 0)
                return fail("ASSEMBLY_OBJECT_ID_EXHAUSTED", "/assembly/junctions", "no object id is available");
            bundleJunction.id = junction.id;
            newJunctionId.emplace(bundleJunction.localId, junction.id);
            junction.view = bundleJunction.view;
            junction.at = viewPose[junction.view].pos +
                          viewPose[junction.view].dir(bundleJunction.at - bundleOrigin[junction.view]);
            junction.layers = bundleJunction.layers;
            next.junctions.push_back(junction);
            insertedJunctions.push_back(junction.id);
            AssemblyInsertedObject record;
            record.kind = "junction";
            record.localId = bundleJunction.localId;
            record.id = junction.id;
            record.view = viewKey(junction.view);
            result.objects.push_back(std::move(record));
        }

        for (BundleWireRow& bundleWire : wires) {
            Wire wire;
            wire.id = newId("/assembly/wires");
            if (wire.id <= 0)
                return fail("ASSEMBLY_OBJECT_ID_EXHAUSTED", "/assembly/wires", "no object id is available");
            bundleWire.id = wire.id;
            newWireId.emplace(bundleWire.localId, wire.id);
            wire.view = bundleWire.view;
            for (const Vec2& point : bundleWire.points)
                wire.pts.push_back(viewPose[wire.view].pos + viewPose[wire.view].dir(point - bundleOrigin[wire.view]));
            wire.color = bundleWire.color;
            wire.width = bundleWire.width;
            wire.layer = bundleWire.layer;
            wire.autorouted = bundleWire.autorouted;
            wire.tidy = bundleWire.tidy;
            wire.freehand = bundleWire.freehand;
            for (int end = 0; end < 2; ++end) wire.ends[end].attachmentOrder = bundleWire.order[end];
            auto bindEnd = [&](const Json& binding, WireEnd& end, const std::string& pointer) -> bool {
                const std::string kind = binding["kind"].str();
                if (kind == "pin") {
                    auto found = newPartId.find(binding["part"].str());
                    if (found == newPartId.end())
                        return fail("ASSEMBLY_INSERT_WIRE_BINDING", pointer, "the bound part is not in the bundle");
                    const PartInst* owner = next.part(found->second);
                    const int pin = owner && owner->def ? owner->def->pinIndex(binding["pin"].str()) : -1;
                    if (pin < 0) return fail("ASSEMBLY_INSERT_WIRE_BINDING", pointer, "the bound pin does not exist");
                    if (!owner->inView(wire.view))
                        return fail("ASSEMBLY_INSERT_WIRE_BINDING", pointer,
                                    "the bound pin is not visible in the wire's view");
                    end.part = owner->id;
                    end.pin = pin;
                    return true;
                }
                if (kind == "junction") {
                    auto found = newJunctionId.find(binding["junction"].str());
                    if (found == newJunctionId.end())
                        return fail("ASSEMBLY_INSERT_WIRE_BINDING", pointer, "the bound junction is not in the bundle");
                    end.junction = found->second;
                    return true;
                }
                return fail("ASSEMBLY_INSERT_WIRE_BINDING", pointer, "unknown wire binding kind");
            };
            if (bundleWire.hasFrom && !bindEnd(bundleWire.from, wire.ends[0], "/assembly/wires/from")) return false;
            if (bundleWire.hasTo && !bindEnd(bundleWire.to, wire.ends[1], "/assembly/wires/to")) return false;
            next.wires.push_back(wire);
            insertedWires.push_back(wire.id);
            AssemblyInsertedObject record;
            record.kind = "wire";
            record.localId = bundleWire.localId;
            record.id = wire.id;
            record.view = viewKey(wire.view);
            result.objects.push_back(std::move(record));
        }

        // Explicit wire-end port bindings attach the inserted end to the host
        // conductor; pin ports were already placed exactly onto their target.
        for (const ResolvedPortTarget& target : targets) {
            if (!target.wirePort) continue;
            auto foundPort = portByLocalId.find(target.port);
            if (foundPort == portByLocalId.end()) continue;
            const BundlePortRow& port = ports[foundPort->second];
            auto foundWire = newWireId.find(wires[static_cast<std::size_t>(port.wire)].localId);
            if (foundWire == newWireId.end())
                return fail("ASSEMBLY_INSERT_INTERNAL", "/assembly/ports", "the port's wire disappeared");
            Wire* wire = next.wire(foundWire->second);
            if (!wire) return fail("ASSEMBLY_INSERT_INTERNAL", "/assembly/ports", "the inserted wire disappeared");
            const int end = port.end == 1 ? 1 : 0;
            if (target.hostIsPin) {
                wire->ends[end] = WireEnd{target.hostPart, target.hostPin};
            } else if (target.targetPinAttached) {
                wire->ends[end] = WireEnd{target.targetAttachedPart, target.targetAttachedPin};
            } else if (target.targetJunction) {
                wire->ends[end].junction = target.targetJunction;
            } else {
                // Free wire end: exact endpoint coincidence is the connection rule.
                Vec2& point = end == 0 ? wire->pts.front() : wire->pts.back();
                point = target.hostWire > 0 ? [&] {
                    const Wire* hostWire = next.wire(target.hostWire);
                    if (!hostWire) return point;
                    return target.hostEnd == 0 ? hostWire->pts.front() : hostWire->pts.back();
                }()
                                         : point;
            }
            markWireAttached(next, *wire, end);
        }
        next.syncWireEnds();

        for (BundleNoteRow& bundleNote : notes) {
            Note note;
            note.id = newId("/assembly/notes");
            if (note.id <= 0)
                return fail("ASSEMBLY_OBJECT_ID_EXHAUSTED", "/assembly/notes", "no object id is available");
            bundleNote.id = note.id;
            note.view = bundleNote.view;
            const Vec2 a = viewPose[note.view].pos + viewPose[note.view].dir(bundleNote.pos - bundleOrigin[note.view]);
            const Vec2 b = viewPose[note.view].pos +
                           viewPose[note.view].dir(bundleNote.pos + bundleNote.size - bundleOrigin[note.view]);
            note.pos = Vec2(std::min(a.x, b.x), std::min(a.y, b.y));
            note.size = Vec2(std::fabs(a.x - b.x), std::fabs(a.y - b.y));
            note.text = bundleNote.text;
            note.textSize = bundleNote.textSize;
            note.hidden = bundleNote.hidden;
            note.layer = bundleNote.layer;
            next.notes.push_back(note);
            insertedNotes.push_back(note.id);
            AssemblyInsertedObject record;
            record.kind = "note";
            record.localId = bundleNote.localId;
            record.id = note.id;
            record.view = viewKey(note.view);
            result.objects.push_back(std::move(record));
        }

        for (const auto& image : bundleImages) next.addImage(image.second);

        for (BundleAnnoRow& bundleAnno : annotations) {
            Anno anno = bundleAnno.anno;
            anno.id = newId("/assembly/annotations");
            if (anno.id <= 0)
                return fail("ASSEMBLY_OBJECT_ID_EXHAUSTED", "/assembly/annotations", "no object id is available");
            bundleAnno.id = anno.id;
            const Xform& pose = viewPose[anno.view];
            auto tx = [&](Vec2 point) { return pose.pos + pose.dir(point - bundleOrigin[anno.view]); };
            if (anno.kind == AnnoKind::Text) {
                anno.a = tx(anno.a);  // text stays upright; its b is a size
            } else if (anno.kind == AnnoKind::Image) {
                if (pose.flip)
                    return fail("ASSEMBLY_ANNOTATION_MIRROR_UNSUPPORTED", "/assembly/annotations",
                                "a mirrored picture annotation has no native representation");
                // b is a size and `rotation` turns the box about its centre, so the
                // centre is the rigid point; the unrotated origin is rebuilt from it.
                const Vec2 centre = anno.a + anno.b / 2.f;
                const Vec2 newCentre = tx(centre);
                anno.a = newCentre - anno.b / 2.f;
                float rotation = std::fmod(anno.rotation + normQuarter(pose.rot) * 90.f, 360.f);
                if (rotation < 0) rotation += 360.f;
                anno.rotation = rotation;
            } else {
                anno.a = tx(anno.a);
                anno.b = tx(anno.b);
            }
            next.annos.push_back(anno);
            insertedAnnotations.push_back(anno.id);
            AssemblyInsertedObject record;
            record.kind = "annotation";
            record.localId = bundleAnno.localId;
            record.id = anno.id;
            record.view = viewKey(anno.view);
            result.objects.push_back(std::move(record));
        }

        for (BundlePortRow& bundlePort : ports) {
            DocumentPort port;
            port.id = newId("/assembly/ports");
            if (port.id <= 0)
                return fail("ASSEMBLY_OBJECT_ID_EXHAUSTED", "/assembly/ports", "no object id is available");
            bundlePort.id = port.id;
            newPortId.emplace(bundlePort.localId, port.id);
            port.name = bundlePort.name;
            if (bundlePort.bindingKind == "pin") {
                const BundlePartRow& boundPart = parts[static_cast<std::size_t>(bundlePort.part)];
                port.pin.part = newPartId[boundPart.localId];
                const PartInst* owner = next.part(port.pin.part);
                port.pin.pin = owner && owner->def ? owner->def->pinIndex(bundlePort.pin) : -1;
                if (port.pin.part <= 0 || port.pin.pin < 0)
                    return fail("ASSEMBLY_PORT_BINDING", "/assembly/ports");
            } else {
                port.wire = newWireId[wires[static_cast<std::size_t>(bundlePort.wire)].localId];
                port.end = bundlePort.end == 1 ? 1 : 0;
                if (port.wire <= 0) return fail("ASSEMBLY_PORT_BINDING", "/assembly/ports");
            }
            next.ports.push_back(port);
            insertedPorts.push_back(port.id);
            AssemblyInsertedObject record;
            record.kind = "port";
            record.localId = bundlePort.localId;
            record.id = port.id;
            result.objects.push_back(std::move(record));
        }

        for (const BundleNamedNetRow& namedNet : namedNets) {
            auto foundPart = newPartId.find(namedNet.part);
            if (foundPart == newPartId.end())
                return fail("ASSEMBLY_NAMED_NET_PIN", "/assembly/named_nets");
            const PartInst* owner = next.part(foundPart->second);
            const int pin = owner && owner->def ? owner->def->pinIndex(namedNet.pin) : -1;
            if (pin < 0) return fail("ASSEMBLY_NAMED_NET_PIN", "/assembly/named_nets");
            for (const NetLabel& existing : next.netLabels)
                if (existing.part == owner->id && existing.pin == pin)
                    return fail("ASSEMBLY_NAMED_NET_DUPLICATE", "/assembly/named_nets",
                                "two names bind the same pin");
            NetLabel label;
            label.part = owner->id;
            label.pin = pin;
            label.name = namedNet.name;
            label.scope = mappedScope(namedNet.scope);
            next.netLabels.push_back(label);
        }

        for (const BundleGroupRow& group : groups) {
            auto foundGroup = newGroupId.find(group.localId);
            if (foundGroup == newGroupId.end()) continue;
            for (const std::string& member : group.parts) {
                auto foundPart = newPartId.find(member);
                if (foundPart == newPartId.end()) continue;
                PartInst* part = next.part(foundPart->second);
                if (part) part->group = foundGroup->second;
            }
        }

        int instanceId = 1;
        for (const AssemblyInstance& existing : base.assemblyInstances)
            instanceId = std::max(instanceId, existing.id + 1);
        if (instanceId >= Document::kMaxObjectId)
            return fail("ASSEMBLY_OBJECT_ID_EXHAUSTED", "/assembly_instances");
        AssemblyInstance instance;
        instance.id = instanceId;
        for (int id : insertedParts) instance.members[AssemblyInstance::Parts].push_back(id);
        for (int id : insertedWires) instance.members[AssemblyInstance::Wires].push_back(id);
        for (int id : insertedNotes) instance.members[AssemblyInstance::Notes].push_back(id);
        for (int id : insertedAnnotations) instance.members[AssemblyInstance::Annotations].push_back(id);
        for (int id : insertedJunctions) instance.members[AssemblyInstance::Junctions].push_back(id);
        for (int id : insertedPorts) instance.members[AssemblyInstance::Ports].push_back(id);
        instance.scopeIds = ownedScopes;
        next.assemblyInstances.push_back(std::move(instance));
        result.assemblyInstanceId = instanceId;
    } catch (const std::overflow_error&) {
        return fail("ASSEMBLY_OBJECT_ID_EXHAUSTED", "/assembly");
    } catch (const std::exception& error) {
        return fail("ASSEMBLY_INSERT_UNREPRESENTABLE", "/assembly", error.what());
    }

    // ---- 7. Occupied holes and unintended host contacts --------------------
    std::set<std::string> plannedContacts;
    auto plannedKey = [](const std::string& inserted, const std::string& host) { return inserted + ">" + host; };
    for (const ResolvedPortTarget& target : targets) {
        if (target.wirePort) {
            const BundlePortRow& port = ports[portByLocalId[target.port]];
            auto found = newWireId.find(wires[static_cast<std::size_t>(port.wire)].localId);
            if (found == newWireId.end()) continue;
            if (target.hostIsPin)
                plannedContacts.insert(plannedKey("W" + std::to_string(found->second),
                                                  "P" + std::to_string(target.hostPart) + ":" +
                                                      std::to_string(target.hostPin)));
            if (target.targetPinAttached)
                plannedContacts.insert(plannedKey("W" + std::to_string(found->second),
                                                  "P" + std::to_string(target.targetAttachedPart) + ":" +
                                                      std::to_string(target.targetAttachedPin)));
            if (target.hostWire > 0)
                plannedContacts.insert(plannedKey("W" + std::to_string(found->second),
                                                  "W" + std::to_string(target.hostWire)));
        } else {
            auto found = newPartId.find(parts[static_cast<std::size_t>(ports[portByLocalId[target.port]].part)].localId);
            if (found == newPartId.end()) continue;
            const int pin = ports[portByLocalId[target.port]].bindingKind == "pin"
                                ? next.part(found->second)->def->pinIndex(ports[portByLocalId[target.port]].pin)
                                : -1;
            if (pin < 0) continue;
            const std::string insertedRef = "P" + std::to_string(found->second) + ":" + std::to_string(pin);
            if (target.hostIsPin)
                plannedContacts.insert(plannedKey(insertedRef, "P" + std::to_string(target.hostPart) + ":" +
                                                                  std::to_string(target.hostPin)));
            if (target.targetPinAttached)
                plannedContacts.insert(plannedKey(insertedRef, "P" + std::to_string(target.targetAttachedPart) + ":" +
                                                                   std::to_string(target.targetAttachedPin)));
            if (target.hostWire > 0)
                plannedContacts.insert(plannedKey(insertedRef, "W" + std::to_string(target.hostWire)));
        }
    }

    const std::set<int> insertedPartSet(insertedParts.begin(), insertedParts.end());
    const std::set<int> insertedWireSet(insertedWires.begin(), insertedWires.end());

    auto pinLocalRef = [&](const PartInst& part, int pin) {
        const std::string label = part.label.empty() ? "P" + std::to_string(part.id) : part.label;
        const std::string pinId =
            part.def && pin >= 0 && pin < static_cast<int>(part.def->pins.size()) ? part.def->pins[pin].id
                                                                                 : std::to_string(pin);
        return label + "/" + pinId;
    };
    auto insertedLocalRef = [&](const GraphNode& node) -> std::string {
        const PartInst* part = node.kind == GraphNode::Kind::Pin ? next.part(node.part) : nullptr;
        if (part) return pinLocalRef(*part, node.pin);
        return "wire#" + std::to_string(node.wire);
    };
    auto hostLocalRef = [&](const GraphNode& node) -> std::string {
        const PartInst* part = node.kind == GraphNode::Kind::Pin ? next.part(node.part) : nullptr;
        if (part) return pinLocalRef(*part, node.pin);
        return "wire#" + std::to_string(node.wire);
    };
    auto nodeKey = [](const GraphNode& node) {
        return node.kind == GraphNode::Kind::Pin
                   ? "P" + std::to_string(node.part) + ":" + std::to_string(node.pin)
                   : "W" + std::to_string(node.wire);
    };

    for (const PartInst& part : next.parts) {
        if (!insertedPartSet.count(part.id) || !part.def) continue;
        for (int view = 0; view < NUM_VIEWS; ++view) {
            if (!part.inView(view)) continue;
            for (int pin = 0; pin < static_cast<int>(part.def->pins.size()); ++pin) {
                const Vec2 world = part.pinPos(pin, view);
                hostMaps.pinIndex[view].near(world, .01f, [&](int index) {
                    const HostPinRecord& host = hostMaps.pins[static_cast<std::size_t>(index)];
                    if (dist(host.at, world) > .01f) return;
                    const std::string insertedRef =
                        "P" + std::to_string(part.id) + ":" + std::to_string(pin);
                    const std::string hostRef = "P" + std::to_string(host.part) + ":" + std::to_string(host.pin);
                    if (plannedContacts.count(plannedKey(insertedRef, hostRef))) return;
                    if (host.support) {
                        const PartInst* hostPart = next.part(host.part);
                        const bool insertedIsSupport = part.def->isBoard || part.def->isBreadboard;
                        if (insertedIsSupport && hostPart && (hostPart->def->isBoard || hostPart->def->isBreadboard)) {
                            result.code = "ASSEMBLY_HOST_HOLE_OCCUPIED";
                            issues.add("ASSEMBLY_HOST_HOLE_OCCUPIED", "/views/" + std::string(viewKey(view)),
                                       "another board already occupies this hole");
                            result.ok = false;
                            return;
                        }
                        return;  // an empty socket: intended support contact
                    }
                    result.code = "ASSEMBLY_HOST_HOLE_OCCUPIED";
                    issues.add("ASSEMBLY_HOST_HOLE_OCCUPIED", "/views/" + std::string(viewKey(view)),
                               "the hole is occupied by " + insertedLocalRef(GraphNode{GraphNode::Kind::Pin, host.part, host.pin, -1}));
                    result.ok = false;
                });
                if (!result.ok && !result.code.empty()) return false;
                hostMaps.wireEndIndex[view].near(world, .01f, [&](int index) {
                    const HostWireEndRecord& host = hostMaps.wireEnds[static_cast<std::size_t>(index)];
                    if (dist(host.at, world) > .01f) return;
                    const std::string insertedRef =
                        "P" + std::to_string(part.id) + ":" + std::to_string(pin);
                    if (plannedContacts.count(plannedKey(insertedRef, "W" + std::to_string(host.wire)))) return;
                    result.code = "ASSEMBLY_HOST_HOLE_OCCUPIED";
                    issues.add("ASSEMBLY_HOST_HOLE_OCCUPIED", "/views/" + std::string(viewKey(view)),
                               "a wire end already occupies this hole");
                    result.ok = false;
                });
                if (!result.ok && !result.code.empty()) return false;
            }
        }
    }

    // ---- 8. Conductive verification ---------------------------------------
    ConductiveGraphRules rules;
    rules.diagnostics = false;
    rules.visualDiagnostics = false;
    const ConductiveGraph baseGraph = ConductiveGraph::extract(base, GraphSemantics::Native, rules);
    const ConductiveGraph graph = ConductiveGraph::extract(next, GraphSemantics::Native, rules);

    struct Contact {
        int insertedNode = -1;
        int hostNode = -1;
        ConductiveEdgeReason reason = ConductiveEdgeReason::PinContact;
        int view = -1;
    };
    std::map<std::pair<int, int>, Contact> contacts;
    for (const GraphEdge& edge : graph.edges()) {
        const bool aInserted = graph.nodes()[static_cast<std::size_t>(edge.a)].kind == GraphNode::Kind::Pin
                                   ? insertedPartSet.count(graph.nodes()[static_cast<std::size_t>(edge.a)].part) != 0
                                   : insertedWireSet.count(graph.nodes()[static_cast<std::size_t>(edge.a)].wire) != 0;
        const bool bInserted = graph.nodes()[static_cast<std::size_t>(edge.b)].kind == GraphNode::Kind::Pin
                                   ? insertedPartSet.count(graph.nodes()[static_cast<std::size_t>(edge.b)].part) != 0
                                   : insertedWireSet.count(graph.nodes()[static_cast<std::size_t>(edge.b)].wire) != 0;
        if (aInserted == bInserted) continue;
        Contact contact;
        contact.insertedNode = aInserted ? edge.a : edge.b;
        contact.hostNode = aInserted ? edge.b : edge.a;
        contact.reason = edge.reason;
        contact.view = edge.view;
        contacts.emplace(std::make_pair(contact.insertedNode, contact.hostNode), contact);
    }

    std::set<std::string> connectedPorts;
    int unintended = 0;
    for (const auto& entry : contacts) {
        const Contact& contact = entry.second;
        const GraphNode& inserted = graph.nodes()[static_cast<std::size_t>(contact.insertedNode)];
        const GraphNode& host = graph.nodes()[static_cast<std::size_t>(contact.hostNode)];
        if (host.kind == GraphNode::Kind::Pin) {
            const PartInst* hostPart = next.part(host.part);
            const bool support = hostPart && hostPart->def && (hostPart->def->isBoard || hostPart->def->isBreadboard);
            if (support) {
                AssemblyHostContact record;
                record.kind = "support";
                record.inserted = insertedLocalRef(inserted);
                record.host = hostLocalRef(host);
                record.view = contact.view >= 0 ? viewKey(contact.view) : std::string();
                record.at = hostPart->pinPos(host.pin, contact.view >= 0 ? contact.view : BB);
                record.support = true;
                result.hostContacts.push_back(std::move(record));
                result.requiredSupportContacts.push_back(hostLocalRef(host));
                continue;
            }
        }
        if (contact.reason == ConductiveEdgeReason::ScopedNamedNet) {
            AssemblyHostContact record;
            record.kind = "named_net";
            record.inserted = insertedLocalRef(inserted);
            record.host = hostLocalRef(host);
            record.planned = true;
            record.view = contact.view >= 0 ? viewKey(contact.view) : std::string();
            result.hostContacts.push_back(std::move(record));
            continue;
        }
        const std::string planKey = plannedKey(nodeKey(inserted), nodeKey(host));
        if (plannedContacts.count(planKey)) {
            AssemblyHostContact record;
            record.kind = contact.reason == ConductiveEdgeReason::WireAttachment ? "wire_attachment"
                          : contact.reason == ConductiveEdgeReason::FreeEndContact ? "wire_contact"
                                                                                  : "pin_contact";
            record.inserted = insertedLocalRef(inserted);
            record.host = hostLocalRef(host);
            record.view = contact.view >= 0 ? viewKey(contact.view) : std::string();
            record.planned = true;
            if (host.kind == GraphNode::Kind::Pin) {
                const PartInst* hostPart = next.part(host.part);
                record.at = hostPart->pinPos(host.pin, contact.view >= 0 ? contact.view : BB);
            }
            result.hostContacts.push_back(std::move(record));
            continue;
        }
        ++unintended;
        if (options.rejectUnintendedHostContact) {
            result.code = "ASSEMBLY_HOST_CONTACT_UNINTENDED";
            issues.add("ASSEMBLY_HOST_CONTACT_UNINTENDED", "/assembly",
                       "inserted " + insertedLocalRef(inserted) + " would contact host " + hostLocalRef(host) +
                           " without an explicit port binding");
            result.ok = false;
            return false;
        }
        warn("unintended host contact: " + insertedLocalRef(inserted) + " -> " + hostLocalRef(host));
    }

    // Every explicit binding must really connect; a plan that only looks
    // connected is a contradiction, not a warning.
    auto edgeBetween = [&](int a, int b) -> const GraphEdge* {
        for (const GraphEdge& edge : graph.edges())
            if ((edge.a == a && edge.b == b) || (edge.a == b && edge.b == a)) return &edge;
        return nullptr;
    };
    for (const ResolvedPortTarget& target : targets) {
        AssemblyPortBindingResult binding;
        binding.localId = target.port;
        auto foundPort = portByLocalId.find(target.port);
        if (foundPort == portByLocalId.end()) continue;
        const BundlePortRow& port = ports[foundPort->second];
        binding.portId = port.id;
        binding.name = port.name;
        binding.kind = port.bindingKind;
        binding.view = target.view >= 0 ? viewKey(target.view) : std::string();
        binding.hostBound = true;
        if (target.hostIsPin) {
            binding.hostKind = "pin";
            binding.hostPartId = target.hostPart;
            const PartInst* hostPart = next.part(target.hostPart);
            if (hostPart && hostPart->def && target.hostPin >= 0 &&
                target.hostPin < static_cast<int>(hostPart->def->pins.size()))
                binding.hostPinId = hostPart->def->pins[static_cast<std::size_t>(target.hostPin)].id;
            else
                binding.hostPinId = std::to_string(target.hostPin);
        } else {
            binding.hostKind = "wire_end";
            binding.hostWireId = target.hostWire;
            binding.hostEnd = target.hostEnd;
        }
        int anchorNode = -1;
        std::vector<int> hostNodes;
        if (target.wirePort) {
            auto found = newWireId.find(wires[static_cast<std::size_t>(port.wire)].localId);
            if (found != newWireId.end()) {
                binding.wireId = found->second;
                binding.end = port.end;
                anchorNode = graph.wireNode(found->second);
            }
        } else {
            auto found = newPartId.find(parts[static_cast<std::size_t>(port.part)].localId);
            if (found != newPartId.end()) {
                binding.partId = found->second;
                const PartInst* owner = next.part(found->second);
                const int pin = owner && owner->def ? owner->def->pinIndex(port.pin) : -1;
                binding.pinId = owner && owner->def && pin >= 0 &&
                                        pin < static_cast<int>(owner->def->pins.size())
                                    ? owner->def->pins[static_cast<std::size_t>(pin)].id
                                    : port.pin;
                anchorNode = pin < 0 ? -1 : graph.pinNode(found->second, pin);
            }
        }
        if (target.hostIsPin) hostNodes.push_back(graph.pinNode(target.hostPart, target.hostPin));
        if (target.targetPinAttached) hostNodes.push_back(graph.pinNode(target.targetAttachedPart, target.targetAttachedPin));
        if (target.hostWire > 0) hostNodes.push_back(graph.wireNode(target.hostWire));
        if (target.targetJunction > 0) {
            for (const Wire& hostWire : next.wires) {
                if (insertedWireSet.count(hostWire.id)) continue;
                for (int end = 0; end < 2; ++end)
                    if (hostWire.ends[end].junction == target.targetJunction)
                        hostNodes.push_back(graph.wireNode(hostWire.id));
            }
        }
        const GraphEdge* matched = nullptr;
        for (int hostNode : hostNodes) {
            if (hostNode < 0 || anchorNode < 0) continue;
            if ((matched = edgeBetween(anchorNode, hostNode)) != nullptr) break;
        }
        if (!matched) {
            result.code = "ASSEMBLY_PORT_BINDING_NOT_CONNECTED";
            issues.add("ASSEMBLY_PORT_BINDING_NOT_CONNECTED", "/port_bindings",
                       "port " + port.name + " does not connect to its host target after insertion");
            result.ok = false;
            return false;
        }
        binding.connected = true;
        binding.contact = conductiveEdgeReasonName(matched->reason);
        connectedPorts.insert(target.port);
        result.portBindings.push_back(std::move(binding));
    }
    // Ports without an explicit host binding are still reported (a pure wire
    // boundary port must remain usable).
    for (const BundlePortRow& port : ports) {
        if (connectedPorts.count(port.localId)) continue;
        bool reported = false;
        for (const auto& existing : result.portBindings)
            if (existing.localId == port.localId) reported = true;
        if (reported) continue;
        AssemblyPortBindingResult binding;
        binding.portId = port.id;
        binding.localId = port.localId;
        binding.name = port.name;
        binding.kind = port.bindingKind;
        if (port.bindingKind == "pin") {
            binding.partId = newPartId[parts[static_cast<std::size_t>(port.part)].localId];
            binding.pinId = port.pin;
        } else {
            binding.wireId = newWireId[wires[static_cast<std::size_t>(port.wire)].localId];
            binding.end = port.end;
        }
        result.portBindings.push_back(std::move(binding));
    }

    // ---- 9. Conductor partition evidence ----------------------------------
    const Json& expected = assembly["expected_partition"];
    if (expected.isArray() && expected.size() > 0) {
        std::set<std::string> seenMembers;
        std::map<int, int> groupOfRoot;
        auto memberNode = [&](const std::string& member) -> int {
            auto foundWire = wireByLocalId.find(member);
            if (foundWire != wireByLocalId.end()) return graph.wireNode(wires[foundWire->second].id);
            const std::size_t slash = member.find('/');
            if (slash == std::string::npos) return -1;
            auto foundPart = partByLocalId.find(member.substr(0, slash));
            if (foundPart == partByLocalId.end()) return -1;
            const PartInst* owner = next.part(parts[foundPart->second].id);
            const int pin = owner && owner->def ? owner->def->pinIndex(member.substr(slash + 1)) : -1;
            return pin < 0 ? -1 : graph.pinNode(owner->id, pin);
        };
        std::string mismatch;
        int groupIndex = 0;
        for (const Json& row : expected.items()) {
            int root = -1;
            for (const Json& memberValue : row.items()) {
                const std::string member = memberValue.str();
                if (!seenMembers.insert(member).second) {
                    mismatch = "member appears twice: " + member;
                    break;
                }
                const int node = memberNode(member);
                if (node < 0) {
                    mismatch = "unresolved expected member: " + member;
                    break;
                }
                const int nodeRoot = graph.globalRoot(node);
                if (root < 0) root = nodeRoot;
                else if (root != nodeRoot) mismatch = "member split away: " + member;
                if (!mismatch.empty()) break;
            }
            if (!mismatch.empty()) break;
            if (root >= 0) {
                auto insertedGroup = groupOfRoot.emplace(root, groupIndex);
                if (!insertedGroup.second && insertedGroup.first->second != groupIndex)
                    mismatch = "two evidence groups collapsed into one conductor";
            }
            ++groupIndex;
        }
        if (mismatch.empty()) {
            // Every inserted conductor must be covered by the evidence, and two
            // evidence groups must not collapse into one conductor.
            for (const BundlePartRow& part : parts) {
                for (int pin = 0; pin < static_cast<int>(part.def->pins.size()); ++pin) {
                    const int node = graph.pinNode(part.id, pin);
                    if (node < 0) continue;
                    const std::string ref = part.localId + "/" + part.def->pins[static_cast<std::size_t>(pin)].id;
                    if (!seenMembers.count(ref)) {
                        mismatch = "missing expected member: " + ref;
                        break;
                    }
                }
                if (!mismatch.empty()) break;
            }
            for (const BundleWireRow& wire : wires) {
                if (!seenMembers.count(wire.localId)) {
                    mismatch = "missing expected member: " + wire.localId;
                    break;
                }
            }
        }
        if (!mismatch.empty()) {
            result.code = "ASSEMBLY_INSERT_PARTITION_MISMATCH";
            issues.add("ASSEMBLY_INSERT_PARTITION_MISMATCH", "/assembly/expected_partition",
                       "the inserted assembly's conductors differ from its evidence: " + mismatch);
            result.ok = false;
            return false;
        }
        result.conductors = static_cast<int>(expected.size());
        result.partitionMatched = true;
    }

    // Host conductors that the insertion joined (support contacts through a host
    // board bus, planned port bindings). Reported, never inferred as an error.
    {
        std::set<int> baseRoots, candidateRoots;
        for (const PartInst& part : base.parts) {
            for (int pin = 0; pin < static_cast<int>(part.def->pins.size()); ++pin) {
                const int node = graph.pinNode(part.id, pin);
                const int baseNode = baseGraph.pinNode(part.id, pin);
                if (node < 0 || baseNode < 0) continue;
                baseRoots.insert(baseGraph.globalRoot(baseNode));
                candidateRoots.insert(graph.globalRoot(node));
            }
        }
        for (const Wire& wire : base.wires) {
            const int node = graph.wireNode(wire.id);
            const int baseNode = baseGraph.wireNode(wire.id);
            if (node < 0 || baseNode < 0) continue;
            baseRoots.insert(baseGraph.globalRoot(baseNode));
            candidateRoots.insert(graph.globalRoot(node));
        }
        if (candidateRoots.size() < baseRoots.size())
            result.hostNetsMerged = static_cast<int>(baseRoots.size() - candidateRoots.size());
    }

    // ---- 10. Validate the candidate exactly as the document reader would ----
    std::string text;
    try {
        text = next.snapshot();
    } catch (const std::exception& error) {
        return fail("ASSEMBLY_INSERT_UNREPRESENTABLE", "/assembly", error.what());
    }
    Document checked;
    std::string error;
    if (!checked.deserialize(text, &error)) {
        std::string code = error, pointer;
        const std::string at = " at ";
        const std::size_t position = error.find(at);
        if (position != std::string::npos) {
            code = error.substr(0, position);
            pointer = error.substr(position + at.size());
        }
        if (code.empty()) code = "ASSEMBLY_INSERT_UNREPRESENTABLE";
        return fail(code, pointer.empty() ? "/assembly" : pointer, error);
    }

    result.ok = true;
    result.after = result.before;  // the command layer fills the committed revision
    candidate = std::move(next);
    return true;
}

bool previewAssemblyInsert(const Document& document, const AssemblyBundle& bundle,
                           const AssemblyInsertOptions& options, AssemblyInsertResult& result,
                           ResourceIssues& issues) {
    std::string before;
    try {
        before = document.snapshot();
    } catch (const std::exception& error) {
        issues.add("ASSEMBLY_PREVIEW_SNAPSHOT", "/", error.what());
        result = AssemblyInsertResult{};
        result.preview = true;
        return false;
    }
    Document ignored;
    AssemblyInsertResult built;
    const bool ok = buildAssemblyInsertion(document, bundle, options, ignored, built, issues);
    result = std::move(built);
    result.preview = true;
    std::string after;
    try {
        after = document.snapshot();
    } catch (const std::exception& error) {
        issues.add("ASSEMBLY_PREVIEW_SNAPSHOT", "/", error.what());
        return false;
    }
    if (before != after) {
        issues.add("ASSEMBLY_PREVIEW_MUTATED", "/", "a validation-only preview changed the document");
        result.ok = false;
        result.code = "ASSEMBLY_PREVIEW_MUTATED";
        return false;
    }
    return ok;
}

}  // namespace pv
