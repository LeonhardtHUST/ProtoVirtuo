// T12 checkpoint B — assembly insertion domain regression.
//
// Standalone test (no product CMake lease): it compiles the production document
// model, the shared T10 conductive graph, the assembly capture/insertion module
// and the command module, so every assertion exercises the real code paths a
// GUI/MCP caller uses.
//
// What it proves:
//   1. One `insertAssembly` call is exactly one CommandService commit: one
//      revision bump, one undo step (restoreSnapshot returns byte-identical
//      state), and a rejected insertion leaves the document byte-identical.
//   2. Full ID remap for parts/wires/junctions/notes/annotations/groups/ports;
//      every inserted object belongs to the new assembly instance, exact
//      definition snapshots included, and the document survives save/reopen.
//   3. Fresh local net scopes per insertion: two insertions of the same bundle
//      cannot short through CLK/GND, and each instance keeps the captured
//      conductor partition (global and per-view).
//   4. Per-view placement transforms (anchor/rotation/flip) preserve the internal
//      layout; the breadboard view snaps onto the host's 100 mil socket lattice
//      and reports the support contacts it lands on.
//   5. An explicit port binding to a host pin/wire end connects after insertion
//      (verified through the shared conductive graph) and survives save/reopen;
//      a pure-wire boundary port remains a usable document port and is removed
//      with its target in the same transaction.
//   6. An occupied host hole is refused without a write, and an accidental
//      short through a host breadboard bus is refused by the partition check.
//   7. Groups survive insertion and dissolve without touching ports/scopes.
//   8. A partial copy (re-capturing a subset of an inserted assembly) keeps
//      references and scopes consistent.
//   9. The GUI/MCP JSON front door returns one structured result for preview and
//      apply; preview never modifies the document and predicts the applied IDs.
//
// Run via tests/assembly/run.sh (isolated roots, ≤2 build workers).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "commands/assembly_commands.h"
#include "commands/command_service.h"
#include "connectivity_graph.h"
#include "doc.h"
#include "image.h"
#include "resources/assembly_bundle.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const std::string& what) {
    ++g_checks;
    if (ok) return;
    ++g_failures;
    std::printf("FAIL %s\n", what.c_str());
}

#define CHECK(expr) check((expr), std::string(#expr) + " (line " + std::to_string(__LINE__) + ")")
#define SECTION(name) std::printf("== %s ==\n", name)

// ---------------------------------------------------------------------------
// Fixtures and helpers (same shapes as the checkpoint A test)
// ---------------------------------------------------------------------------

Document reload(const Document& raw) {
    Document exact;
    std::string error;
    pv::ValidationReport report;
    if (!exact.deserialize(raw.serialize(), &error, &report)) {
        std::printf("reload failed: %s\n", error.c_str());
        std::abort();
    }
    return exact;
}

int pinIndex(const PartInst& part, const std::string& pinId) {
    return part.def ? part.def->pinIndex(pinId) : -1;
}

Vec2 pinWorld(const PartInst& part, int view, const std::string& pinId) {
    const int index = pinIndex(part, pinId);
    return index < 0 ? Vec2() : part.pinPos(index, view);
}

void placePinAt(Document& doc, int partId, const std::string& pinId, Vec2 world) {
    PartInst* part = doc.part(partId);
    const int index = pinIndex(*part, pinId);
    for (int view = 0; view < NUM_VIEWS; ++view)
        part->place[view].pos = world - part->place[view].dir(part->def->pins[static_cast<std::size_t>(index)].pos[view]);
}

int addWire(Document& doc, int view, const std::vector<Vec2>& points, const WireEnd& from, const WireEnd& to) {
    Wire wire;
    wire.id = doc.newId();
    wire.view = view;
    wire.pts = points;
    wire.ends[0] = from;
    wire.ends[1] = to;
    doc.wires.push_back(wire);
    return wire.id;
}

WireEnd atPin(const PartInst& part, const std::string& pinId) {
    WireEnd end;
    end.part = part.id;
    end.pin = pinIndex(part, pinId);
    return end;
}

struct BoardFixture {
    Document raw;
    int board = -1;
    int r1 = -1;
    int r2 = -1;
    Vec2 socket1, socket2;
};

BoardFixture makeBoardFixture() {
    BoardFixture fixture;
    fixture.board = fixture.raw.addPart("breadboard", {{"size", "half+"}}, Vec2(1000, 1000)).id;
    const PartInst& board = *fixture.raw.part(fixture.board);
    fixture.socket1 = pinWorld(board, BB, "j1");
    fixture.socket2 = pinWorld(board, BB, "i1");
    fixture.r1 = fixture.raw.addPart("resistor", {{"resistance", "1kΩ"}}, fixture.socket1).id;
    fixture.r2 = fixture.raw.addPart("resistor", {{"resistance", "10kΩ"}}, fixture.socket2).id;
    placePinAt(fixture.raw, fixture.r1, "pin0", fixture.socket1);
    placePinAt(fixture.raw, fixture.r2, "pin0", fixture.socket2);
    return fixture;
}

struct ChainFixture {
    Document raw;
    int r1 = -1;
    int r2 = -1;
    int junction = -1;
    int w1 = -1;
    int w2 = -1;
};

ChainFixture makeChainFixture() {
    ChainFixture fixture;
    fixture.r1 = fixture.raw.addPart("resistor", {{"resistance", "1kΩ"}}, Vec2(0, 0)).id;
    fixture.r2 = fixture.raw.addPart("resistor", {{"resistance", "10kΩ"}}, Vec2(1000, 0)).id;
    const Vec2 a = pinWorld(*fixture.raw.part(fixture.r1), BB, "pin1");
    const Vec2 b = pinWorld(*fixture.raw.part(fixture.r2), BB, "pin0");
    const Vec2 middle((a.x + b.x) / 2, a.y);
    Junction junction;
    junction.id = fixture.raw.newId();
    junction.view = BB;
    junction.at = middle;
    fixture.raw.junctions.push_back(junction);
    fixture.junction = junction.id;
    WireEnd junctionEnd;
    junctionEnd.junction = junction.id;
    fixture.w1 = addWire(fixture.raw, BB, {a, middle}, atPin(*fixture.raw.part(fixture.r1), "pin1"), junctionEnd);
    fixture.w2 = addWire(fixture.raw, BB, {middle, b}, junctionEnd, atPin(*fixture.raw.part(fixture.r2), "pin0"));
    return fixture;
}

struct NamedFixture {
    Document raw;
    int r1 = -1;
    int r2 = -1;
    int r3 = -1;
};

