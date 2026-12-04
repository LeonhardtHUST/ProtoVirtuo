#include "template_model.h"

#include <array>
#include <cmath>
#include <set>

namespace pv {
namespace {

constexpr double kCoordinateLimit = 10'000'000;
constexpr std::array<const char*, 3> kViews{"breadboard", "schematic", "pcb"};
using Point = std::array<double, 2>;

bool readPoint(const Json& value, Point& point) {
    if (!value.isArray() || value.size() != 2) return false;
    for (std::size_t axis = 0; axis < 2; ++axis) {
        const auto& n = value[axis];
        if (!n.isNumber() || !std::isfinite(n.num()) || std::abs(n.num()) > kCoordinateLimit) return false;
        point[axis] = n.num();
    }
    return true;
}

bool withinGeometryTolerance(double coordinate, double reference) {
    // A closed coordinate interval avoids cancellation evaluating e.g. 100.01 - 100.
    return coordinate >= reference - kTemplateGridToleranceMil && coordinate <= reference + kTemplateGridToleranceMil;
}

class Translation {
public:
    Translation(Point anchor, ResourceIssues& issues) : anchor_(anchor), issues_(issues) {}

    bool point(Json* value, const std::string& path, Point* shifted = nullptr) {
        Point raw{};
        return readCoordinate(value, path, raw) && stagePoint(value, path, raw, shifted);
    }

    void bounds(Json* value, const std::string& path) {
        if (!value) return;
        if (!value->isObject()) { issues_.add("FIELD_TYPE", path); return; }
        auto* min = value->findMember("min");
        auto* max = value->findMember("max");
        const auto minPath = pointerChild(path, "min");
        const auto maxPath = pointerChild(path, "max");
        Point lo{}, hi{};
        const bool loOk = readCoordinate(min, minPath, lo);
        const bool hiOk = readCoordinate(max, maxPath, hi);
        if (!loOk || !hiOk) return;
        // Subtracting the anchor can round two distinct endpoints to equality.
        if (lo[0] > hi[0] || lo[1] > hi[1]) {
            issues_.add("TEMPLATE_BOUNDS_ORDER", path);
            return;
        }
        stagePoint(min, minPath, lo);
        stagePoint(max, maxPath, hi);
    }

    void annotations(Json& root, const std::string& path, const char* key, bool region) {
        auto* array = root.findMember(key);
        if (!array) return;
        const auto base = pointerChild(path, key);
        if (!array->isArray()) { issues_.add("FIELD_TYPE", base); return; }
        for (std::size_t i = 0; i < array->size(); ++i) {
            auto& row = *array->findItem(i);
            const auto item = pointerChild(base, i);
            if (!row.isObject()) { issues_.add("FIELD_TYPE", item); continue; }
            if (auto* at = row.findMember("at")) point(at, pointerChild(item, "at"));
            if (region) bounds(row.findMember("bounds"), pointerChild(item, "bounds"));
        }
    }

    void graphics(Json& array, const std::string& path) {
        for (std::size_t i = 0; i < array.items().size(); ++i) {
            auto& g = *array.findItem(i);
            const auto q = pointerChild(path, i);
            const auto& kind = g["k"].str();
            if (kind == "line" || kind == "rect") {
                for (auto key : {"a", "b"}) point(g.findMember(key), pointerChild(q, key));
            } else if (kind == "circle" || kind == "arc") {
                point(g.findMember("c"), pointerChild(q, "c"));
            } else if (kind == "text") {
                point(g.findMember("at"), pointerChild(q, "at"));
            } else if (kind == "poly") {
                auto& pts = *g.findMember("pts"); // T04 validated primitive shape
                const auto base = pointerChild(q, "pts");
                for (std::size_t j = 0; j < pts.size(); ++j) point(pts.findItem(j), pointerChild(base, j));
            }
        }
    }

    void apply() {
        for (const auto& [dest, p] : pending_) {
            *dest = Json::array();
            dest->push(p[0]);
            dest->push(p[1]);
        }
    }
private:
    bool readCoordinate(const Json* value, const std::string& path, Point& raw) {
        if (value && readPoint(*value, raw)) return true;
        issues_.add("COORDINATE", path);
        return false;
    }

