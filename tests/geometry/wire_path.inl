#include "wire_path.h"

#include <iostream>
#include <limits>
#include <stdexcept>

namespace wire_path_tests {
#define WIRE_CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)

static float lengthOf(const std::vector<Vec2>& points) {
    float length = 0;
    for (size_t i = 1; i < points.size(); ++i) length += dist(points[i-1], points[i]);
    return length;
}

static void stroke() {
    std::vector<Vec2> raw;
    for (int i = 0; i < 10000; ++i) raw.emplace_back(float(i), 80.f * std::sin(i / 140.f));
    const auto sampled = smoothWirePath(raw);
    WIRE_CHECK(sampled.size() > 3 && sampled.size() <= 512);
    WIRE_CHECK(dist(raw.front(), sampled.front()) == 0 && dist(raw.back(), sampled.back()) == 0);
    WIRE_CHECK(lengthOf(sampled) <= lengthOf(raw));
    WIRE_CHECK(smoothWirePath({{1,2}, {1,2}, {1,2}}).size() == 2);
    raw[123].x = std::numeric_limits<float>::quiet_NaN();
    WIRE_CHECK(smoothWirePath(raw).empty());
}

static void convert(int view) {
    Document doc;
    Wire wire;
    wire.view = view;
    wire.id = doc.newId();
    wire.pts = {{0,0}, {1000,0}};
    wire.tidy = true;
    doc.wires.push_back(wire);
    for (float x : {750.f, 250.f}) {
        wire.id = doc.newId();
        wire.pts = {{x,0}, {x,400}};
        doc.wires.push_back(wire);
    }
    Connectivity before, after;
    before.build(doc);
    auto& host = doc.wires.front();
    WIRE_CHECK(setWireFreehand(doc, host, true));
    WIRE_CHECK(host.freehand && !host.tidy && lengthOf(host.pts) > 1000);
    WIRE_CHECK(!setWireFreehand(doc, host, true));
    after.build(doc);
    WIRE_CHECK(before.samePartition(after));
    WIRE_CHECK(setWireFreehand(doc, host, false));
    WIRE_CHECK(!host.freehand && host.pts.size() == 4);
    WIRE_CHECK(host.pts[1].x == 250 && host.pts[2].x == 750);
    WIRE_CHECK(lengthOf(host.pts) == 1000);
    host.view = PCB;
    WIRE_CHECK(!setWireFreehand(doc, host, true));
}

static void history() {
    Document doc;
    WireEnd first, second;
    first.junction = doc.newId();
    second.junction = doc.newId();
    doc.junctions.push_back({first.junction, BB, {0,0}});
    doc.junctions.push_back({second.junction, BB, {1000,0}});
    for (bool style : {true, true, false}) {
        Wire wire;
        wire.id = doc.newId();
        wire.pts = {{0,0}, {1000,0}};
        wire.freehand = style;
        wire.ends[0] = first;
        wire.ends[1] = second;
        markWireAttached(doc, wire, 0);
        markWireAttached(doc, wire, 1);
        doc.wires.push_back(wire);
        WIRE_CHECK(defaultFreehand(doc, first, BB) == style);
        WIRE_CHECK(defaultFreehand(doc, second) == style);
    }
    std::string error;
    const auto snapshot = doc.snapshot();
    markWireAttached(doc, doc.wires[0], 0);
    WIRE_CHECK(defaultFreehand(doc, first, BB) && !defaultFreehand(doc, second, BB));
    WIRE_CHECK(!defaultFreehand(doc, first, SCH) && !defaultFreehand(doc, first, PCB));
    Document clone;
    WIRE_CHECK(clone.deserialize(doc.serialize(), &error));
    WIRE_CHECK(defaultFreehand(clone, first, BB) && !defaultFreehand(clone, second, BB));
    WIRE_CHECK(doc.restoreSnapshot(snapshot, &error));
    WIRE_CHECK(!defaultFreehand(doc, first, BB));
    doc.removeWire(doc.wires.back().id);
    WIRE_CHECK(defaultFreehand(doc, first, BB));
    doc.wires[0].ends[0].attachmentOrder = Document::kMaxObjectId;
    markWireAttached(doc, doc.wires[1], 0);
    WIRE_CHECK(doc.wires[1].ends[0].attachmentOrder > doc.wires[0].ends[0].attachmentOrder);
}

void run() {
    PartInst part;
    for (auto type : {"test_probe", "utp1306", "sdg1032x", "tbs1052b"}) {
        part.type = type;
        WIRE_CHECK(defaultFreehand(part));
    }
    part.type = "resistor";
    WIRE_CHECK(!defaultFreehand(part));
    stroke();
    convert(BB);
    convert(SCH);
    history();
    std::cout << "Wire paths passed\n";
}

#undef WIRE_CHECK
} // namespace wire_path_tests