NamedFixture makeNamedFixture() {
    NamedFixture fixture;
    fixture.r1 = fixture.raw.addPart("resistor", {{"resistance", "1kΩ"}}, Vec2(0, 0)).id;
    fixture.r2 = fixture.raw.addPart("resistor", {{"resistance", "10kΩ"}}, Vec2(1000, 0)).id;
    fixture.r3 = fixture.raw.addPart("resistor", {{"resistance", "100kΩ"}}, Vec2(2000, 0)).id;
    pv::NetScope scope{"local-1"};
    fixture.raw.netLabels.push_back({fixture.r1, pinIndex(*fixture.raw.part(fixture.r1), "pin1"), "CLK", scope});
    fixture.raw.netLabels.push_back({fixture.r2, pinIndex(*fixture.raw.part(fixture.r2), "pin0"), "CLK", scope});
    fixture.raw.netLabels.push_back({fixture.r3, pinIndex(*fixture.raw.part(fixture.r3), "pin0"), "CLK", scope});
    return fixture;
}

pv::AssemblyCaptureOptions captureOptions(const std::string& id) {
    pv::AssemblyCaptureOptions options;
    options.bundleId = id;
    options.bundleName = "capture " + id;
    options.bundleVersion = "0.1.0";
    return options;
}

bool captureOk(const Document& document, const pv::AssemblySelection& selection,
               const pv::AssemblyCaptureOptions& opts, pv::AssemblyCapture& capture) {
    pv::ResourceIssues issues;
    const bool ok = pv::captureAssemblySelection(document, selection, opts, capture, issues);
    if (!ok) {
        std::printf("capture failed:\n");
        for (const auto& issue : issues.report().issues)
            std::printf("  %s %s %s\n", issue.code.c_str(), issue.jsonPointer.c_str(), issue.message.c_str());
    }
    return ok;
}

pv::AssemblyBundle bundleOf(const pv::AssemblyCapture& capture) {
    pv::AssemblyBundle bundle;
    pv::ResourceIssues issues;
    if (!pv::makeAssemblyBundle(capture, bundle)) {
        std::printf("makeAssemblyBundle failed\n");
        std::abort();
    }
    return bundle;
}

bool hasIssue(const pv::ValidationReport& report, const char* code) {
    for (const auto& issue : report.issues)
        if (issue.code == code) return true;
    return false;
}

// A row's view transform, default identity (all three views at the anchor).
void setView(pv::AssemblyInsertOptions& options, int view, Vec2 anchor, int rotation = 0, bool flip = false) {
    options.view[view].anchor = anchor;
    options.view[view].rotation = rotation;
    options.view[view].flip = flip;
    options.view[view].explicitAnchor = true;
}

struct InsertOutcome {
    bool ok = false;
    pv::AssemblyInsertResult result;
    pv::ValidationReport report;
    std::string code;
};

InsertOutcome insert(Document& document, const pv::AssemblyBundle& bundle,
                     const pv::AssemblyInsertOptions& options) {
    InsertOutcome outcome;
    pv::ResourceIssues issues;
    outcome.ok = pv::insertAssembly(document, bundle, options, outcome.result, issues);
    outcome.report = issues.report();
    if (!outcome.ok) outcome.code = outcome.result.code;
    if (!outcome.ok) {
        std::printf("insert rejected: %s\n", outcome.code.c_str());
        for (const auto& issue : outcome.report.issues)
            std::printf("  %s %s %s\n", issue.code.c_str(), issue.jsonPointer.c_str(), issue.message.c_str());
    }
    return outcome;
}

InsertOutcome preview(const Document& document, const pv::AssemblyBundle& bundle,
                      const pv::AssemblyInsertOptions& options) {
    InsertOutcome outcome;
    pv::ResourceIssues issues;
    outcome.ok = pv::previewAssemblyInsert(document, bundle, options, outcome.result, issues);
    outcome.report = issues.report();
    if (!outcome.ok) outcome.code = outcome.result.code;
    return outcome;
}

int partIdOf(const pv::AssemblyInsertResult& result, const std::string& localId) {
    for (const auto& object : result.objects)
        if (object.kind == "part" && object.localId == localId) return object.id;
    return 0;
}

int wireIdOf(const pv::AssemblyInsertResult& result, const std::string& localId) {
    for (const auto& object : result.objects)
        if (object.kind == "wire" && object.localId == localId) return object.id;
    return 0;
}

int firstPartId(const pv::AssemblyInsertResult& result) {
    for (const auto& object : result.objects)
        if (object.kind == "part") return object.id;
    return 0;
}

// True when the inserted members' conductor groups are exactly the bundle's
// expected_partition (local references mapped through the insertion result).
bool partitionMatchesEvidence(const Document& document, const pv::AssemblyCapture& capture,
                              const pv::AssemblyInsertResult& result, bool perView, int view) {
    pv::ConductiveGraphRules rules;
    rules.diagnostics = false;
    rules.visualDiagnostics = false;
    const pv::ConductiveGraph graph = pv::ConductiveGraph::extract(document, pv::GraphSemantics::Native, rules);
    const Json& expected = capture.bundle["assembly"]["expected_partition"];
    if (!expected.isArray()) return false;
    std::map<int, int> rootToGroup;
    int group = 0;
    for (const Json& row : expected.items()) {
        int root = -1;
        for (const Json& memberValue : row.items()) {
            const std::string member = memberValue.str();
            int node = -1;
            const std::size_t slash = member.find('/');
            if (slash == std::string::npos) {
                const int wireId = wireIdOf(result, member);
                node = wireId > 0 ? graph.wireNode(wireId) : -1;
            } else {
                const int partId = partIdOf(result, member.substr(0, slash));
                const PartInst* part = document.part(partId);
                const int pin = part && part->def ? part->def->pinIndex(member.substr(slash + 1)) : -1;
                node = pin < 0 ? -1 : graph.pinNode(partId, pin);
            }
            if (node < 0) return false;
            const int nodeRoot = perView && view >= 0 ? graph.viewRoot(view, node) : graph.globalRoot(node);
            if (root < 0) root = nodeRoot;
            else if (root != nodeRoot) return false;
        }
        if (root >= 0) {
            auto inserted = rootToGroup.emplace(root, group);
            if (!inserted.second) return false;
        }
        ++group;
    }
    return true;
}

// Canonical per-view partition signature of the inserted members, for comparing
// two insertions of the same bundle.
std::string partitionSignature(const Document& document, const pv::AssemblyInsertResult& result, int view) {
    pv::ConductiveGraphRules rules;
    rules.diagnostics = false;
    rules.visualDiagnostics = false;
    const pv::ConductiveGraph graph = pv::ConductiveGraph::extract(document, pv::GraphSemantics::Native, rules);
    std::map<int, std::vector<std::string>> groups;
    for (const auto& object : result.objects) {
        if (object.kind == "part") {
            const PartInst* part = document.part(object.id);
            if (!part || !part->def) continue;
            for (int pin = 0; pin < static_cast<int>(part->def->pins.size()); ++pin) {
                const int pinNode = graph.pinNode(object.id, pin);
                if (pinNode < 0) continue;
                groups[graph.viewRoot(view, pinNode)].push_back(object.localId + "/" +
                                                                part->def->pins[static_cast<std::size_t>(pin)].id);
            }
            continue;
        }
        if (object.kind != "wire") continue;
        const int node = graph.wireNode(object.id);
        if (node < 0) continue;
        groups[graph.viewRoot(view, node)].push_back(object.localId);
    }
    std::vector<std::string> rows;
    for (auto& group : groups) {
        std::sort(group.second.begin(), group.second.end());
        std::string row;
        for (const std::string& member : group.second) row += member + ",";
        rows.push_back(row);
    }
    std::sort(rows.begin(), rows.end());
    std::string signature;
    for (const std::string& row : rows) signature += row + ";";
    return signature;
}

