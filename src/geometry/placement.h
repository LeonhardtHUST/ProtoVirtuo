#pragma once

#include "partlib.h"

#include <optional>

namespace pv {

inline constexpr float kPinContactMil = 15;

// The classic Connectivity predicate (closed Euclidean disk, not a square).
// Callers decide view, layer, object and attachment eligibility separately.
inline bool pinContacts(Vec2 a, Vec2 b) { return dist(a, b) <= kPinContactMil; }

enum class Seating { Seated, Unseated, Ambiguous, Occupied };
enum class PlacementError {
    None, BoardUnavailable, ComponentUnavailable, UnsupportedTransform,
    UnknownAnchorPin, UnknownTargetHole, InvalidRequiredPins, InvalidBoardTopology,
    GeometryOutOfRange
};

struct PlacementRequest {
    std::string anchorPin;
    std::string targetHole;
    int rotationDegrees = 0; // component orientation in world coordinates, not relative to the board
    bool mirror = false;     // horizontal mirror before rotation
    bool strict = true;      // reject missing required contacts; ambiguity/occupancy always block
    // Absent means all pins required. Present empty means wireable-only. The
    // report still includes actual contacts for every pin in either case.
    std::optional<std::vector<std::string>> requiredPins;
};

struct HoleContact {
    std::string holeId;
    std::optional<std::size_t> busIndex; // zero-based in the exact board definition; null for an isolated hole
};

struct PinSeating {
    std::string pinId;
    Vec2 world;
    bool required = false;
    Seating seating = Seating::Unseated;
    // Unique geometry match only, including an occupied hole. Never choose an
    // arbitrary socket when two or more are within the contact radius.
    std::optional<HoleContact> contact;
};

struct PlacementShort {
    HoleContact conductor; // first contacted hole on the conductor; use busIndex when present
    std::vector<std::string> pins;
};

struct PlacementAnalysis {
    PlacementError error = PlacementError::None;
    std::optional<Xform> transform;
    bool canApply = false;
    std::vector<PinSeating> pins;  // exact component definition order; paginate this at the service boundary
    std::vector<PlacementShort> shorts; // candidate pins joined through the target board; informational
};

// Pure BB preview. occupants contains world BB pin centres of other physical
// parts (not the moved component, the board sockets, or wire ends). The caller
// must supply the exact candidate/target definitions and recheck the same
// document target/revision before applying the returned transform.
PlacementAnalysis analyzePlacement(const PartDef& board, const Xform& boardTransform,
                                   const PartDef& component, const PlacementRequest& request,
                                   const std::vector<Vec2>& occupants = {});

} // namespace pv
