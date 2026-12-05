// T12 checkpoint A — assembly capture domain regression.
//
// Standalone test (no product CMake lease): it compiles the production document
// model, the shared T10 conductive graph, the assembly capture module and the
// read-only assembly command module, so every assertion exercises the real
// code paths a GUI/MCP caller will use.
//
// What it proves:
//   1. A selection that is joined through a breadboard's *implicit internal
//      bus* and through a *wire/junction chain* is captured completely: the
//      chain wires and the junction are pulled in, and the board's bus is
//      either included as a required support or the capture is rejected.
//   2. The support preview distinguishes a partition-required support from a
//      part a selection merely sits on (physical support) and never drops a
//      required one silently.
//   3. A scoped named net never pulls a foreign part into the closure; the cut
//      is reported as a boundary and the bundle keeps the name in a fresh,
//      bundle-local scope (two insertions cannot short through the name).
//   4. A pure-wire selection is representable: detached attachments become
//      wire-end ports and the bundle carries no parts at all.
//   5. A source/candidate conductor partition mismatch and any other
//      unrepresentable input reject the capture; the rejection leaves the
//      source document byte-identical and publishes no partial bundle.
//   6. The capture is deterministic: the canonical bundle, its content hash and
//      the capture manifest digest are identical across repeated captures of
//      the same document and selection.
//   7. The assembly bundle domain validator rejects dangling wire/port refs and
//      duplicate local IDs.
//   8. The command layer returns the same structured result for GUI and MCP,
//      including the support preview on rejection.
//
// Run via tests/assembly/run.sh (isolated roots, ≤2 build workers).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "commands/assembly_commands.h"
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
// Fixtures
// ---------------------------------------------------------------------------

// Serializes a classic in-memory document and reloads it natively. The reload
// binds an exact definition snapshot to every part and is the realistic source
// of a capture (a saved/opened v4 document).
Document reload(const Document& raw) {
    Document exact;
    std::string error;
    pv::ValidationReport report;
    const std::string text = raw.serialize();
    if (!exact.deserialize(text, &error, &report)) {
        std::printf("reload failed: %s\n", error.c_str());
        for (const auto& issue : report.issues)
            std::printf("  %s %s %s\n", issue.code.c_str(), issue.jsonPointer.c_str(), issue.message.c_str());
        std::abort();
    }
    return exact;
}

int pinIndex(const PartInst& part, const std::string& pinId) {
    if (!part.def) return -1;
    return part.def->pinIndex(pinId);
}

Vec2 pinWorld(const PartInst& part, int view, const std::string& pinId) {
    const int index = pinIndex(part, pinId);
    return index < 0 ? Vec2() : part.pinPos(index, view);
}

// Moves a part so one of its pins lands exactly on `world` in the BB view.
void placePinAt(Document& doc, int partId, const std::string& pinId, Vec2 world) {
    PartInst* part = doc.part(partId);
    const int index = pinIndex(*part, pinId);
    for (int view = 0; view < NUM_VIEWS; ++view)
        part->place[view].pos = world - part->place[view].dir(part->def->pins[static_cast<std::size_t>(index)].pos[view]);
}

struct BoardFixture {
    Document raw;
    int board = -1;
    int r1 = -1;
    int r2 = -1;
    Vec2 socket1, socket2;
};

// Two resistors whose pin 0 sits in two sockets of the *same* breadboard column
// bus. The only connection between the two selected parts is the board's
// internal bus, so the board is a required support.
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

// R1.pin1 --- w1 --- junction --- w2 --- R2.pin0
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

// Three parts sharing one local-scope net name. R3 is not selected: the name
// must not pull it in, but the cut has to be reported.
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

// ---------------------------------------------------------------------------
// Bundle inspection helpers
// ---------------------------------------------------------------------------

const Json& partitionOf(const pv::AssemblyCapture& capture) {
    static const Json empty = Json::object();
    if (!capture.bundle.isObject()) return empty;
    const Json& assembly = capture.bundle["assembly"];
    return assembly.has("expected_partition") ? assembly["expected_partition"] : empty;
}

bool partitionContains(const Json& partition, const std::string& member) {
    for (const auto& group : partition.items())
        for (const auto& value : group.items())
            if (value.str() == member) return true;
    return false;
}

bool partitionJoins(const Json& partition, const std::string& a, const std::string& b) {
    for (const auto& group : partition.items()) {
        bool hasA = false, hasB = false;
        for (const auto& value : group.items()) {
            hasA |= value.str() == a;
            hasB |= value.str() == b;
        }
        if (hasA && hasB) return true;
    }
    return false;
}