bool connected(const Document& document, int partA, const std::string& pinA, int partB,
               const std::string& pinB) {
    pv::ConductiveGraphRules rules;
    rules.diagnostics = false;
    rules.visualDiagnostics = false;
    const pv::ConductiveGraph graph = pv::ConductiveGraph::extract(document, pv::GraphSemantics::Native, rules);
    const PartInst* a = document.part(partA);
    const PartInst* b = document.part(partB);
    if (!a || !b) return false;
    const int nodeA = graph.pinNode(partA, pinIndex(*a, pinA));
    const int nodeB = graph.pinNode(partB, pinIndex(*b, pinB));
    return nodeA >= 0 && nodeB >= 0 && graph.globalRoot(nodeA) == graph.globalRoot(nodeB);
}

int localScopeCount(const Document& document, const std::string& scopeId) {
    int count = 0;
    for (const auto& label : document.netLabels)
        if (!label.scope.global() && label.scope.localId == scopeId) ++count;
    return count;
}

// ---------------------------------------------------------------------------
// 1. One transaction: revision bump, byte-identical undo, full save/reopen
// ---------------------------------------------------------------------------

void oneCheckpointUndoAndRoundTrip() {
    SECTION("one checkpoint, one undo, save/reopen");
    const ChainFixture fixture = makeChainFixture();
    const Document source = reload(fixture.raw);
    pv::AssemblySelection selection;
    selection.parts = {fixture.r1, fixture.r2};
    pv::AssemblyCapture capture;
    CHECK(captureOk(source, selection, captureOptions("insert_chain"), capture));
    CHECK(capture.ok);
    const pv::AssemblyBundle bundle = bundleOf(capture);

    Document host = reload(makeBoardFixture().raw);  // a host with real content and definitions
    const std::string before = host.snapshot();
    const pv::Revision revisionBefore = host.liveRevision();

    pv::AssemblyInsertOptions options;
    setView(options, BB, Vec2(6000, 4000));
    setView(options, SCH, Vec2(9000, 0));
    setView(options, PCB, Vec2(12000, 0));
    const InsertOutcome outcome = insert(host, bundle, options);
    CHECK(outcome.ok);
    if (!outcome.ok) return;
    CHECK(outcome.result.applied);
    CHECK(!outcome.result.noOp);
    CHECK(outcome.report.errorCount == 0);
    CHECK(host.liveRevision() == revisionBefore + 1);
    CHECK(host.snapshot() != before);

    // Everything is remapped and owned by one new assembly instance.
    CHECK(host.parts.size() == 5);   // board + two host resistors + two inserted resistors
    CHECK(host.wires.size() == 2);
    CHECK(host.junctions.size() == 1);
    CHECK(host.assemblyInstances.size() == 1);
    const AssemblyInstance& instance = host.assemblyInstances.front();
    CHECK(instance.id == outcome.result.assemblyInstanceId);
    CHECK(instance.members[AssemblyInstance::Parts].size() == 2);
    CHECK(instance.members[AssemblyInstance::Wires].size() == 2);
    CHECK(instance.members[AssemblyInstance::Junctions].size() == 1);
    CHECK(instance.members[AssemblyInstance::Notes].empty());
    CHECK(instance.members[AssemblyInstance::Annotations].empty());
    CHECK(instance.members[AssemblyInstance::Ports].empty());
    CHECK(instance.scopeIds.empty());

    // Fresh IDs never collide with the host's existing objects.
    std::set<int> ids;
    for (const PartInst& part : host.parts) CHECK(ids.insert(part.id).second);
    for (const Wire& wire : host.wires) CHECK(ids.insert(wire.id).second);
    for (const Junction& junction : host.junctions) CHECK(ids.insert(junction.id).second);
    for (const auto& object : outcome.result.objects) CHECK(object.id > 0);

    // The captured partition is reproduced exactly on the host document.
    CHECK(partitionMatchesEvidence(host, capture, outcome.result, false, -1));

    // Save/reopen (T06 serialize) keeps the assembly, exact definitions and
    // membership intact.
    {
        const std::string text = host.serialize();
        Document reopened;
        std::string error;
        CHECK(reopened.deserialize(text, &error));
        CHECK(reopened.parts.size() == host.parts.size());
        CHECK(reopened.assemblyInstances.size() == 1);
        CHECK(reopened.assemblyInstances.front().members[AssemblyInstance::Parts].size() == 2);
        for (const auto& object : outcome.result.objects) {
            if (object.kind != "part") continue;
            const PartInst* part = reopened.part(object.id);
            CHECK(part != nullptr);
            if (part) CHECK(part->definition != nullptr);
        }
        CHECK(partitionMatchesEvidence(reopened, capture, outcome.result, false, -1));
    }

    // One undo restores byte-identical state (the app's undo path).
    {
        std::string error;
        CHECK(host.restoreSnapshot(before, &error));
        CHECK(host.snapshot() == before);
        CHECK(host.liveRevision() == revisionBefore + 2);  // monotonic, not reused
        CHECK(host.assemblyInstances.empty());
    }

    // A rejected insertion (unknown bundle identity) leaves bytes and revision
    // unchanged: validate on the candidate, commit once.
    {
        const std::string pristine = host.snapshot();
        const pv::Revision revision = host.liveRevision();
        pv::AssemblyBundle broken = bundle;
        broken.ref.contentHash = std::string(64, '0');
        pv::ResourceIssues issues;
        pv::AssemblyInsertResult rejected;
        CHECK(!pv::insertAssembly(host, broken, pv::AssemblyInsertOptions{}, rejected, issues));
        CHECK(hasIssue(issues.report(), "ASSEMBLY_BUNDLE_IDENTITY"));
        CHECK(host.snapshot() == pristine);
        CHECK(host.liveRevision() == revision);
    }
}

// ---------------------------------------------------------------------------
// 2. Two insertions: no name/geometry shorts, equal per-view partitions
// ---------------------------------------------------------------------------

