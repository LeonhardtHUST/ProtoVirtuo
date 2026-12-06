#include "placement.h"

#include <limits>
#include <map>
#include <string_view>

namespace pv {
namespace {

constexpr double kWorldLimit = 10'000'000;
constexpr float kCell = 2 * kPinContactMil;
constexpr std::size_t kNoIndex = std::numeric_limits<std::size_t>::max();

bool inRange(Vec2 p) { return std::abs(p.x) <= kWorldLimit && std::abs(p.y) <= kWorldLimit; }

// Grid is only a broad phase; bucket membership never implies contact.
class ContactIndex {
public:
    void add(Vec2 p, std::size_t index) { cells_[cell(p)].push_back({p, index}); }

    template <class F> void visit(Vec2 p, F match) const {
        const auto [x, y] = cell(p);
        for (int dx = -1; dx <= 1; ++dx) for (int dy = -1; dy <= 1; ++dy) {
            const auto it = cells_.find({x + dx, y + dy});
            if (it == cells_.end()) continue;
            for (const auto& [q, index] : it->second)
                if (pinContacts(p, q) && !match(index)) return;
        }
    }
private:
    static std::pair<int, int> cell(Vec2 p) {
        return {static_cast<int>(std::floor(double(p.x) / kCell)),
                static_cast<int>(std::floor(double(p.y) / kCell))};
    }
    std::map<std::pair<int, int>, std::vector<std::pair<Vec2, std::size_t>>> cells_;
};

using PinIds = std::map<std::string_view, std::size_t>;
bool indexPins(const PartDef& def, PinIds& ids) {
    for (std::size_t i = 0; i < def.pins.size(); ++i) {
        const auto& id = def.pins[i].id;
        if (id.empty() || !ids.emplace(id, i).second) return false;
    }
    return true;
}

PlacementAnalysis invalid(PlacementError error) {
    PlacementAnalysis out;
    out.error = error;
    return out;
}

} // namespace

PlacementAnalysis analyzePlacement(const PartDef& board, const Xform& boardTransform,
                                   const PartDef& component, const PlacementRequest& request,
                                   const std::vector<Vec2>& occupants) {
    if (!board.isBreadboard || !board.inView(BB) || board.pins.empty()) return invalid(PlacementError::BoardUnavailable);
    if (!component.inView(BB) || component.pins.empty()) return invalid(PlacementError::ComponentUnavailable);
    const auto degrees = request.rotationDegrees;
    if (degrees < 0 || degrees > 270 || degrees % 90 || boardTransform.rot < 0 || boardTransform.rot > 3)
        return invalid(PlacementError::UnsupportedTransform);
    if (!inRange(boardTransform.pos)) return invalid(PlacementError::GeometryOutOfRange);

    PinIds componentIds, boardIds;
    if (!indexPins(component, componentIds)) return invalid(PlacementError::ComponentUnavailable);
    if (!indexPins(board, boardIds)) return invalid(PlacementError::InvalidBoardTopology);
    const auto anchor = componentIds.find(request.anchorPin);
    if (anchor == componentIds.end()) return invalid(PlacementError::UnknownAnchorPin);
    const auto target = boardIds.find(request.targetHole);
    if (target == boardIds.end()) return invalid(PlacementError::UnknownTargetHole);

    std::vector<bool> required(component.pins.size(), !request.requiredPins);
    if (request.requiredPins) for (const auto& id : *request.requiredPins) {
        const auto i = componentIds.find(id);
        if (i == componentIds.end() || required[i->second]) return invalid(PlacementError::InvalidRequiredPins);
        required[i->second] = true;
    }

    std::vector<std::optional<std::size_t>> busFor(board.pins.size());
    for (std::size_t b = 0; b < board.buses.size(); ++b) {
        for (const int h : board.buses[b]) {
            if (h < 0 || static_cast<std::size_t>(h) >= busFor.size() || busFor[h])
                return invalid(PlacementError::InvalidBoardTopology);
            busFor[h] = b;
        }
    }

    ContactIndex holes, occupiedPins;
    std::vector<Vec2> holeWorld;
    holeWorld.reserve(board.pins.size());
    for (std::size_t h = 0; h < board.pins.size(); ++h) {
        const auto world = boardTransform.apply(board.pins[h].pos[BB]);
        if (!inRange(world)) return invalid(PlacementError::GeometryOutOfRange);
        holes.add(world, h);
        holeWorld.push_back(world);
    }
    for (std::size_t i = 0; i < occupants.size(); ++i) {
        if (!inRange(occupants[i])) return invalid(PlacementError::GeometryOutOfRange);
        occupiedPins.add(occupants[i], i);
    }

    Xform xf{{}, degrees / 90, request.mirror};
    xf.pos = holeWorld[target->second] - xf.dir(component.pins[anchor->second].pos[BB]);
    const auto& box = component.bounds[BB];
    if (!inRange(xf.pos) || !inRange(xf.apply({box.x, box.y})) || !inRange(xf.apply({box.r(), box.b()})))
        return invalid(PlacementError::GeometryOutOfRange);

    PlacementAnalysis out;
    out.transform = xf;
    out.canApply = true;
    out.pins.reserve(component.pins.size());
    // Linear storage, no pairwise explosion for many candidate pins on one bus.
    std::vector<std::size_t> firstAtHole(board.pins.size(), kNoIndex);
    std::map<std::pair<bool, std::size_t>, PlacementShort> byConductor;
    auto contact = [&](std::size_t h) { return HoleContact{board.pins[h].id, busFor[h]}; };
    for (std::size_t i = 0; i < component.pins.size(); ++i) {
        const auto& pin = component.pins[i];
        const auto world = xf.apply(pin.pos[BB]);
        if (!inRange(world)) return invalid(PlacementError::GeometryOutOfRange);
        PinSeating row{pin.id, world, required[i], Seating::Unseated, std::nullopt};
        std::size_t match = kNoIndex;
        holes.visit(world, [&](std::size_t h) {
            if (match != kNoIndex) { row.seating = Seating::Ambiguous; return false; }
            match = h;
            return true;
        });
        if (row.seating != Seating::Ambiguous && match != kNoIndex) {
            row.contact = contact(match);
            row.seating = Seating::Seated;
            occupiedPins.visit(holeWorld[match], [&](std::size_t) {
                row.seating = Seating::Occupied;
                return false;
            });
            auto& first = firstAtHole[match];
            if (first == kNoIndex) first = i;
            else {
                row.seating = Seating::Occupied;
                out.pins[first].seating = Seating::Occupied;
            }
            const auto key = std::make_pair(!busFor[match].has_value(), busFor[match].value_or(match));
            auto [it, inserted] = byConductor.try_emplace(key);
            if (inserted) it->second.conductor = *row.contact;
            it->second.pins.push_back(pin.id);
        }
        if (row.seating == Seating::Ambiguous || row.seating == Seating::Occupied ||
            (request.strict && row.required && row.seating == Seating::Unseated)) out.canApply = false;
        out.pins.push_back(std::move(row));
    }
    for (auto& [key, group] : byConductor)
        if (group.pins.size() > 1) out.shorts.push_back(std::move(group));
    return out;
}

} // namespace pv