std::string localPinRef(const pv::AssemblyCapture& capture, const Document& doc, int partId, const std::string& pinId) {
    const PartInst* part = doc.part(partId);
    const int index = part ? pinIndex(*part, pinId) : -1;
    if (index < 0) return "<missing>";
    auto found = capture.partLocalIds.find(partId);
    if (found == capture.partLocalIds.end()) return "<missing>";
    return found->second + "/" + part->def->pins[static_cast<std::size_t>(index)].id;
}

std::string localWireRef(const pv::AssemblyCapture& capture, int wireId) {
    auto found = capture.wireLocalIds.find(wireId);
    return found == capture.wireLocalIds.end() ? std::string("<missing>") : found->second;
}

bool hasIssue(const pv::ValidationReport& report, const char* code) {
    for (const auto& issue : report.issues)
        if (issue.code == code) return true;
    return false;
}

const pv::AssemblyCaptureSupport* findSupport(const pv::AssemblyCapture& capture, int partId) {
    for (const auto& support : capture.support)
        if (support.partId == partId) return &support;
    return nullptr;
}

const pv::AssemblyCaptureBoundary* findBoundary(const pv::AssemblyCapture& capture, const char* kind) {
    for (const auto& boundary : capture.boundary)
        if (boundary.kind == kind) return &boundary;
    return nullptr;
}