void twoInsertionsDoNotShort() {
    SECTION("two insertions do not short");
    const NamedFixture fixture = makeNamedFixture();
    const Document source = reload(fixture.raw);
    pv::AssemblySelection selection;
    selection.parts = {fixture.r1, fixture.r2};
    pv::AssemblyCapture capture;
    CHECK(captureOk(source, selection, captureOptions("insert_named"), capture));
    CHECK(capture.ok);
    const pv::AssemblyBundle bundle = bundleOf(capture);

    Document host;
    pv::AssemblyInsertOptions first;
    setView(first, BB, Vec2(0, 0));
    setView(first, SCH, Vec2(0, 0));
    setView(first, PCB, Vec2(0, 0));
    const InsertOutcome one = insert(host, bundle, first);
    CHECK(one.ok);
    if (!one.ok) return;

    pv::AssemblyInsertOptions second;
    setView(second, BB, Vec2(10000, 0));
    setView(second, SCH, Vec2(10000, 0));
    setView(second, PCB, Vec2(10000, 0));
    const InsertOutcome two = insert(host, bundle, second);
    CHECK(two.ok);
    if (!two.ok) return;

    CHECK(host.parts.size() == 4);
    CHECK(host.assemblyInstances.size() == 2);
    CHECK(host.netLabels.size() == 4);
    CHECK(host.netLabels[0].scope.localId != host.netLabels[2].scope.localId);
    CHECK(host.netLabels[0].scope.localId != "local-1");
    CHECK(host.netLabels[2].scope.localId != "local-1");
    CHECK(localScopeCount(host, host.netLabels[0].scope.localId) == 2);
    CHECK(localScopeCount(host, host.netLabels[2].scope.localId) == 2);

    // Each instance keeps the captured partition, globally and per view.
    CHECK(partitionMatchesEvidence(host, capture, one.result, false, -1));
    CHECK(partitionMatchesEvidence(host, capture, two.result, false, -1));
    for (int view = 0; view < NUM_VIEWS; ++view) {
        CHECK(partitionSignature(host, one.result, view) == partitionSignature(host, two.result, view));
        CHECK(partitionMatchesEvidence(host, capture, one.result, true, view));
    }

    // The two CLK conductors are separate: no short through the name.
    const int oneR1 = partIdOf(one.result, "r1");
    const int twoR1 = partIdOf(two.result, "r1");
    const PartInst* p1 = host.part(oneR1);
    const PartInst* p2 = host.part(twoR1);
    CHECK(p1 && p2);
    if (p1 && p2) CHECK(!connected(host, oneR1, "pin1", twoR1, "pin1"));
    CHECK(connected(host, oneR1, "pin1", partIdOf(one.result, "r2"), "pin0"));
    CHECK(connected(host, twoR1, "pin1", partIdOf(two.result, "r2"), "pin0"));

    // The whole document still saves and reopens with fresh scopes intact.
    {
        const std::string text = host.serialize();
        Document reopened;
        std::string error;
        CHECK(reopened.deserialize(text, &error));
        CHECK(reopened.parts.size() == 4);
        CHECK(reopened.assemblyInstances.size() == 2);
        CHECK(reopened.assemblyInstances[0].scopeIds.size() == 1);
        CHECK(reopened.assemblyInstances[1].scopeIds.size() == 1);
        CHECK(partitionMatchesEvidence(reopened, capture, one.result, false, -1));
    }

    // Inserting the same bundle onto the first instance's exact positions is
    // refused: the hole is occupied.
    {
        Document occupied = host;
        const std::string pristine = occupied.snapshot();
        const InsertOutcome third = insert(occupied, bundle, first);
        CHECK(!third.ok);
        CHECK(third.code == "ASSEMBLY_HOST_HOLE_OCCUPIED");
        CHECK(occupied.snapshot() == pristine);
    }
}

// ---------------------------------------------------------------------------
// 2b. Per-view rotation/flip transforms preserve the assembly's rigid layout
// ---------------------------------------------------------------------------