    bool stagePoint(Json* value, const std::string& path, Point p, Point* shifted = nullptr) {
        for (std::size_t axis = 0; axis < 2; ++axis) {
            p[axis] -= anchor_[axis];
            if (std::abs(p[axis]) > kCoordinateLimit) {
                issues_.add("TEMPLATE_TRANSLATED_COORDINATE", pointerChild(path, axis), "Translated coordinate exceeds 10,000,000 mil");
                return false;
            }
            if (p[axis] == 0) p[axis] = 0; // materialize positive zero
        }
        if (shifted) *shifted = p;
        pending_.emplace_back(value, p);
        return true;
    }

    Point anchor_;
    ResourceIssues& issues_;
    std::vector<std::pair<Json*, Point>> pending_;
};

} // namespace

bool normalizeTemplate(Json& descriptor, ResourceIssues& issues, const std::string& pointer) {
    const auto errors = issues.report().errorCount;
    const auto gridPath = pointerChild(pointer, "grid");
    const auto partPath = pointerChild(pointer, "part");
    const auto& grid = descriptor["grid"];
    auto* part = descriptor.findMember("part");
    if (!part || !part->isObject()) { issues.add("PART_OBJECT", partPath); return false; }
    const auto& pins = (*part)["pins"];
    const auto pinsPath = pointerChild(partPath, "pins");
    if (!pins.isArray()) { issues.add("PINS_REQUIRED", pinsPath); return false; }
    std::set<std::string_view> views;
    for (const auto& view : (*part)["views"].items()) views.insert(view.str());
    if (!views.count("breadboard")) issues.add("TEMPLATE_BREADBOARD_VIEW", pointerChild(partPath, "views"));
    if ((*part)["isBreadboard"].type() != Json::Bool || !(*part)["isBreadboard"].boolean())
        issues.add("TEMPLATE_BREADBOARD_FLAG", pointerChild(partPath, "isBreadboard"));
    if (descriptor.has("legacy_aliases")) issues.add("LEGACY_ALIAS_RESERVED", pointerChild(pointer, "legacy_aliases"));
    if (!grid.isObject()) { issues.add("TEMPLATE_GRID_REQUIRED", gridPath); return false; }
    if (grid["unit"].str() != "mil") issues.add("UNSUPPORTED_GRID", pointerChild(gridPath, "unit"));
    if (!grid["pitch_mil"].exactSafeInteger() || grid["pitch_mil"].num() != kTemplatePitchMil)
        issues.add("UNSUPPORTED_GRID", pointerChild(gridPath, "pitch_mil"));
    const auto rotationsPath = pointerChild(gridPath, "rotations");
    const auto& rotations = grid["rotations"];
    if (!rotations.isArray() || rotations.size() == 0 || rotations.size() > 4) {
        issues.add("UNSUPPORTED_TRANSFORM", rotationsPath);
    } else {
        std::set<double> seen;
        for (std::size_t i = 0; i < rotations.size(); ++i) {
            const auto& r = rotations[i];
            const double n = r.num();
            if (!r.exactSafeInteger() || (n != 0 && n != 90 && n != 180 && n != 270) || !seen.insert(n).second)
                issues.add("UNSUPPORTED_TRANSFORM", pointerChild(rotationsPath, i));
        }
    }
    if (grid["mirror"].type() != Json::Bool) issues.add("UNSUPPORTED_TRANSFORM", pointerChild(gridPath, "mirror"));

    std::set<std::string_view> ids;
    Point anchor{};
    bool hasAnchor = false;
    const auto& anchorId = grid["anchor_pin"].str();
    for (const auto& pin : pins.items()) {
        const auto& id = pin["id"].str();
        ids.insert(id);
        if (!anchorId.empty() && id == anchorId) hasAnchor = readPoint(pin["breadboard"], anchor);
    }
    if (!hasAnchor) issues.add("TEMPLATE_ANCHOR_PIN", pointerChild(gridPath, "anchor_pin"));

    // The common validator already rejected unknown, overlapping and duplicate bus IDs.
    std::set<std::string_view> assigned;
    for (const auto& bus : (*part)["buses"].items())
        for (const auto& id : bus.items()) assigned.insert(id.str());
    const auto& isolated = (*part)["isolated_pins"];
    const auto isolatedPath = pointerChild(partPath, "isolated_pins");
    if (part->has("isolated_pins") && !isolated.isArray()) issues.add("FIELD_TYPE", isolatedPath);
    for (std::size_t i = 0; i < isolated.items().size(); ++i) {
        const auto& id = isolated[i];
        const auto path = pointerChild(isolatedPath, i);
        if (!id.isString() || !ids.count(id.str())) issues.add("BUS_PIN_UNKNOWN", path);
        else if (!assigned.insert(id.str()).second) issues.add("BUS_PIN_OVERLAP", path);
    }
    for (std::size_t i = 0; i < pins.size(); ++i) if (!assigned.count(pins[i]["id"].str()))
        issues.add("TEMPLATE_PIN_UNASSIGNED", pointerChild(pointerChild(pinsPath, i), "id"), "Declare the socket in a bus or in part.isolated_pins");

    if (!hasAnchor) return false;
    std::set<Point> rawHoles;
    for (std::size_t i = 0; i < pins.size(); ++i) {
        const auto path = pointerChild(pointerChild(pinsPath, i), "breadboard");
        Point raw{};
        if (!readPoint(pins[i]["breadboard"], raw)) { issues.add("COORDINATE", path); continue; }
        if (!rawHoles.insert(raw).second) issues.add("TEMPLATE_HOLE_DUPLICATE", path);
        for (std::size_t axis = 0; axis < 2; ++axis) {
            const double relative = raw[axis] - anchor[axis];
            const double lattice = kTemplatePitchMil * std::round(relative / kTemplatePitchMil);
            if (!withinGeometryTolerance(relative, lattice)) {
                issues.add("TEMPLATE_HOLE_OFF_GRID", pointerChild(path, axis), "Socket " + pins[i]["id"].str() +
                           " at " + std::to_string(raw[axis]) + " mil differs from its grid by " +
                           std::to_string(relative - lattice) + " mil");
            }
        }
    }
    if (issues.report().errorCount != errors) return false;

    Translation translate(anchor, issues);
    auto& mutablePins = *part->findMember("pins");
    std::set<std::array<float, 2>> runtimeHoles;
    for (std::size_t i = 0; i < mutablePins.size(); ++i) {
        auto& pin = *mutablePins.findItem(i);
        const auto path = pointerChild(pinsPath, i);
        for (auto view : kViews) if (views.count(view)) {
            const auto viewPath = pointerChild(path, view);
            Point p{};
            if (!translate.point(pin.findMember(view), viewPath, &p)) continue;
            const std::array<float, 2> narrowed{static_cast<float>(p[0]), static_cast<float>(p[1])};
            for (std::size_t axis = 0; axis < 2; ++axis) if (!withinGeometryTolerance(p[axis], narrowed[axis]))
                issues.add("COORDINATE_PRECISION", pointerChild(viewPath, axis));
            if (std::string_view(view) == "breadboard" && !runtimeHoles.insert(narrowed).second)
                issues.add("TEMPLATE_HOLE_COLLAPSE", viewPath);
        }
    }
    if (auto* graphics = part->findMember("graphics")) for (auto view : kViews) if (views.count(view))
        if (auto* array = graphics->findMember(view)) translate.graphics(*array, pointerChild(pointerChild(partPath, "graphics"), view));
    if (auto* holes = part->findMember("holes")) for (std::size_t i = 0; i < holes->items().size(); ++i)
        translate.point(holes->findItem(i)->findMember("at"), pointerChild(pointerChild(pointerChild(partPath, "holes"), i), "at"));
    translate.bounds(descriptor.findMember("bounds"), pointerChild(pointer, "bounds"));
    translate.bounds(part->findMember("bounds"), pointerChild(partPath, "bounds"));
    translate.annotations(descriptor, pointer, "regions", true);
    translate.annotations(descriptor, pointer, "display_addresses", false);
    if (issues.report().errorCount != errors) return false;
    translate.apply();
    return true;
}

} // namespace pv