pv::AssemblyCaptureOptions options(const std::string& id) {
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

// ---------------------------------------------------------------------------
// 1. Implicit bus + wire chain closure, required support preview
// ---------------------------------------------------------------------------

void implicitBusClosure() {
    SECTION("implicit bus closure and required support");
    const BoardFixture fixture = makeBoardFixture();
    const Document exact = reload(fixture.raw);

    pv::AssemblySelection selection;
    selection.parts = {fixture.r1, fixture.r2};
    pv::AssemblyCapture capture;
    CHECK(captureOk(exact, selection, options("bus_closure"), capture));
    CHECK(capture.ok);
    CHECK(capture.summary.parts == 3);
    CHECK(capture.summary.supportRequired == 1);
    CHECK(capture.summary.supportIncluded == 1);

    const pv::AssemblyCaptureSupport* board = findSupport(capture, fixture.board);
    CHECK(board != nullptr);
    if (board) {
        CHECK(board->required);
        CHECK(board->accepted);
        CHECK(board->reason == "partition_join");
        CHECK(board->breadboard);
        CHECK(!board->contacts.empty());
        CHECK(!board->localId.empty());
    }

    // The bundle carries the board template and both component definitions as
    // exact closure rows, sorted by DefinitionRef.
    const Json& resources = capture.bundle["resources"];
    CHECK(resources.isArray());
    CHECK(resources.size() == 3);
    bool hasTemplate = false;
    for (const auto& row : resources.items()) {
        hasTemplate |= row["kind"].str() == "template";
        CHECK(row["content_hash"].str().size() == 64);
        CHECK(row.has("document"));
    }
    CHECK(hasTemplate);

    // The two selected parts are one conductor through the board's column bus.
    const Json& partition = partitionOf(capture);
    const Document& doc = exact;
    const std::string r1pin = localPinRef(capture, doc, fixture.r1, "pin0");
    const std::string r2pin = localPinRef(capture, doc, fixture.r2, "pin0");
    CHECK(partitionContains(partition, r1pin));
    CHECK(partitionContains(partition, r2pin));
    CHECK(partitionJoins(partition, r1pin, r2pin));

    // Ref is a real assembly bundle identity.
    CHECK(capture.ref.kind == pv::ResourceKind::AssemblyBundle);
    CHECK(capture.ref.id == "bus_closure");
    CHECK(capture.ref.contentHash.size() == 64);
    CHECK(capture.canonical.size() > 0);
    CHECK(capture.manifestDigest.size() == 64);
    std::printf("  bus closure: %d parts, %d wires, %d conductors, support %d/%d, %zu bundle bytes\n",
                capture.summary.parts, capture.summary.wires, capture.summary.conductors,
                capture.summary.supportIncluded, capture.summary.supportRequired, capture.canonical.size());
    std::printf("  bundle ref: %s hash=%s digest=%s\n", capture.ref.id.c_str(),
                capture.ref.contentHash.substr(0, 16).c_str(), capture.manifestDigest.substr(0, 16).c_str());

    // A physical-only support (one selected part sitting in one socket) is
    // previewed but not included, and the capture still succeeds.
    pv::AssemblySelection single;
    single.parts = {fixture.r1};
    pv::AssemblyCapture singleCapture;
    CHECK(captureOk(exact, single, options("single_part"), singleCapture));
    CHECK(singleCapture.ok);
    CHECK(singleCapture.summary.parts == 1);
    CHECK(singleCapture.summary.supportRequired == 0);
    CHECK(singleCapture.summary.supportOptional >= 1);
    const pv::AssemblyCaptureSupport* optional = findSupport(singleCapture, fixture.board);
    CHECK(optional != nullptr);
    if (optional) {
        CHECK(!optional->required);
        CHECK(!optional->accepted);
        CHECK(optional->reason == "physical_support");
    }
    CHECK(singleCapture.bundle["resources"].size() == 1);
}

// ---------------------------------------------------------------------------
// 2. Wire chain and junction completion, determinism
// ---------------------------------------------------------------------------

void wireChainClosure() {
    SECTION("wire chain closure, junction and determinism");
    const ChainFixture fixture = makeChainFixture();
    const Document exact = reload(fixture.raw);

    pv::AssemblySelection selection;
    selection.parts = {fixture.r1, fixture.r2};
    pv::AssemblyCapture capture;
    CHECK(captureOk(exact, selection, options("wire_chain"), capture));
    CHECK(capture.ok);
    CHECK(capture.summary.parts == 2);
    CHECK(capture.summary.wires == 2);
    CHECK(capture.summary.junctions == 1);
    CHECK(capture.summary.ports == 0);

    const Json& partition = partitionOf(capture);
    const std::string r1pin = localPinRef(capture, exact, fixture.r1, "pin1");
    const std::string r2pin = localPinRef(capture, exact, fixture.r2, "pin0");
    const std::string wire1 = localWireRef(capture, fixture.w1);
    const std::string wire2 = localWireRef(capture, fixture.w2);
    CHECK(partitionJoins(partition, r1pin, wire1));
    CHECK(partitionJoins(partition, wire1, wire2));
    CHECK(partitionJoins(partition, wire2, r2pin));

    // Wire rows reference the junction by local ID, and the junction exists.
    const Json& wires = capture.bundle["assembly"]["wires"];
    CHECK(wires.size() == 2);
    const std::string junctionLocal = capture.junctionLocalIds.at(fixture.junction);
    bool junctionReferenced = false;
    for (const auto& wire : wires.items()) {
        for (const char* end : {"from", "to"}) {
            if (!wire.has(end)) continue;
            const Json& binding = wire[end];
            if (binding["kind"].str() == "junction") {
                junctionReferenced = true;
                CHECK(binding["junction"].str() == junctionLocal);
            }
            if (binding["kind"].str() == "pin") CHECK(binding["part"].isString() && binding["pin"].isString());
        }
    }
    CHECK(junctionReferenced);

    // Determinism: same document + selection + options => identical bytes,
    // content hash and manifest digest.
    pv::AssemblyCapture again;
    CHECK(captureOk(exact, selection, options("wire_chain"), again));
    CHECK(again.canonical == capture.canonical);
    CHECK(again.manifestDigest == capture.manifestDigest);
    CHECK(again.ref.contentHash == capture.ref.contentHash);
    CHECK(again.bundle.dump() == capture.bundle.dump());
    std::printf("  wire chain: %d parts, %d wires, %d junction(s), %d port(s), %zu bundle bytes\n",
                capture.summary.parts, capture.summary.wires, capture.summary.junctions, capture.summary.ports,
                capture.canonical.size());

    // Cross-session stability: reopening the same bytes in a fresh Document
    // (new session epoch) reproduces the same content hash and digest.
    {
        const std::string text = exact.serialize();
        Document reopened;
        std::string error;
        CHECK(reopened.deserialize(text, &error));
        pv::AssemblyCapture session;
        CHECK(captureOk(reopened, selection, options("wire_chain"), session));
        CHECK(session.ref.contentHash == capture.ref.contentHash);
        CHECK(session.manifestDigest == capture.manifestDigest);
    }

    // A different bundle identity is different content.
    pv::AssemblyCapture renamed;
    CHECK(captureOk(exact, selection, options("wire_chain_renamed"), renamed));
    CHECK(renamed.ref.contentHash != capture.ref.contentHash);
    CHECK(renamed.manifestDigest != capture.manifestDigest);
}

// ---------------------------------------------------------------------------
// 3. Scoped named nets do not pull foreign names in
// ---------------------------------------------------------------------------

void namedNetIsolation() {
    SECTION("scoped named net boundary");
    const NamedFixture fixture = makeNamedFixture();
    const Document exact = reload(fixture.raw);

    pv::AssemblySelection selection;
    selection.parts = {fixture.r1, fixture.r2};
    pv::AssemblyCapture capture;
    CHECK(captureOk(exact, selection, options("named_scope"), capture));
    CHECK(capture.ok);
    CHECK(capture.summary.parts == 2);  // R3 must not be pulled in by the name
    CHECK(capture.summary.namedNetBoundaries == 1);

    const Json& partition = partitionOf(capture);
    const std::string r1pin = localPinRef(capture, exact, fixture.r1, "pin1");
    const std::string r2pin = localPinRef(capture, exact, fixture.r2, "pin0");
    CHECK(partitionJoins(partition, r1pin, r2pin));

    const pv::AssemblyCaptureBoundary* cut = findBoundary(capture, "named_net");
    CHECK(cut != nullptr);
    if (cut) {
        CHECK(cut->name == "CLK");
        CHECK(cut->external.find("R3") != std::string::npos);
    }

    // The bundle keeps the name in a fresh bundle-local scope (never the source
    // scope, never global), so two insertions cannot join through it.
    const Json& named = capture.bundle["assembly"]["named_nets"];
    CHECK(named.size() == 2);
    std::string scopeId;
    for (const auto& label : named.items()) {
        CHECK(label["name"].str() == "CLK");
        const Json& scope = label["net_scope"];
        CHECK(scope["kind"].str() == "local");
        if (scopeId.empty()) scopeId = scope["id"].str();
        CHECK(scope["id"].str() == scopeId);
        CHECK(scopeId != "local-1");
        CHECK(pv::logicalId(scopeId));
    }

    // The same labels in the *global* namespace are isolated by default: the
    // captured bundle never keeps a global name, so two insertions cannot short
    // through CLK. preserve_global is the explicit opt-out.
    Document globalDoc = exact;
    for (auto& label : globalDoc.netLabels) label.scope = pv::NetScope{};
    pv::AssemblyCapture isolated;
    CHECK(captureOk(globalDoc, selection, options("named_global"), isolated));
    CHECK(isolated.ok);
    CHECK(isolated.bundle["assembly"]["named_nets"].size() == 2);
    for (const auto& label : isolated.bundle["assembly"]["named_nets"].items()) {
        CHECK(label["net_scope"]["kind"].str() == "local");
        CHECK(label["net_scope"]["id"].str() != "");
    }
    // The manifest records the source-to-bundle scope mapping.
    bool mappedGlobal = false;
    for (const auto& scope : isolated.manifest["scopes"].items())
        if (scope["source"].isString() && scope["source"].str().empty()) mappedGlobal = true;
    CHECK(mappedGlobal);

    pv::AssemblyCaptureOptions keepGlobal = options("named_global_kept");
    keepGlobal.preserveGlobalNamedNets = true;
    pv::AssemblyCapture kept;
    CHECK(captureOk(globalDoc, selection, keepGlobal, kept));
    CHECK(kept.ok);
    for (const auto& label : kept.bundle["assembly"]["named_nets"].items())
        CHECK(label["net_scope"]["kind"].str() == "global");
}

// ---------------------------------------------------------------------------
// 4. Pure-wire selection: boundary ports, no parts
// ---------------------------------------------------------------------------

void pureWireSelection() {
    SECTION("pure-wire selection and boundary ports");
    const ChainFixture fixture = makeChainFixture();
    const Document exact = reload(fixture.raw);

    pv::AssemblySelection selection;
    selection.wires = {fixture.w1};
    pv::AssemblyCapture capture;
    CHECK(captureOk(exact, selection, options("pure_wire"), capture));
    CHECK(capture.ok);
    CHECK(capture.summary.parts == 0);
    CHECK(capture.summary.wires == 2);  // the junction chain pulls w2 in
    CHECK(capture.summary.junctions == 1);
    CHECK(capture.summary.ports == 2);  // both attachments point at unselected parts
    CHECK(capture.bundle["resources"].size() == 0);

    const Json& ports = capture.bundle["assembly"]["ports"];
    CHECK(ports.size() == 2);
    for (const auto& port : ports.items()) {
        CHECK(port["name"].isString());
        const Json& binding = port["binding"];
        CHECK(binding["kind"].str() == "wire_end");
        CHECK(binding["wire"].isString() && binding["end"].isNumber());
    }
    CHECK(findBoundary(capture, "port_wire_end") != nullptr);
    // Ports anchor at the real cut endpoints: w1/end0 and w2/end1. The
    // junction-bound ends carry no port (metadata never adds conduction).
    const std::string wire1 = localWireRef(capture, fixture.w1);
    const std::string wire2 = localWireRef(capture, fixture.w2);
    bool portAtW1Start = false, portAtW2End = false;
    for (const auto& port : ports.items()) {
        const Json& binding = port["binding"];
        if (binding["wire"].str() == wire1 && binding["end"].i() == 0) portAtW1Start = true;
        if (binding["wire"].str() == wire2 && binding["end"].i() == 1) portAtW2End = true;
    }
    CHECK(portAtW1Start);
    CHECK(portAtW2End);

    // The candidate conductor is exactly the two wires (one pure-wire identity).
    const Json& partition = partitionOf(capture);
    CHECK(partitionJoins(partition, wire1, wire2));
}

// ---------------------------------------------------------------------------
// 5. Structured rejection, input untouched
// ---------------------------------------------------------------------------

void rejectionLeavesInputUntouched() {
    SECTION("structured rejection");
    const BoardFixture fixture = makeBoardFixture();
    const Document exact = reload(fixture.raw);
    const std::string before = exact.snapshot();

    pv::AssemblySelection selection;
    selection.parts = {fixture.r1, fixture.r2};
    pv::AssemblyCaptureOptions strict = options("reject_support");
    strict.supportPolicy = pv::AssemblySupportPolicy::RequireExplicit;

    pv::ResourceIssues issues;
    pv::AssemblyCapture capture;
    CHECK(!pv::captureAssemblySelection(exact, selection, strict, capture, issues));
    CHECK(!capture.ok);
    CHECK(capture.bundle.isNull());
    CHECK(capture.canonical.empty());
    CHECK(capture.manifestDigest.empty());
    CHECK(capture.ref.contentHash.empty());
    CHECK(hasIssue(issues.report(), "ASSEMBLY_SUPPORT_REQUIRED"));
    // The preview is still there for the caller to show.
    const pv::AssemblyCaptureSupport* board = findSupport(capture, fixture.board);
    CHECK(board != nullptr);
    if (board) {
        CHECK(board->required);
        CHECK(!board->accepted);
    }
    CHECK(exact.snapshot() == before);  // rejection cannot touch the source

    // Unknown selection IDs and an empty selection are structured rejections.
    {
        pv::AssemblySelection bad;
        bad.parts = {999999};
        pv::ResourceIssues badIssues;
        pv::AssemblyCapture badCapture;
        CHECK(!pv::captureAssemblySelection(exact, bad, options("unknown"), badCapture, badIssues));
        CHECK(hasIssue(badIssues.report(), "ASSEMBLY_SELECTION_UNKNOWN"));
        CHECK(badCapture.bundle.isNull());
    }
    {
        pv::ResourceIssues emptyIssues;
        pv::AssemblyCapture emptyCapture;
        CHECK(!pv::captureAssemblySelection(exact, pv::AssemblySelection{}, options("empty"), emptyCapture,
                                            emptyIssues));
        CHECK(hasIssue(emptyIssues.report(), "ASSEMBLY_SELECTION_EMPTY"));
    }

    // A PCB substrate is document-only: it can never be an assembly member.
    {
        Document boardDoc;
        const int boardId = boardDoc.addPart("pcb_board",
                                             {{"width", "50"}, {"height", "30"}, {"layers", "two layers (double-sided)"}},
                                             Vec2(0, 0))
                                .id;
        const Document exactBoard = reload(boardDoc);
        pv::AssemblySelection substrate;
        substrate.parts = {boardId};
        pv::ResourceIssues substrateIssues;
        pv::AssemblyCapture substrateCapture;
        CHECK(!pv::captureAssemblySelection(exactBoard, substrate, options("substrate"), substrateCapture,
                                            substrateIssues));
        CHECK(hasIssue(substrateIssues.report(), "ASSEMBLY_SUBSTRATE_NOT_CAPTURABLE"));
    }

    // A classic in-memory part has no exact definition identity: reject rather
    // than resolving a live registry default.
    {
        Document classic;
        const int partId = classic.addPart("resistor", {{"resistance", "1kΩ"}}, Vec2(0, 0)).id;
        pv::AssemblySelection unresolved;
        unresolved.parts = {partId};
        pv::ResourceIssues unresolvedIssues;
        pv::AssemblyCapture unresolvedCapture;
        CHECK(!pv::captureAssemblySelection(classic, unresolved, options("unbound"), unresolvedCapture,
                                            unresolvedIssues));
        CHECK(hasIssue(unresolvedIssues.report(), "ASSEMBLY_DEFINITION_UNRESOLVED"));
    }
}

// ---------------------------------------------------------------------------
// 6. Image dependency reachable from the selection
// ---------------------------------------------------------------------------

void imageDependency() {
    SECTION("image dependency");
    // 1x1 transparent PNG; the document store is content addressed.
    static const unsigned char png[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4,
        0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x00, 0x01, 0x00, 0x00,
        0x05, 0x00, 0x01, 0x0d, 0x0a, 0x2d, 0xb4, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae,
        0x42, 0x60, 0x82};
    ImageBlob blob;
    blob.mime = "image/png";
    blob.bytes.assign(reinterpret_cast<const char*>(png), sizeof(png));
    blob.w = 1;
    blob.h = 1;

    Document raw;
    const std::string key = raw.addImage(blob);
    Anno anno;
    anno.id = raw.newId();
    anno.kind = AnnoKind::Image;
    anno.view = SCH;
    anno.a = Vec2(100, 100);
    anno.b = Vec2(800, 600);
    anno.image = key;
    raw.annos.push_back(anno);

    const Document exact = reload(raw);
    pv::AssemblySelection selection;
    selection.annotations = {anno.id};
    pv::AssemblyCapture capture;
    CHECK(captureOk(exact, selection, options("image_dep"), capture));
    CHECK(capture.ok);
    CHECK(capture.summary.annotations == 1);
    CHECK(capture.summary.images == 1);
    const Json& images = capture.bundle["assembly"]["images"];
    CHECK(images.has(key.c_str()));
    if (images.has(key.c_str())) {
        CHECK(images[key.c_str()]["mime"].str() == "image/png");
        CHECK(images[key.c_str()]["data"].isString());
        CHECK(!images[key.c_str()]["data"].str().empty());
    }

    // The inlined picture is content addressed; a stripped payload is rejected by
    // the domain validator.
    {
        Json broken = capture.bundle;
        Json* assembly = broken.findMember("assembly");
        Json* images = assembly ? assembly->findMember("images") : nullptr;
        CHECK(images != nullptr && images->isObject());
        if (images && images->isObject()) {
            Json* entry = images->findMember(key.c_str());
            CHECK(entry != nullptr);
            if (entry) entry->set("data", "");
        }
        pv::ResourceIssues issues;
        const auto validated = pv::validateResource(broken, issues, pv::assemblyBundleValidationOptions());
        CHECK(validated.root == nullptr);
        CHECK(hasIssue(issues.report(), "ASSEMBLY_IMAGE_DATA"));
    }

    // A dangling picture reference is an unrepresentable dependency.
    Document broken = exact;
    Anno dangling;
    dangling.id = 9999;
    dangling.kind = AnnoKind::Image;
    dangling.view = SCH;
    dangling.a = Vec2(0, 0);
    dangling.b = Vec2(100, 100);
    dangling.image = "missing-key";
    broken.annos.push_back(dangling);
    pv::AssemblySelection danglingSelection;
    danglingSelection.annotations = {dangling.id};
    pv::ResourceIssues issues;
    pv::AssemblyCapture rejected;
    CHECK(!pv::captureAssemblySelection(broken, danglingSelection, options("image_missing"), rejected, issues));
    CHECK(hasIssue(issues.report(), "ASSEMBLY_IMAGE_UNRESOLVED"));
}

// ---------------------------------------------------------------------------
// 6b. A named-net cut that would split two selected conductors is refused
// ---------------------------------------------------------------------------

void partitionMismatchRejected() {
    SECTION("partition mismatch is a structured rejection");
    // G1 (GND symbol) is joined to R1 only through an *external* ground symbol
    // G2 and an external wire: G1 ~(name) G2 ~ wire ~ R1. Capturing G1+R1 alone
    // would isolate G1 (its name is re-scoped) and split a source conductor, so
    // the capture must reject instead of exporting a silently different net.
    Document raw;
    const int g1 = raw.addPart("ground", {}, Vec2(0, 0)).id;
    const int g2 = raw.addPart("ground", {}, Vec2(1000, 0)).id;
    const int r1 = raw.addPart("resistor", {{"resistance", "1kΩ"}}, Vec2(2000, 0)).id;
    const Vec2 a = pinWorld(*raw.part(g2), SCH, "gnd");
    const Vec2 b = pinWorld(*raw.part(r1), SCH, "pin1");
    addWire(raw, SCH, {a, b}, atPin(*raw.part(g2), "gnd"), atPin(*raw.part(r1), "pin1"));
    const Document exact = reload(raw);

    pv::AssemblySelection selection;
    selection.parts = {g1, r1};
    pv::ResourceIssues issues;
    pv::AssemblyCapture capture;
    CHECK(!pv::captureAssemblySelection(exact, selection, options("mismatch"), capture, issues));
    CHECK(!capture.ok);
    CHECK(capture.bundle.isNull());
    CHECK(hasIssue(issues.report(), "ASSEMBLY_PARTITION_MISMATCH"));
}

// ---------------------------------------------------------------------------
// 7. Assembly bundle domain validator
// ---------------------------------------------------------------------------

void domainValidation() {
    SECTION("assembly bundle domain validation");
    const ChainFixture fixture = makeChainFixture();
    const Document exact = reload(fixture.raw);
    pv::AssemblySelection selection;
    selection.parts = {fixture.r1, fixture.r2};
    pv::AssemblyCapture capture;
    CHECK(captureOk(exact, selection, options("domain_ok"), capture));
    CHECK(capture.ok);

    // The unmodified bundle validates.
    {
        pv::ResourceIssues issues;
        const auto validated = pv::validateResource(capture.bundle, issues, pv::assemblyBundleValidationOptions());
        CHECK(validated.root != nullptr);
        CHECK(issues.report().ok());
    }

    // A dangling wire pin reference is rejected by the domain validator.
    if (capture.ok) {
        Json broken = capture.bundle;
        Json* assembly = broken.findMember("assembly");
        CHECK(assembly != nullptr);
        Json* wires = assembly ? assembly->findMember("wires") : nullptr;
        CHECK(wires && wires->isArray() && wires->size() > 0);
        Json* binding = wires && wires->size() > 0 ? wires->findItem(0)->findMember("from") : nullptr;
        CHECK(binding != nullptr);
        if (binding) {
            const std::string kind = (*binding)["kind"].str();
            if (kind == "pin") {
                binding->set("pin", "not-a-pin");
            } else {
                binding->set("junction", "not-a-junction");
            }
        }
        pv::ResourceIssues issues;
        const auto validated = pv::validateResource(broken, issues, pv::assemblyBundleValidationOptions());
        CHECK(!validated.root);
        CHECK(hasIssue(issues.report(), "ASSEMBLY_WIRE_BINDING"));
    }

    // Duplicate local IDs across object collections are rejected (generic
    // validator rule, asserted here so assembly payloads cannot hide behind it).
    if (capture.ok) {
        Json broken = capture.bundle;
        Json* assembly = broken.findMember("assembly");
        Json* parts = assembly ? assembly->findMember("parts") : nullptr;
        Json* wires = assembly ? assembly->findMember("wires") : nullptr;
        CHECK(parts && wires);
        if (parts && wires && parts->size() > 0 && wires->size() > 0)
            wires->findItem(0)->set("local_id", (*parts)[size_t{0}]["local_id"].str());
        pv::ResourceIssues issues;
        const auto validated = pv::validateResource(broken, issues, pv::assemblyBundleValidationOptions());
        CHECK(!validated.root);
        CHECK(hasIssue(issues.report(), "ASSEMBLY_LOCAL_ID"));
    }

    // A port that binds a non-existent wire end is rejected.
    {
        pv::AssemblySelection wiresOnly;
        wiresOnly.wires = {fixture.w1};
        pv::AssemblyCapture wireCapture;
        CHECK(captureOk(exact, wiresOnly, options("domain_port"), wireCapture));
        CHECK(wireCapture.ok);
        CHECK(wireCapture.bundle["assembly"]["ports"].size() > 0);
        Json broken = wireCapture.bundle;
        Json* assembly = broken.findMember("assembly");
        Json* ports = assembly ? assembly->findMember("ports") : nullptr;
        CHECK(ports && ports->size() > 0);
        if (ports && ports->size() > 0) {
            Json* binding = ports->findItem(0)->findMember("binding");
            CHECK(binding != nullptr);
            if (binding) binding->set("end", 7);
        }
        pv::ResourceIssues issues;
        const auto validated = pv::validateResource(broken, issues, pv::assemblyBundleValidationOptions());
        CHECK(!validated.root);
        CHECK(hasIssue(issues.report(), "ASSEMBLY_PORT_BINDING"));
    }

    // A netProp symbol (GND) owns a scope; a payload that loses it is rejected.
    {
        Document symbolDoc;
        const int ground = symbolDoc.addPart("ground", {}, Vec2(0, 0)).id;
        const Document exactSymbol = reload(symbolDoc);
        pv::AssemblySelection symbolSelection;
        symbolSelection.parts = {ground};
        pv::AssemblyCapture symbolCapture;
        CHECK(captureOk(exactSymbol, symbolSelection, options("domain_scope"), symbolCapture));
        CHECK(symbolCapture.ok);
        Json broken = symbolCapture.bundle;
        Json* assembly = broken.findMember("assembly");
        Json* parts = assembly ? assembly->findMember("parts") : nullptr;
        CHECK(parts && parts->size() == 1);
        if (parts && parts->size() == 1) {
            const Json& scope = (*parts)[size_t{0}]["net_scope"];
            CHECK(scope["kind"].str() == "local");
            parts->findItem(0)->erase("net_scope");
        }
        pv::ResourceIssues issues;
        const auto validated = pv::validateResource(broken, issues, pv::assemblyBundleValidationOptions());
        CHECK(!validated.root);
        CHECK(hasIssue(issues.report(), "ASSEMBLY_PART_NET_SCOPE"));
    }
}

// ---------------------------------------------------------------------------
// 8. Command layer
// ---------------------------------------------------------------------------

Json captureArguments(const pv::AssemblySelection& selection, const std::string& bundleId, bool includeBundle) {
    Json arguments = Json::object();
    Json sel = Json::object();
    Json parts = Json::array();
    for (int id : selection.parts) parts.push(id);
    Json wires = Json::array();
    for (int id : selection.wires) wires.push(id);
    sel.set("parts", std::move(parts));
    sel.set("wires", std::move(wires));
    arguments.set("selection", std::move(sel));
    Json bundle = Json::object();
    bundle.set("id", bundleId);
    bundle.set("name", "command capture");
    bundle.set("version", "0.2.0");
    arguments.set("bundle", std::move(bundle));
    arguments.set("include_bundle", includeBundle);
    return arguments;
}

void commandLayer() {
    SECTION("read-only capture command");
    const ChainFixture fixture = makeChainFixture();
    const Document exact = reload(fixture.raw);
    pv::AssemblySelection selection;
    selection.parts = {fixture.r1, fixture.r2};

    pv::AssemblyCapture capture;
    pv::AssemblyCommandResult result;
    CHECK(pv::runAssemblyCaptureSelection(exact, captureArguments(selection, "command_capture", true), capture,
                                          result));
    CHECK(result.ok);
    CHECK(result.code.empty());
    CHECK(result.value["ok"].boolean());
    CHECK(result.value["command"].str() == pv::kAssemblyCaptureSelectionCommand);
    CHECK(result.value["bundle"]["kind"].str() == "assembly_bundle");
    CHECK(result.value["bundle"]["content_hash"].str().size() == 64);
    CHECK(result.value["bundle_bytes"].num() > 0);
    CHECK(result.value["capture_digest"].str().size() == 64);
    CHECK(result.value.has("document"));
    CHECK(result.value["document"]["assembly"]["parts"].size() == 2);
    CHECK(result.validation.ok());

    // A malformed argument is a stable command failure, not a crash.
    {
        Json arguments = Json::object();
        arguments.set("selection", "nope");
        pv::AssemblyCapture ignored;
        pv::AssemblyCommandResult malformed;
        CHECK(!pv::runAssemblyCaptureSelection(exact, arguments, ignored, malformed));
        CHECK(malformed.code == "ASSEMBLY_ARGUMENT_TYPE");
        CHECK(!malformed.value["ok"].boolean());
    }

    // A rejected capture surfaces its code and the support preview.
    {
        const BoardFixture boardFixture = makeBoardFixture();
        const Document boardExact = reload(boardFixture.raw);
        pv::AssemblySelection boardSelection;
        boardSelection.parts = {boardFixture.r1, boardFixture.r2};
        Json arguments = captureArguments(boardSelection, "command_reject", false);
        arguments.set("support", [] {
            Json support = Json::object();
            support.set("policy", "require_explicit");
            return support;
        }());
        pv::AssemblyCapture rejected;
        pv::AssemblyCommandResult rejectedResult;
        CHECK(!pv::runAssemblyCaptureSelection(boardExact, arguments, rejected, rejectedResult));
        CHECK(rejectedResult.code == "ASSEMBLY_SUPPORT_REQUIRED");
        CHECK(!rejectedResult.value["ok"].boolean());
        CHECK(rejectedResult.value["support"].isArray());
        CHECK(rejectedResult.value["support"].size() == 1);
        CHECK(rejectedResult.value["support"][size_t{0}]["required"].boolean());
    }
}

}  // namespace

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;
    std::printf("T12 assembly capture domain regression\n");
    implicitBusClosure();
    wireChainClosure();
    namedNetIsolation();
    pureWireSelection();
    rejectionLeavesInputUntouched();
    imageDependency();
    partitionMismatchRejected();
    domainValidation();
    commandLayer();
    std::printf("%d checks, %d failure(s)\n", g_checks, g_failures);
    if (g_failures == 0) std::printf("PASS pv_assembly_test\n");
    return g_failures == 0 ? 0 : 1;
}