void rotatedPlacement() {
    SECTION("per-view rotation and flip");
    const ChainFixture fixture = makeChainFixture();
    const Document source = reload(fixture.raw);
    pv::AssemblySelection selection;
    selection.parts = {fixture.r1, fixture.r2};
    pv::AssemblyCapture capture;
    CHECK(captureOk(source, selection, captureOptions("insert_rotated"), capture));
    CHECK(capture.ok);
    if (!capture.ok) return;

    const Vec2 sourceA = pinWorld(*source.part(fixture.r1), BB, "pin0");
    const Vec2 sourceB = pinWorld(*source.part(fixture.r2), BB, "pin1");
    const float sourceSpan = dist(sourceA, sourceB);

    Document host;
    pv::AssemblyInsertOptions options;
    setView(options, BB, Vec2(500, 600), 90);
    setView(options, SCH, Vec2(2000, 0), 180, true);
    setView(options, PCB, Vec2(-3000, 1000), 270);
    const InsertOutcome outcome = insert(host, bundleOf(capture), options);
    CHECK(outcome.ok);
    if (!outcome.ok) return;

    // Rigid transform: distances inside the assembly are unchanged.
    const int r1 = partIdOf(outcome.result, "r1");
    const int r2 = partIdOf(outcome.result, "r2");
    const PartInst* p1 = host.part(r1);
    const PartInst* p2 = host.part(r2);
    CHECK(p1 && p2);
    if (p1 && p2) {
        CHECK(std::fabs(dist(p1->pinPos(0, BB), p2->pinPos(1, BB)) - sourceSpan) <= .05f);
        CHECK(std::fabs(dist(p1->pinPos(0, SCH), p2->pinPos(1, SCH)) - sourceSpan) <= .05f);
        CHECK(std::fabs(dist(p1->pinPos(0, PCB), p2->pinPos(1, PCB)) - sourceSpan) <= .05f);
    }
    CHECK(connected(host, r1, "pin1", r2, "pin0"));
    CHECK(partitionMatchesEvidence(host, capture, outcome.result, false, -1));

    // A different per-view transform must not change which members are grouped
    // in a view: rigid per-view transforms preserve the internal partitions.
    {
        Document rotatedHost;
        pv::AssemblyInsertOptions other;
        setView(other, BB, Vec2(100, 100), 180, true);
        setView(other, SCH, Vec2(-500, 900), 90);
        setView(other, PCB, Vec2(7000, -2000), 180);
        const InsertOutcome rotated = insert(rotatedHost, bundleOf(capture), other);
        CHECK(rotated.ok);
        if (rotated.ok) {
            for (int view = 0; view < NUM_VIEWS; ++view)
                CHECK(partitionSignature(host, outcome.result, view) ==
                      partitionSignature(rotatedHost, rotated.result, view));
        }
    }

    {
        const std::string text = host.serialize();
        Document reopened;
        std::string error;
        CHECK(reopened.deserialize(text, &error));
        CHECK(connected(reopened, r1, "pin1", r2, "pin0"));
    }

    // A template whose grid does not allow the requested rotation is refused
    // rather than written into a placement the native reader would reject.
    {
        const BoardFixture boardFixture = makeBoardFixture();
        const Document boardSource = reload(boardFixture.raw);
        pv::AssemblySelection boardSelection;
        boardSelection.parts = {boardFixture.board, boardFixture.r1};
        pv::AssemblyCapture boardCapture;
        CHECK(captureOk(boardSource, boardSelection, captureOptions("insert_board_rotation"), boardCapture));
        CHECK(boardCapture.ok);
        if (boardCapture.ok) {
            std::set<int> allowed;
            for (const Json& row : boardCapture.bundle["resources"].items()) {
                if (row["kind"].str() != "template") continue;
                for (const Json& rotation : row["document"]["grid"]["rotations"].items())
                    allowed.insert(rotation.i());
            }
            const bool allAllowed = allowed.size() == 4;
            if (!allAllowed) {
                int forbidden = 90;
                for (int candidate : {90, 180, 270})
                    if (!allowed.count(candidate)) forbidden = candidate;
                Document boardHost;
                pv::AssemblyInsertOptions boardOptions;
                setView(boardOptions, BB, Vec2(0, 0), forbidden);
                const InsertOutcome rejected = insert(boardHost, bundleOf(boardCapture), boardOptions);
                CHECK(!rejected.ok);
                CHECK(rejected.code == "ASSEMBLY_TEMPLATE_PLACEMENT_UNSUPPORTED");
                CHECK(boardHost.parts.empty());
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 3. Occupied holes, host lattice landing and accidental host-bus shorts
// ---------------------------------------------------------------------------

void occupiedHoleAndHostGrid() {
    SECTION("occupied hole refused, exact host lattice landing");
    // Assembly: one resistor whose pin0 sits at its bundle origin.
    Document source;
    const int assemblyResistor = source.addPart("resistor", {{"resistance", "1kΩ"}}, Vec2(0, 0)).id;
    placePinAt(source, assemblyResistor, "pin0", Vec2(0, 0));
    const Document exactSource = reload(source);
    pv::AssemblySelection selection;
    selection.parts = {assemblyResistor};
    pv::AssemblyCapture capture;
    CHECK(captureOk(exactSource, selection, captureOptions("insert_resistor"), capture));
    CHECK(capture.ok);
    const pv::AssemblyBundle bundle = bundleOf(capture);

    // Host: a breadboard with an existing resistor in socket j1.
    const BoardFixture boardFixture = makeBoardFixture();
    Document host = reload(boardFixture.raw);
    const Vec2 socket = pinWorld(*host.part(boardFixture.board), BB, "j1");

    // Off-grid anchor near the occupied socket: snapped exactly onto the socket
    // and then refused because the host resistor already occupies that hole.
    {
        pv::AssemblyInsertOptions options;
        setView(options, BB, socket + Vec2(37, 37));
        const std::string pristine = host.snapshot();
        const pv::Revision revision = host.liveRevision();
        const InsertOutcome rejected = insert(host, bundle, options);
        CHECK(!rejected.ok);
        CHECK(rejected.code == "ASSEMBLY_HOST_HOLE_OCCUPIED");
        CHECK(host.snapshot() == pristine);
        CHECK(host.liveRevision() == revision);
        const InsertOutcome previewed = preview(host, bundle, options);
        CHECK(!previewed.ok);
        CHECK(previewed.code == "ASSEMBLY_HOST_HOLE_OCCUPIED");
        CHECK(host.snapshot() == pristine);
    }

    // The same bundle into an *empty* socket lands exactly on the host hole and
    // reports the support contact.
    {
        Document emptyBoard = reload(Document());
        const int board = emptyBoard.addPart("breadboard", {{"size", "half+"}}, Vec2(1000, 1000)).id;
        Document exactBoard = reload(emptyBoard);
        const Vec2 socket2 = pinWorld(*exactBoard.part(board), BB, "j1");
        pv::AssemblyInsertOptions options;
        setView(options, BB, socket2 + Vec2(37, 37));
        const InsertOutcome outcome = insert(exactBoard, bundle, options);
        CHECK(outcome.ok);
        if (outcome.ok) {
            const int inserted = firstPartId(outcome.result);
            CHECK(inserted > 0);
            const PartInst* part = exactBoard.part(inserted);
            CHECK(part != nullptr);
            if (part) CHECK(dist(part->pinPos(0, BB), socket2) <= .01f);
            bool support = false;
            for (const auto& contact : outcome.result.hostContacts)
                if (contact.support) support = true;
            CHECK(support);
            CHECK(!outcome.result.requiredSupportContacts.empty());
            CHECK(outcome.result.partitionMatched);
        }
    }

    // A host board placed off the world lattice still defines the socket grid:
    // the anchor is snapped to the board's own phase so the pin lands exactly.
    {
        Document shiftedRaw;
        const int shiftedBoard =
            shiftedRaw.addPart("breadboard", {{"size", "half+"}}, Vec2(1037, 1063)).id;
        Document shifted = reload(shiftedRaw);
        const Vec2 shiftedSocket = pinWorld(*shifted.part(shiftedBoard), BB, "j1");
        pv::AssemblyInsertOptions shiftedOptions;
        setView(shiftedOptions, BB, shiftedSocket + Vec2(13, 17));
        const InsertOutcome shiftedOutcome = insert(shifted, bundle, shiftedOptions);
        CHECK(shiftedOutcome.ok);
        if (shiftedOutcome.ok) {
            const int inserted = firstPartId(shiftedOutcome.result);
            const PartInst* part = shifted.part(inserted);
            CHECK(part != nullptr);
            if (part) CHECK(dist(part->pinPos(0, BB), shiftedSocket) <= .01f);
        }
    }

    // Two source resistors on the same breadboard bus in the host: the host bus
    // would join two captured conductors, so insertion must refuse.
    {
        Document source2;
        const int r1 = source2.addPart("resistor", {{"resistance", "1kΩ"}}, Vec2(0, 0)).id;
        const int r2 = source2.addPart("resistor", {{"resistance", "10kΩ"}}, Vec2(0, 0)).id;
        placePinAt(source2, r1, "pin0", Vec2(0, 0));
        placePinAt(source2, r2, "pin0", boardFixture.socket2 - boardFixture.socket1);
        const Document exactSource2 = reload(source2);
        pv::AssemblySelection pair;
        pair.parts = {r1, r2};
        pv::AssemblyCapture pairCapture;
        CHECK(captureOk(exactSource2, pair, captureOptions("insert_pair"), pairCapture));
        CHECK(pairCapture.ok);

        Document busHost = reload(Document());
        const int board = busHost.addPart("breadboard", {{"size", "half+"}}, Vec2(1000, 1000)).id;
        Document exactBusHost = reload(busHost);
        const Vec2 busSocket1 = pinWorld(*exactBusHost.part(board), BB, "j1");
        const Vec2 busSocket2 = pinWorld(*exactBusHost.part(board), BB, "i1");
        const Vec2 delta = busSocket2 - busSocket1;
        CHECK(dist(delta, boardFixture.socket2 - boardFixture.socket1) <= .01f);

        pv::AssemblyInsertOptions options;
        setView(options, BB, busSocket1);
        const std::string pristine = exactBusHost.snapshot();
        const InsertOutcome rejected = insert(exactBusHost, bundleOf(pairCapture), options);
        CHECK(!rejected.ok);
        CHECK(rejected.code == "ASSEMBLY_INSERT_PARTITION_MISMATCH");
        CHECK(exactBusHost.snapshot() == pristine);
    }
}

// ---------------------------------------------------------------------------
// 4. Explicit port bindings connect and survive save/reopen
// ---------------------------------------------------------------------------

void portBindings() {
    SECTION("explicit port binding connects");
    // Host master: one resistor at the origin.
    Document hostRaw;
    const int hostResistor = hostRaw.addPart("resistor", {{"resistance", "10kΩ"}}, Vec2(0, 0)).id;
    Document host = reload(hostRaw);
    const Vec2 hostPin = pinWorld(*host.part(hostResistor), BB, "pin0");

    // Pin port: an assembly resistor touching the host resistor in the source
    // document becomes a boundary pin port.
    {
        Document sourceRaw = hostRaw;
        const int assemblyResistor = sourceRaw.addPart("resistor", {{"resistance", "1kΩ"}}, Vec2(2000, 0)).id;
        const Vec2 contact = pinWorld(*sourceRaw.part(hostResistor), BB, "pin0");
        placePinAt(sourceRaw, assemblyResistor, "pin1", contact);
        const Document exactSource = reload(sourceRaw);
        pv::AssemblySelection selection;
        selection.parts = {assemblyResistor};
        pv::AssemblyCapture capture;
        CHECK(captureOk(exactSource, selection, captureOptions("pin_port"), capture));
        CHECK(capture.ok);
        CHECK(capture.summary.ports == 1);
        CHECK(!capture.boundary.empty());
        if (!capture.ok || capture.boundary.empty()) return;
        const std::string portLocal = capture.boundary.front().portId;
        CHECK(!portLocal.empty());

        Document document = reload(hostRaw);
        pv::AssemblyInsertOptions options;
        setView(options, BB, Vec2(4000, 4000));  // deliberately wrong; the binding wins
        pv::AssemblyPortTarget target;
        target.port = portLocal;
        target.view = BB;
        target.hostPart = hostResistor;
        target.hostPin = "pin0";
        options.portBindings.push_back(target);

        const InsertOutcome outcome = insert(document, bundleOf(capture), options);
        CHECK(outcome.ok);
        if (!outcome.ok) return;
        CHECK(outcome.result.portBindings.size() == 1);
        if (!outcome.result.portBindings.empty()) {
            CHECK(outcome.result.portBindings.front().hostBound);
            CHECK(outcome.result.portBindings.front().connected);
            CHECK(outcome.result.portBindings.front().contact == "pin_contact");
        }
        const int inserted = firstPartId(outcome.result);
        CHECK(inserted > 0);
        if (inserted > 0) {
            CHECK(connected(document, inserted, "pin1", hostResistor, "pin0"));
            CHECK(dist(pinWorld(*document.part(inserted), BB, "pin1"), hostPin) <= .01f);
        }

        // Save/reopen: the port and the contact survive.
        const std::string text = document.serialize();
        Document reopened;
        std::string error;
        CHECK(reopened.deserialize(text, &error));
        CHECK(reopened.ports.size() == 1);
        CHECK(connected(reopened, inserted, "pin1", hostResistor, "pin0"));
        CHECK(reopened.ports.front().pin.part == inserted);
    }

    // Wire-end port: a captured wire that used to reach the host resistor keeps
    // a wire-end port; the explicit bindings attaches it to the host pin.
    {
        Document sourceRaw = hostRaw;
        const int assemblyResistor = sourceRaw.addPart("resistor", {{"resistance", "1kΩ"}}, Vec2(2000, 0)).id;
        const Vec2 a = pinWorld(*sourceRaw.part(assemblyResistor), BB, "pin1");
        const Vec2 b = pinWorld(*sourceRaw.part(hostResistor), BB, "pin0");
        const int wire = addWire(sourceRaw, BB, {a, b}, atPin(*sourceRaw.part(assemblyResistor), "pin1"),
                                 atPin(*sourceRaw.part(hostResistor), "pin0"));
        const Document exactSource = reload(sourceRaw);
        pv::AssemblySelection selection;
        selection.parts = {assemblyResistor};
        selection.wires = {wire};
        pv::AssemblyCapture capture;
        CHECK(captureOk(exactSource, selection, captureOptions("wire_port"), capture));
        CHECK(capture.ok);
        CHECK(capture.summary.ports == 1);
        if (!capture.ok || capture.boundary.empty()) return;
        const std::string portLocal = capture.boundary.front().portId;

        Document document = reload(hostRaw);
        pv::AssemblyInsertOptions options;
        setView(options, BB, Vec2(6000, 0));
        pv::AssemblyPortTarget target;
        target.port = portLocal;
        target.view = BB;
        target.hostPart = hostResistor;
        target.hostPin = "pin0";
        options.portBindings.push_back(target);
        const InsertOutcome outcome = insert(document, bundleOf(capture), options);
        CHECK(outcome.ok);
        if (!outcome.ok) return;
        CHECK(outcome.result.portBindings.size() == 1);
        if (!outcome.result.portBindings.empty()) {
            CHECK(outcome.result.portBindings.front().connected);
            CHECK(outcome.result.portBindings.front().contact == "wire_attachment");
        }
        const int inserted = firstPartId(outcome.result);
        CHECK(inserted > 0);
        if (inserted > 0) {
            CHECK(connected(document, inserted, "pin1", hostResistor, "pin0"));
        }
        {
            const std::string text = document.serialize();
            Document reopened;
            std::string error;
            CHECK(reopened.deserialize(text, &error));
            CHECK(connected(reopened, inserted, "pin1", hostResistor, "pin0"));
        }

        // A wire-end port can also bind a host wire end; the exact endpoint
        // coincidence is the free-end contact rule.
        {
            Document wireHostRaw = reload(hostRaw);
            const Vec2 hostStart = pinWorld(*wireHostRaw.part(hostResistor), BB, "pin1");
            const int hostWire = addWire(wireHostRaw, BB, {hostStart, hostStart + Vec2(500, 0)},
                                         atPin(*wireHostRaw.part(hostResistor), "pin1"), WireEnd{});
            const Document exactWireHost = reload(wireHostRaw);
            Document document = exactWireHost;
            pv::AssemblyInsertOptions wireOptions;
            setView(wireOptions, BB, Vec2(-4000, 2000));
            pv::AssemblyPortTarget wireTarget;
            wireTarget.port = portLocal;
            wireTarget.view = BB;
            wireTarget.hostWire = hostWire;
            wireTarget.hostEnd = 1;
            wireOptions.portBindings.push_back(wireTarget);
            const InsertOutcome outcome = insert(document, bundleOf(capture), wireOptions);
            CHECK(outcome.ok);
            if (outcome.ok) {
                CHECK(outcome.result.portBindings.size() == 1);
                if (!outcome.result.portBindings.empty()) {
                    CHECK(outcome.result.portBindings.front().hostBound);
                    CHECK(outcome.result.portBindings.front().hostKind == "wire_end");
                    CHECK(outcome.result.portBindings.front().connected);
                    CHECK(outcome.result.portBindings.front().contact == "free_end_contact");
                }
                const int inserted = firstPartId(outcome.result);
                CHECK(inserted > 0);
                if (inserted > 0) CHECK(connected(document, inserted, "pin1", hostResistor, "pin1"));
                const std::string text = document.serialize();
                Document reopened;
                std::string error;
                CHECK(reopened.deserialize(text, &error));
                if (inserted > 0) CHECK(connected(reopened, inserted, "pin1", hostResistor, "pin1"));
            }
        }

        // A wrong host target is a structured rejection, not a silent miss.
        {
            Document broken = reload(hostRaw);
            const std::string pristine = broken.snapshot();
            pv::AssemblyInsertOptions bad = options;
            bad.portBindings.front().hostPart = 999999;
            const InsertOutcome rejected = insert(broken, bundleOf(capture), bad);
            CHECK(!rejected.ok);
            CHECK(broken.snapshot() == pristine);
        }
    }
}

// ---------------------------------------------------------------------------
// 5. Pure-wire boundary port stays usable; deleting its target stays consistent
// ---------------------------------------------------------------------------

void pureWirePort() {
    SECTION("pure-wire boundary port");
    const ChainFixture fixture = makeChainFixture();
    const Document source = reload(fixture.raw);
    pv::AssemblySelection selection;
    selection.wires = {fixture.w1};
    pv::AssemblyCapture capture;
    CHECK(captureOk(source, selection, captureOptions("insert_pure_wire"), capture));
    CHECK(capture.ok);
    CHECK(capture.summary.parts == 0);
    CHECK(capture.summary.ports == 2);
    const pv::AssemblyBundle bundle = bundleOf(capture);

    Document host;
    pv::AssemblyInsertOptions options;
    setView(options, BB, Vec2(2000, 2000));
    const InsertOutcome outcome = insert(host, bundle, options);
    CHECK(outcome.ok);
    if (!outcome.ok) return;
    CHECK(host.parts.empty());
    CHECK(host.wires.size() == 2);
    CHECK(host.ports.size() == 2);
    CHECK(host.assemblyInstances.size() == 1);
    CHECK(host.assemblyInstances.front().members[AssemblyInstance::Ports].size() == 2);

    // Ports resolve to inserted wire ends (metadata, no hidden conductor).
    std::set<int> wireIds;
    for (const Wire& wire : host.wires) wireIds.insert(wire.id);
    for (const DocumentPort& port : host.ports) {
        CHECK(!port.pin.attached());
        CHECK(wireIds.count(port.wire) == 1);
        CHECK(port.end == 0 || port.end == 1);
    }

    // Save/reopen keeps both ports usable.
    {
        const std::string text = host.serialize();
        Document reopened;
        std::string error;
        CHECK(reopened.deserialize(text, &error));
        CHECK(reopened.ports.size() == 2);
        for (const DocumentPort& port : reopened.ports) CHECK(reopened.wire(port.wire) != nullptr);
    }

    // Deleting a port target removes the port and the assembly membership in the
    // same transaction; the document still saves and reopens.
    {
        const int target = host.ports.front().wire;
        host.removeWire(target);
        CHECK(host.wires.size() == 1);
        CHECK(host.ports.size() == 1);
        CHECK(host.ports.front().wire != target);
        const AssemblyInstance& instance = host.assemblyInstances.front();
        CHECK(instance.members[AssemblyInstance::Wires].size() == 1);
        CHECK(instance.members[AssemblyInstance::Ports].size() == 1);
        CHECK(std::find(instance.members[AssemblyInstance::Wires].begin(),
                        instance.members[AssemblyInstance::Wires].end(),
                        target) == instance.members[AssemblyInstance::Wires].end());
        const std::string text = host.serialize();
        Document reopened;
        std::string error;
        CHECK(reopened.deserialize(text, &error));
        CHECK(reopened.ports.size() == 1);
    }
}

// ---------------------------------------------------------------------------
// 6. Groups remap and dissolve without touching scopes or ports
// ---------------------------------------------------------------------------

void groupsAndUngroup() {
    SECTION("groups remap and ungroup");
    const ChainFixture fixture = makeChainFixture();
    const Document source = reload(fixture.raw);
    pv::AssemblySelection selection;
    selection.parts = {fixture.r1, fixture.r2};
    pv::AssemblyCapture capture;
    CHECK(captureOk(source, selection, captureOptions("insert_groups"), capture));
    CHECK(capture.ok);

    Json grouped = capture.bundle;
    Json* assembly = grouped.findMember("assembly");
    CHECK(assembly != nullptr);
    if (!assembly) return;
    Json groups = Json::array();
    Json group = Json::object();
    group.set("local_id", "g1");
    Json members = Json::array();
    members.push(capture.partLocalIds.at(fixture.r1));
    members.push(capture.partLocalIds.at(fixture.r2));
    group.set("parts", std::move(members));
    groups.push(std::move(group));
    assembly->set("groups", std::move(groups));

    pv::AssemblyBundle bundle;
    pv::ResourceIssues issues;
    CHECK(pv::readAssemblyBundle(grouped, bundle, issues));
    if (!bundle.valid()) return;

    Document host;
    pv::AssemblyInsertOptions options;
    setView(options, BB, Vec2(0, 0));
    const InsertOutcome outcome = insert(host, bundle, options);
    CHECK(outcome.ok);
    if (!outcome.ok) return;

    const int r1 = partIdOf(outcome.result, "r1");
    const int r2 = partIdOf(outcome.result, "r2");
    const PartInst* p1 = host.part(r1);
    const PartInst* p2 = host.part(r2);
    CHECK(p1 && p2 && p1->group > 0 && p1->group == p2->group);
    const int groupId = p1 ? p1->group : 0;
    bool groupReported = false;
    for (const auto& object : outcome.result.objects)
        if (object.kind == "group" && object.id == groupId) groupReported = true;
    CHECK(groupReported);
    const std::string beforeUngroup = host.snapshot();
    const std::vector<NetLabel> labelsBefore = host.netLabels;

    host.ungroup(groupId);
    CHECK(host.part(r1)->group == 0);
    CHECK(host.part(r2)->group == 0);
    CHECK(host.netLabels.size() == labelsBefore.size());
    for (std::size_t i = 0; i < labelsBefore.size(); ++i) {
        CHECK(host.netLabels[i].scope.localId == labelsBefore[i].scope.localId);
        CHECK(host.netLabels[i].name == labelsBefore[i].name);
    }
    CHECK(host.snapshot() != beforeUngroup);
    CHECK(partitionMatchesEvidence(host, capture, outcome.result, false, -1));
    {
        const std::string text = host.serialize();
        Document reopened;
        std::string error;
        CHECK(reopened.deserialize(text, &error));
        CHECK(reopened.parts.size() == 2);
        CHECK(reopened.part(r1)->group == 0);
    }
}

// ---------------------------------------------------------------------------
// 7. Partial copy: re-capturing a subset of an inserted assembly
// ---------------------------------------------------------------------------

void partialCopyKeepsScopes() {
    SECTION("partial copy keeps scopes");
    const NamedFixture fixture = makeNamedFixture();
    const Document source = reload(fixture.raw);
    pv::AssemblySelection selection;
    selection.parts = {fixture.r1, fixture.r2};
    pv::AssemblyCapture capture;
    CHECK(captureOk(source, selection, captureOptions("insert_partial"), capture));
    CHECK(capture.ok);

    Document host;
    pv::AssemblyInsertOptions options;
    setView(options, BB, Vec2(0, 0));
    const InsertOutcome outcome = insert(host, bundleOf(capture), options);
    CHECK(outcome.ok);
    if (!outcome.ok) return;
    const int r1 = partIdOf(outcome.result, "r1");
    const int r2 = partIdOf(outcome.result, "r2");
    const std::string insertedScope = host.netLabels.front().scope.localId;

    pv::AssemblySelection subset;
    subset.parts = {r1};
    pv::AssemblyCapture reCapture;
    CHECK(captureOk(host, subset, captureOptions("partial_copy"), reCapture));
    CHECK(reCapture.ok);
    if (!reCapture.ok) return;
    // A copied subset gets its own fresh bundle-local scope, never the live one.
    for (const Json& label : reCapture.bundle["assembly"]["named_nets"].items()) {
        CHECK(label["net_scope"]["kind"].str() == "local");
        CHECK(label["net_scope"]["id"].str() != insertedScope);
        CHECK(label["net_scope"]["id"].str() != "local-1");
    }
    CHECK(reCapture.summary.parts == 1);

    // Re-capturing the whole inserted assembly reproduces the source conductor
    // partition: checkpoint A's source/candidate equality still holds.
    pv::AssemblySelection both;
    both.parts = {r1, r2};
    pv::AssemblyCapture full;
    CHECK(captureOk(host, both, captureOptions("inserted_equality"), full));
    CHECK(full.ok);
    CHECK(full.summary.parts == 2);
    CHECK(full.summary.conductors == capture.summary.conductors);
    for (const Json& label : full.bundle["assembly"]["named_nets"].items())
        CHECK(label["net_scope"]["id"].str() != insertedScope);
}

// ---------------------------------------------------------------------------
// 8. GUI/MCP front door: structured result, preview does not modify
// ---------------------------------------------------------------------------

Json insertArguments(const pv::AssemblyCapture& capture, const std::string& anchor) {
    Json arguments = Json::object();
    arguments.set("bundle", capture.bundle);
    Json views = Json::object();
    Json pose = Json::object();
    Json point = Json::array();
    point.push(anchor == "origin" ? 0.0 : 3000.0);
    point.push(0.0);
    pose.set("anchor", std::move(point));
    views.set("breadboard", pose);
    arguments.set("views", std::move(views));
    return arguments;
}

void commandLayer() {
    SECTION("GUI/MCP insertion command");
    const ChainFixture fixture = makeChainFixture();
    const Document source = reload(fixture.raw);
    pv::AssemblySelection selection;
    selection.parts = {fixture.r1, fixture.r2};
    pv::AssemblyCapture capture;
    CHECK(captureOk(source, selection, captureOptions("insert_command"), capture));
    CHECK(capture.ok);

    Document host;
    const std::string pristine = host.snapshot();
    const pv::Revision revision = host.liveRevision();
    pv::AssemblyInsertResult previewResult;
    pv::AssemblyCommandResult previewCommand;
    CHECK(pv::runAssemblyInsert(host, insertArguments(capture, "offset"), previewResult, previewCommand));
    CHECK(host.snapshot() == pristine);
    CHECK(host.liveRevision() == revision);
    CHECK(previewCommand.ok);
    CHECK(previewCommand.value["preview"].boolean());
    CHECK(previewCommand.value["command"].str() == pv::kAssemblyInsertCommand);
    CHECK(previewCommand.value["ok"].boolean());
    CHECK(previewCommand.value["inserted"]["parts"].size() == 2);
    CHECK(previewCommand.value["inserted"]["wires"].size() == 2);
    CHECK(previewCommand.value["inserted"]["junctions"].size() == 1);
    CHECK(previewCommand.value["partition"]["matched"].boolean());
    const int predictedPart = static_cast<int>(previewCommand.value["inserted"]["parts"][std::size_t{0}]["id"].num());

    // Apply: same IDs as the preview, one revision bump, one committed result.
    Json applyArguments = insertArguments(capture, "offset");
    applyArguments.set("apply", true);
    pv::AssemblyInsertResult applied;
    pv::AssemblyCommandResult appliedCommand;
    CHECK(pv::runAssemblyInsert(host, applyArguments, applied, appliedCommand));
    CHECK(appliedCommand.ok);
    CHECK(!appliedCommand.value["preview"].boolean());
    CHECK(appliedCommand.value["ok"].boolean());
    CHECK(appliedCommand.value["revision"]["applied"].boolean());
    CHECK(appliedCommand.value["revision"]["after"].num() == static_cast<double>(revision + 1));
    CHECK(host.liveRevision() == revision + 1);
    CHECK(applied.applied);
    CHECK(appliedCommand.value["inserted"]["parts"][std::size_t{0}]["id"].num() ==
          static_cast<double>(predictedPart));
    CHECK(appliedCommand.value["inserted"]["wires"].size() == 2);
    CHECK(appliedCommand.value["inserted"]["junctions"].size() == 1);
    CHECK(appliedCommand.value["issues"]["ok"].boolean());

    // A second apply at the same place is refused without touching the document.
    {
        const std::string before = host.snapshot();
        pv::AssemblyInsertResult rejected;
        pv::AssemblyCommandResult rejectedCommand;
        CHECK(!pv::runAssemblyInsert(host, applyArguments, rejected, rejectedCommand));
        CHECK(!rejectedCommand.ok);
        CHECK(!rejectedCommand.value["ok"].boolean());
        CHECK(rejectedCommand.value["preview"].boolean() == false);
        CHECK(host.snapshot() == before);
    }

    // Malformed arguments are stable command failures, not crashes.
    {
        Json arguments = Json::object();
        arguments.set("bundle", "nope");
        pv::AssemblyInsertResult ignored;
        pv::AssemblyCommandResult malformed;
        CHECK(!pv::runAssemblyInsert(host, arguments, ignored, malformed));
        CHECK(!malformed.ok);
        CHECK(!malformed.value["ok"].boolean());
        CHECK(!malformed.value["issues"]["issues"].items().empty());
    }
    {
        Json arguments = insertArguments(capture, "origin");
        arguments.set("apply", true);
        arguments.set("preview", true);
        pv::AssemblyInsertResult ignored;
        pv::AssemblyCommandResult conflict;
        CHECK(!pv::runAssemblyInsert(host, arguments, ignored, conflict));
        CHECK(!conflict.ok);
    }
}

}  // namespace

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    std::printf("T12 assembly insertion domain regression\n");
    oneCheckpointUndoAndRoundTrip();
    twoInsertionsDoNotShort();
    rotatedPlacement();
    occupiedHoleAndHostGrid();
    portBindings();
    pureWirePort();
    groupsAndUngroup();
    partialCopyKeepsScopes();
    commandLayer();
    std::printf("%d checks, %d failure(s)\n", g_checks, g_failures);
    if (g_failures == 0) std::printf("PASS pv_assembly_insert_test\n");
    return g_failures == 0 ? 0 : 1;
}
