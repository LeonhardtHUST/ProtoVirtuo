#include "geometry/placement.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace {

#define CHECK(x) do { if (!(x)) throw std::runtime_error("line " + std::to_string(__LINE__) + ": " #x); } while (false)
using namespace pv;

void pin(PartDef& def, std::string id, Vec2 p) {
    PinDef data;
    data.id = std::move(id);
    data.pos[BB] = p;
    def.pins.push_back(std::move(data));
}

PartDef boardFixture() {
    PartDef board;
    board.isBreadboard = true;
    board.views = 1 << BB;
    pin(board, "socket_a", {0,0});
    pin(board, "socket_b", {100,0});
    pin(board, "socket_c", {0,200});
    pin(board, "rail_far", {-100,400});
    pin(board, "rail_near", {-100,300});
    board.buses = {{0,1}, {3,4}};
    return board;
}

PlacementRequest request() {
    PlacementRequest req;
    req.anchorPin = "p1";
    req.targetHole = "socket_a";
    return req;
}

void contactsAndPolicy() {
    CHECK(pinContacts({0,0}, {15,0}));
    CHECK(pinContacts({0,0}, {9,12}));
    CHECK(!pinContacts({0,0}, {14,14}));
    CHECK(!pinContacts({14,14}, {0,0}));
    CHECK(!pinContacts({0,0}, {std::nextafter(15.f, 16.f),0}));
    CHECK(!pinContacts({0,0}, {0,std::numeric_limits<float>::quiet_NaN()}));
    const auto board = boardFixture();
    PartDef part;
    pin(part, "p1", {0,0});
    pin(part, "p2", {114,14}); // old MCP axis-aligned check would report socket_b
    pin(part, "p3", {0,185}); // exactly 15 mil from the isolated socket_c
    auto req = request();
    const auto strict = analyzePlacement(board, {}, part, req, {{14,14}});
    CHECK(strict.error == PlacementError::None && strict.transform && !strict.canApply);
    CHECK(strict.pins.size() == 3);
    CHECK(strict.pins[0].seating == Seating::Seated); // diagonal occupant does not occupy socket_a
    CHECK(strict.pins[1].seating == Seating::Unseated && !strict.pins[1].contact);
    CHECK(strict.pins[2].seating == Seating::Seated && strict.pins[2].contact->holeId == "socket_c");
    CHECK(!strict.pins[2].contact->busIndex);
    req.strict = false;
    CHECK(analyzePlacement(board, {}, part, req).canApply);
    req.strict = true;
    req.requiredPins = std::vector<std::string>{"p1","p3"};
    CHECK(analyzePlacement(board, {}, part, req).canApply);
    req.requiredPins = std::vector<std::string>{};
    CHECK(analyzePlacement(board, {}, part, req).canApply);
    req.requiredPins = std::vector<std::string>{"p2","p2"};
    CHECK(analyzePlacement(board, {}, part, req).error == PlacementError::InvalidRequiredPins);
    req.requiredPins = std::vector<std::string>{"missing"};
    CHECK(analyzePlacement(board, {}, part, req).error == PlacementError::InvalidRequiredPins);

    req = request();
    part.pins[1].pos[BB] = {109,12}; // exactly 15: same as net predicate
    auto placed = analyzePlacement(board, {}, part, req);
    CHECK(placed.canApply && placed.shorts.size() == 1);
    CHECK(placed.pins[1].contact->holeId == "socket_b" && placed.pins[1].contact->busIndex == 0);
    CHECK((placed.shorts[0].pins == std::vector<std::string>{"p1","p2"}));
    CHECK(placed.shorts[0].conductor.busIndex == 0);
    part.pins[1].pos[BB] = {-100,400};
    placed = analyzePlacement(board, {}, part, req);
    CHECK(placed.canApply && placed.shorts.empty() && placed.pins[1].contact->busIndex == 1);
    part.pins[1].pos[BB] = {15,0};
    placed = analyzePlacement(board, {}, part, req);
    CHECK(!placed.canApply && placed.pins[0].seating == Seating::Occupied && placed.pins[1].seating == Seating::Occupied);
    part.pins[1].pos[BB] = {100,0};
    req.strict = false;
    placed = analyzePlacement(board, {}, part, req, {{-9,-12}});
    CHECK(!placed.canApply && placed.pins[0].seating == Seating::Occupied);
    CHECK(placed.pins[1].seating == Seating::Seated); // another hole on occupied bus is not itself occupied

    auto closeHoles = board;
    pin(closeHoles, "legacy_close", {1,0});
    placed = analyzePlacement(closeHoles, {}, part, req);
    CHECK(!placed.canApply && placed.pins[0].seating == Seating::Ambiguous && !placed.pins[0].contact);
    auto bad = board;
    bad.buses.push_back({1,2});
    CHECK(analyzePlacement(bad, {}, part, req).error == PlacementError::InvalidBoardTopology);
    bad = board;
    bad.buses = {{0,-1}};
    CHECK(analyzePlacement(bad, {}, part, req).error == PlacementError::InvalidBoardTopology);
    CHECK(analyzePlacement(board, {{0,0},4,false}, part, req).error == PlacementError::UnsupportedTransform);
    req.rotationDegrees = 45;
    CHECK(analyzePlacement(board, {}, part, req).error == PlacementError::UnsupportedTransform);
    req.rotationDegrees = 360;
    CHECK(analyzePlacement(board, {}, part, req).error == PlacementError::UnsupportedTransform);
    req.rotationDegrees = -90;
    CHECK(analyzePlacement(board, {}, part, req).error == PlacementError::UnsupportedTransform);
    req = request();
    req.anchorPin = "absent";
    CHECK(analyzePlacement(board, {}, part, req).error == PlacementError::UnknownAnchorPin);
    req = request();
    req.targetHole = "absent";
    CHECK(analyzePlacement(board, {}, part, req).error == PlacementError::UnknownTargetHole);
    req = request();
    const auto invalid = analyzePlacement(board, {{10'000'000,0},0,false}, part, req);
    CHECK(!invalid.canApply && !invalid.transform && invalid.pins.empty() && invalid.error == PlacementError::GeometryOutOfRange);
    part.views = 1 << PCB;
    CHECK(analyzePlacement(board, {}, part, req).error == PlacementError::ComponentUnavailable);
}

Vec2 wantedDirection(Vec2 p, int quarter, bool mirror) {
    // An independent matrix oracle, coefficients indexed by mirror/rotation.
    constexpr int m[2][4][4] = {{{1,0,0,1}, {0,-1,1,0}, {-1,0,0,-1}, {0,1,-1,0}},
                                {{-1,0,0,1}, {0,-1,-1,0}, {1,0,0,-1}, {0,1,1,0}}};
    const auto& a = m[mirror][quarter];
    return {a[0]*p.x + a[1]*p.y, a[2]*p.x + a[3]*p.y};
}

void allTransforms(const PartDef& original) {
    const auto anchor = original.pins.front().pos[BB];
    const auto oldTranslation = Vec2(-123,57);
    PartDef local = original;
    for (auto& p : local.pins) p.pos[BB] -= anchor;
    PartDef candidate = local; // exactly board-shaped test gauge, not a runtime template consumer
    for (auto& p : candidate.pins) p.pos[BB] += Vec2(37,-28); // nonzero pin anchor tests mirror/rotate-before-translate
    std::vector<std::optional<std::size_t>> buses(local.pins.size());
    for (std::size_t b = 0; b < local.buses.size(); ++b) for (int h : local.buses[b]) buses[h] = b;
    for (bool mirror : {false,true}) for (int q = 0; q < 4; ++q) {
        const auto translation = oldTranslation + wantedDirection(anchor, q, mirror);
        const Xform normalized{translation, q, mirror};
        PlacementRequest req;
        req.anchorPin = req.targetHole = local.pins.front().id;
        req.rotationDegrees = q * 90;
        req.mirror = mirror;
        const auto placed = analyzePlacement(local, normalized, candidate, req);
        CHECK(placed.canApply && placed.transform && placed.error == PlacementError::None);
        CHECK(placed.transform->flip == mirror && placed.transform->rot == q);
        CHECK(placed.transform->pos == translation - wantedDirection(Vec2(37,-28), q, mirror));
        CHECK(placed.pins.size() == local.pins.size());
        for (std::size_t i = 0; i < local.pins.size(); ++i) {
            const auto legacyWorld = oldTranslation + wantedDirection(original.pins[i].pos[BB], q, mirror);
            CHECK(placed.pins[i].world == legacyWorld);
            CHECK(placed.pins[i].seating == Seating::Seated && placed.pins[i].contact->holeId == local.pins[i].id);
            CHECK(placed.pins[i].contact->busIndex == buses[i]);
        }
    }
}

PartDef loadFixture(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    CHECK(stream);
    const std::string bytes(std::istreambuf_iterator<char>(stream), {});
    Json root;
    StrictJsonError error;
    CHECK(Json::parseStrict(bytes, root, error));
    PartDef def;
    def.isBreadboard = true;
    def.views = 1 << BB;
    std::map<std::string,int> ids;
    for (const auto& p : root["pins"].items()) {
        const auto& at = p["breadboard"];
        CHECK(ids.emplace(p["id"].str(), static_cast<int>(def.pins.size())).second);
        pin(def, p["id"].str(), {at[std::size_t{0}].f(), at[std::size_t{1}].f()});
    }
    for (const auto& bus : root["buses"].items()) {
        auto& b = def.buses.emplace_back();
        for (const auto& id : bus.items()) b.push_back(ids.at(id.str()));
    }
    return def;
}

} // namespace

int main(int argc, char** argv) {
    try {
        CHECK(argc == 2);
        contactsAndPolicy();
        allTransforms(boardFixture());
        std::size_t sockets = 0;
        for (const char* file : {"mini.json", "half+.json", "full+.json", "hust-eic-lesson.json"}) {
            const auto fixture = loadFixture(std::filesystem::path(argv[1]) / file);
            allTransforms(fixture);
            sockets += fixture.pins.size();
        }
        CHECK(sockets == 4200);
        std::cout << "T07 placement: 33,600 transformed baseline sockets, Euclidean boundaries, strict/relaxed seating, ambiguity, occupancy and bus short reports PASS\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
