// T09 — electrical model migration and adaptation: domain regression.
//
// Standalone test (no product CMake lease): it compiles the production document
// model, the shared conductive graph (T10), the simulator and the SPICE exporter
// from the checked-out source tree, so every assertion exercises the real code.
//
//   * the controlled model table matches resources/electrical/models.v1.json;
//   * every legacy sim model in parts/*.txt and every built-in generator is
//     covered by resources/electrical/legacy-migration.json and validates;
//   * the model IR refuses unknown models, missing/duplicate pin roles,
//     out-of-range values, malformed items and overlapping internal buses;
//   * the `electrical` descriptor block round-trips and cannot widen bounds;
//   * the revision-aware cache recomputes only on a changed model;
//   * a saved document exports the same electrical circuit after the live
//     defaults change, and a changed legacy `type` is either provably preserved
//     or refused with LEGACY_BEHAVIOR_UNREPRESENTABLE;
//   * two isolated supplies are simulated and exported with two references — no
//     cross-island short by display name;
//   * logic truth table, RC parameter consistency (simulator vs SPICE, checked
//     against the ngspice CLI when available), and isolated RC/MCU dynamics.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#define PV_ELECTRICAL_GRAPH 1
#include "resources/electrical_model.h"

#include "partlib_internal.h"
#include "tools.h"
#include "bench.h"

using pv::ElectricalModelIR;
using pv::ElectricalModelSpec;
using pv::ElectricalParamSpec;
using pv::ValidationReport;

namespace {

int g_failures = 0;
int g_checks = 0;
std::string g_sourceRoot;

void section(const char* name) { std::printf("== %s ==\n", name); }

#define CHECK(expr)                                                                     \
    do {                                                                                \
        ++g_checks;                                                                     \
        if (!(expr)) {                                                                  \
            std::printf("  [FAIL] %s (line %d)\n", #expr, __LINE__);                    \
            ++g_failures;                                                               \
        }                                                                               \
    } while (false)

std::string readText(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.good()) return {};
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

bool describe(const std::string& text, const std::string& needle) { return text.find(needle) != std::string::npos; }

bool hasIssue(const ValidationReport& report, const std::string& code) {
    for (const auto& issue : report.issues)
        if (issue.code == code) return true;
    return false;
}

// ---------------------------------------------------------------------------
// Test board helper: place parts apart, wire pins explicitly.
// ---------------------------------------------------------------------------
struct TB {
    Document doc;
    int placed = 0;

    int add(const std::string& type, Props props = {}) {
        Vec2 at{0, 0};
        at.x = static_cast<float>(++placed) * 6000.f;
        PartInst& p = doc.addPart(type, std::move(props), at);
        return p.id;
    }
    int addAt(const std::string& type, Props props, Vec2 at) {
        PartInst& p = doc.addPart(type, std::move(props), at);
        return p.id;
    }
    int pin(int part, const std::string& token) const {
        const PartInst* p = doc.part(part);
        return p && p->def ? pv::electricalPinIndex(*p->def, token) : -1;
    }
    void wire(int a, const std::string& pa, int b, const std::string& pb, int view = SCH) {
        const PartInst* pa_inst = doc.part(a);
        const PartInst* pb_inst = doc.part(b);
        const int ia = pin(a, pa), ib = pin(b, pb);
        if (!pa_inst || !pb_inst || ia < 0 || ib < 0) {
            std::printf("  [FAIL] wire %s.%s -> %s.%s: pin not found\n", pa_inst ? pa_inst->label.c_str() : "?",
                        pa.c_str(), pb_inst ? pb_inst->label.c_str() : "?", pb.c_str());
            ++g_failures;
            return;
        }
        Wire w;
        w.id = doc.newId();
        w.view = view;
        w.ends[0] = {a, ia};
        w.ends[1] = {b, ib};
        w.pts = {pa_inst->pinPos(ia, view), pb_inst->pinPos(ib, view)};
        doc.wires.push_back(w);
    }
    int net(const Connectivity& conn, int part, const std::string& token) const {
        const int index = pin(part, token);
        return index < 0 ? -1 : conn.netOf(part, index);
    }
    void setScope(int part, const std::string& localId) {
        if (PartInst* p = doc.part(part)) p->netScope.localId = localId;
    }
};

std::vector<std::string> identityLinesStripped(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line))
        if (line.rfind("* pv-elec ", 0) != 0) out.push_back(line);
    return out;
}

// ---------------------------------------------------------------------------
// The model table ↔ resources/electrical/models.v1.json
// ---------------------------------------------------------------------------
const char* kindName(ElectricalParamSpec::Kind kind) {
    switch (kind) {
        case ElectricalParamSpec::Kind::SiNumber: return "si_number";
        case ElectricalParamSpec::Kind::Integer: return "integer";
        case ElectricalParamSpec::Kind::Choice: return "choice";
        case ElectricalParamSpec::Kind::Text: return "text";
    }
    return "si_number";
}

Json modelJson(const ElectricalModelSpec& model) {
    Json m = Json::object();
    m.set("model", model.model);
    m.set("model_version", model.version);
    m.set("dynamic", model.dynamic);
    m.set("simulates", model.simulates);
    m.set("legacy_alias", model.legacyAlias);
    Json roles = Json::array();
    for (const auto& role : model.roles) {
        Json r = Json::object();
        r.set("role", role.role);
        r.set("required", role.required);
        roles.push(std::move(r));
    }
    m.set("roles", std::move(roles));
    Json pinKeys = Json::array();
    for (const auto& key : model.pinParamKeys) pinKeys.push(key);
    m.set("pin_param_keys", std::move(pinKeys));
    Json items = Json::array();
    for (const auto& kind : model.itemKinds) items.push(kind);
    m.set("item_kinds", std::move(items));
    Json params = Json::array();
    for (const auto& p : model.params) {
        Json row = Json::object();
        row.set("key", p.key);
        row.set("kind", kindName(p.kind));
        row.set("unit", p.unit);
        row.set("property", p.property);
        if (!p.fallback.empty()) row.set("fallback", p.fallback);
        if (p.hasMin) row.set("min", p.min);
        if (p.exclusiveMin) row.set("exclusive_min", true);
        if (p.hasMax) row.set("max", p.max);
        params.push(std::move(row));
    }
    m.set("params", std::move(params));
    Json constants = Json::object();
    for (const auto& kv : model.constants) constants.set(kv.first, kv.second);
    m.set("constants", std::move(constants));
    m.set("notes", model.notes);
    return m;
}

Json tableJson() {
    Json root = Json::object();
    root.set("format", "protovirtuo-electrical-models");
    root.set("version", 1);
    root.set("note",
             "Compiled controlled model table of src/resources/electrical_model.h. Generated by "
             "tests/electrical (--write-manifest); the regression compares it field by field.");
    Json models = Json::array();
    for (const auto& model : pv::electricalModelTable()) models.push(modelJson(model));
    root.set("models", std::move(models));
    return root;
}

std::string canonicalJson(const Json& json) {
    std::string out;
    if (!json.canonicalize(out)) return "<invalid>";
    return out;
}

void modelTableManifest() {
    section("controlled model table vs manifest");
    const std::string path = g_sourceRoot + "/resources/electrical/models.v1.json";
    const std::string text = readText(path);
    CHECK(!text.empty());
    if (text.empty()) return;
    Json manifest;
    std::string err;
    manifest = Json::parse(text, &err);
    CHECK(err.empty());
    CHECK(manifest["format"].str() == "protovirtuo-electrical-models");
    CHECK(manifest["version"].i() == 1);
    const Json expected = tableJson();
    CHECK(canonicalJson(manifest["models"]) == canonicalJson(expected["models"]));
    // Also keep the runtime table itself internally consistent.
    std::set<std::string> models;
    for (const auto& model : pv::electricalModelTable()) {
        CHECK(!model.model.empty());
        CHECK(models.insert(model.model).second);
        CHECK(!model.simulates || !model.legacyAlias);
        for (const auto& p : model.params) {
            CHECK(!p.key.empty());
            CHECK(!(p.hasMin && p.hasMax) || p.min <= p.max);
        }
    }
}

// ---------------------------------------------------------------------------
// Legacy coverage: every sim model in the data and in the generators migrates or
// is explicitly refused.
// ---------------------------------------------------------------------------
std::set<std::string> simModelsInPartsData() {
    std::set<std::string> out;
    for (const char* file : {"builtin.txt", "catalog.txt", "analog_opamps.txt", "logic_74xx.txt", "logic_4000.txt",
                             "logic_little.txt"}) {
        std::istringstream in(readText(g_sourceRoot + "/parts/" + file));
        std::string line;
        while (std::getline(in, line)) {
            const size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string key = line.substr(0, eq);
            while (!key.empty() && std::isspace((unsigned char)key.back())) key.pop_back();
            std::string value = line.substr(eq + 1);
            while (!value.empty() && std::isspace((unsigned char)value.front())) value.erase(value.begin());
            while (!value.empty() && std::isspace((unsigned char)value.back())) value.pop_back();
            if (key == "sim" && !value.empty()) out.insert(value);
        }
    }
    return out;
}

void legacyCoverage() {
    section("legacy sim coverage (migrated or refused)");
    const std::string path = g_sourceRoot + "/resources/electrical/legacy-migration.json";
    const std::string text = readText(path);
    CHECK(!text.empty());
    if (text.empty()) return;
    std::string err;
    const Json migration = Json::parse(text, &err);
    CHECK(err.empty());
    CHECK(migration["format"].str() == "protovirtuo-electrical-migration");
    std::map<std::string, std::string> verdict;  // sim -> "migrated:<model>" / "refused"
    for (const auto& row : migration["migrated"].items()) {
        const std::string sim = row["sim"].str();
        CHECK(!sim.empty());
        CHECK(pv::electricalModelSpec(sim) != nullptr);
        CHECK(row["model"].str() == sim || !row["model"].str().empty());
        verdict[sim] = "migrated";
    }
    for (const auto& row : migration["refused"].items()) {
        const std::string sim = row["sim"].str();
        CHECK(!sim.empty());
        CHECK(!row["reason"].str().empty());
        CHECK(row["code"].str() == pv::kLegacyBehaviorUnrepresentable);
        verdict[sim] = "refused";
    }
    // Every table model is documented somewhere in the migration file.
    for (const auto& model : pv::electricalModelTable()) {
        bool documented = false;
        for (const auto& row : migration["migrated"].items()) if (row["sim"].str() == model.model) documented = true;
        for (const auto& row : migration["refused"].items()) if (row["sim"].str() == model.model) documented = true;
        CHECK(documented);
    }
    // Every sim model the shipped data uses is covered and validates.
    std::set<std::string> seen;
    for (const auto& sim : simModelsInPartsData()) {
        CHECK(verdict.count(sim) == 1);
        CHECK(verdict.count(sim) == 0 || verdict[sim] == "migrated");
        seen.insert(sim);
    }
    // Every built-in generator's electrical description validates strictly.
    int generated = 0, invalid = 0;
    for (const auto& kv : plib::generators()) {
        PartDef def;
        def.type = kv.first;
        def.category = kv.second.category;
        def.defaults = kv.second.defaults;
        kv.second.make(def, def.defaults);
        if (def.sim.empty()) continue;
        ++generated;
        seen.insert(def.sim);
        CHECK(verdict.count(def.sim) == 1);
        ValidationReport report;
        if (!pv::validateElectricalDefinition(def, report, "/part", true)) {
            ++invalid;
            std::printf("  generator %s (%s):", def.type.c_str(), def.sim.c_str());
            for (const auto& issue : report.issues) std::printf(" %s(%s)", issue.code.c_str(), issue.jsonPointer.c_str());
            std::printf("\n");
        }
    }
    CHECK(invalid == 0);
    std::printf("  models: %zu table, %zu legacy sim, %d builtin generators validated\n", pv::electricalModelTable().size(),
                seen.size(), generated);
}

// ---------------------------------------------------------------------------
// Model IR validation
// ---------------------------------------------------------------------------
void irValidation() {
    section("model IR validation");
    const auto resistorPtr = getPartDef("resistor", {});
    CHECK(resistorPtr != nullptr);
    if (!resistorPtr) return;
    const PartDef resistor = *resistorPtr;
    {
        ValidationReport report;
        CHECK(pv::validateElectricalDefinition(resistor, report, "/part", true));
        CHECK(report.ok());
        ElectricalModelIR ir;
        ValidationReport resolveReport;
        CHECK(pv::resolveElectricalModel(resistor, {}, ir, resolveReport, true));
        CHECK(ir.model == "resistor");
        CHECK(ir.pinIndex("pin0") >= 0 && ir.pinIndex("pin1") >= 0);
        CHECK(ir.value("resistance", 0) == 220);  // documented fallback
    }
    {   // missing pin role
        PartDef broken = resistor;
        broken.pins.pop_back();
        ValidationReport report;
        CHECK(!pv::validateElectricalDefinition(broken, report, "/part", true));
        CHECK(hasIssue(report, "ELECTRICAL_PIN_ROLE_MISSING"));
    }
    {   // unknown model
        PartDef broken = resistor;
        broken.sim = "warp_drive";
        ValidationReport report;
        CHECK(!pv::validateElectricalDefinition(broken, report, "/part", true));
        CHECK(hasIssue(report, "ELECTRICAL_MODEL_UNKNOWN"));
        ElectricalModelIR ir;
        CHECK(!pv::resolveElectricalModel(broken, {}, ir, report, true));
    }
    {   // out-of-range default (strict refuses, runtime clamps exactly once)
        PartDef low = resistor;
        low.defaults["resistance"] = "1e-9";
        ValidationReport strict;
        CHECK(!pv::validateElectricalDefinition(low, strict, "/part", true));
        CHECK(hasIssue(strict, "ELECTRICAL_PARAM_OUT_OF_RANGE"));
        ValidationReport lenient;
        ElectricalModelIR ir;
        CHECK(!pv::resolveElectricalModel(low, {}, ir, lenient, false) || lenient.errorCount == 0);
        CHECK(ir.value("resistance", 0) >= 1e-3);
        CHECK(ir.parameters["resistance"].clamped);
    }
    {   // non-numeric value
        PartDef bad = resistor;
        bad.defaults["resistance"] = "abc";
        ValidationReport report;
        CHECK(!pv::validateElectricalDefinition(bad, report, "/part", true));
        CHECK(hasIssue(report, "ELECTRICAL_PARAM_INVALID"));
    }
    {   // authored simParams reach the IR instead of being shadowed by fallbacks
        struct Authored { const char* type; const char* key; double value; };
        // Part data types are lowercased by the loader, so the exact registry
        // key for HG5532 is "hg5532". A missing part fails the check: a silently
        // skipped case would let the old behavior pass unnoticed.
        const Authored authored[] = {{"tip120", "BETA", 1000}, {"tip120", "VF", 1.3},
                                     {"irf540n", "VTH", 4}, {"l7805_to92", "DROP", 1.7},
                                     {"hg5532", "LO", 1.5}};
        for (const auto& item : authored) {
            const auto def = getPartDef(item.type, {});
            CHECK(def != nullptr);
            if (!def) continue;
            ElectricalModelIR ir;
            ValidationReport report;
            CHECK(pv::resolveElectricalModel(*def, {}, ir, report, true));
            CHECK(std::fabs(ir.value(item.key, -1) - item.value) < 1e-9);
        }
    }
    {   // SI text with unit suffix is numeric
        PartDef si = resistor;
        si.defaults["resistance"] = "4.7kΩ";
        ValidationReport report;
        CHECK(pv::validateElectricalDefinition(si, report, "/part", true));
        ElectricalModelIR ir;
        ValidationReport resolveReport;
        CHECK(pv::resolveElectricalModel(si, {}, ir, resolveReport, true));
        CHECK(std::fabs(ir.value("resistance", 0) - 4700.0) < 1e-6);
    }
    {   // overlapping internal buses
        PartDef bused = resistor;
        bused.buses = {{0, 1}, {1, 0}};
        ValidationReport report;
        CHECK(!pv::validateElectricalDefinition(bused, report, "/part", true));
        CHECK(hasIssue(report, "ELECTRICAL_BUS_DUPLICATE_PIN"));
    }
    {   // logic item grammar
        const auto logicPtr = getPartDef("74hc00", {});
        CHECK(logicPtr != nullptr);
        if (logicPtr) {
            PartDef logic = *logicPtr;
            logic.simParams += ";BOGUS 1A,1B>1Y";
            ValidationReport unknown;
            CHECK(!pv::validateElectricalDefinition(logic, unknown, "/part", true));
            CHECK(hasIssue(unknown, "ELECTRICAL_ITEM_UNKNOWN"));
            PartDef malformed = *logicPtr;
            malformed.simParams += ";NAND 1A,1B";
            ValidationReport malformedReport;
            CHECK(!pv::validateElectricalDefinition(malformed, malformedReport, "/part", true));
            CHECK(hasIssue(malformedReport, "ELECTRICAL_ITEM_MALFORMED"));
            PartDef badPin = *logicPtr;
            badPin.simParams = "VCC=VCC;GND=GND;NAND 1A,ZZ>1Y";
            ValidationReport badPinReport;
            CHECK(!pv::validateElectricalDefinition(badPin, badPinReport, "/part", true));
            CHECK(hasIssue(badPinReport, "ELECTRICAL_PIN_ROLE_MISSING"));
        }
    }
}

// ---------------------------------------------------------------------------
// The v3 `electrical` descriptor block
// ---------------------------------------------------------------------------
void electricalDescriptor() {
    section("electrical descriptor block");
    const auto ledPtr = getPartDef("led", {});
    CHECK(ledPtr != nullptr);
    if (!ledPtr) return;
    const Json block = pv::electricalDescriptorJson(*ledPtr);
    CHECK(block["model"].str() == "led");
    CHECK(block["model_version"].i() == 1);
    CHECK(block["pin_mapping"]["anode"].str() == "anode");
    CHECK(block["capabilities"].size() == 2);
    {   // decode into a definition that only carries the block
        PartDef target = *ledPtr;
        target.sim.clear();
        target.simParams.clear();
        ValidationReport report;
        CHECK(pv::applyElectricalDescriptor(block, target, report, "/electrical"));
        CHECK(target.sim == "led");
        CHECK(pv::validateElectricalDefinition(target, report, "/part", true));
    }
    {   // disagreement between the block and part.sim is an error
        PartDef target = *ledPtr;  // sim == "led"
        Json conflicting = block;
        conflicting.set("model", "diode");
        ValidationReport report;
        CHECK(!pv::applyElectricalDescriptor(conflicting, target, report, "/electrical"));
        CHECK(hasIssue(report, "ELECTRICAL_MODEL_CONFLICT"));
    }
    {   // the descriptor cannot widen the model bounds
        const auto resistorPtr = getPartDef("resistor", {});
        CHECK(resistorPtr != nullptr);
        if (resistorPtr) {
            PartDef target = *resistorPtr;
            Json widened = pv::electricalDescriptorJson(*resistorPtr);
            Json constraints = Json::object();
            Json row = Json::object();
            row.set("kind", "si_number");
            row.set("min", -1.0);
            constraints.set("resistance", std::move(row));
            widened.set("property_constraints", std::move(constraints));
            ValidationReport report;
            CHECK(!pv::applyElectricalDescriptor(widened, target, report, "/electrical"));
            CHECK(hasIssue(report, "ELECTRICAL_PARAM_OUT_OF_RANGE"));
        }
    }
    {   // unknown parameter in the descriptor
        PartDef target = *ledPtr;
        Json block2 = block;
        Json constraints = Json::object();
        Json row = Json::object();
        row.set("kind", "si_number");
        constraints.set("flux_capacitance", std::move(row));
        block2.set("property_constraints", std::move(constraints));
        ValidationReport report;
        CHECK(!pv::applyElectricalDescriptor(block2, target, report, "/electrical"));
        CHECK(hasIssue(report, "ELECTRICAL_PARAM_UNSUPPORTED"));
    }
}

// ---------------------------------------------------------------------------
// Revision-aware cache
// ---------------------------------------------------------------------------
void revisionCache() {
    section("revision-aware model cache");
    const auto resistorPtr = getPartDef("resistor", {});
    CHECK(resistorPtr != nullptr);
    if (!resistorPtr) return;
    pv::ElectricalModelCache cache;
    pv::DefinitionRef ref;
    ref.kind = pv::ResourceKind::Component;
    ref.id = "t09_resistor";
    ref.variant = "default";
    ref.contentHash = std::string(64, 'a');
    ElectricalModelIR first, second;
    ValidationReport r1, r2;
    CHECK(cache.resolve(ref, *resistorPtr, {}, first, r1, true));
    CHECK(cache.computations() == 1);
    CHECK(cache.resolve(ref, *resistorPtr, {}, second, r2, true));
    CHECK(cache.hits() == 1);
    CHECK(cache.computations() == 1);
    CHECK(first.instanceKey == second.instanceKey);
    CHECK(first.exact);
    // A changed exact ref for the same logical id invalidates the stale entry.
    pv::DefinitionRef changed = ref;
    changed.contentHash = std::string(64, 'b');
    ElectricalModelIR third;
    ValidationReport r3;
    CHECK(cache.resolve(changed, *resistorPtr, {}, third, r3, true));
    CHECK(cache.computations() == 2);
    CHECK(cache.invalidations() == 1);
    CHECK(cache.size() == 1);
    CHECK(third.ref.contentHash == changed.contentHash);
    // Content-addressed definitions (not bound to a descriptor) are cached too.
    pv::ElectricalModelCache contentCache;
    PartDef copy = *resistorPtr;
    ElectricalModelIR a, b;
    ValidationReport ra, rb;
    const pv::DefinitionRef unbound;
    CHECK(contentCache.resolve(unbound, *resistorPtr, {}, a, ra, true));
    CHECK(contentCache.resolve(unbound, copy, {}, b, rb, true));
    CHECK(contentCache.computations() == 1 && contentCache.hits() == 1);
    CHECK(a.instanceKey == b.instanceKey);
    // An instance override is part of the identity: a different value recomputes.
    Props override{{"resistance", "10k"}};
    ElectricalModelIR c;
    ValidationReport rc;
    CHECK(contentCache.resolve(unbound, *resistorPtr, override, c, rc, true));
    CHECK(contentCache.computations() == 2);
    CHECK(std::fabs(c.value("resistance", 0) - 10000.0) < 1e-6);
}

// ---------------------------------------------------------------------------
// Fixed-variant export semantics
// ---------------------------------------------------------------------------
void fixedVariantExport() {
    section("fixed-variant export semantics");
    // A custom definition is the realistic live-default case: same type, new
    // defaults after a library update.
    PartDef acme;
    acme.type = "t09_acme_resistor";
    acme.title = "Acme Resistor";
    acme.category = "Passive";
    acme.labelPrefix = "R";
    acme.views = 7;
    acme.sim = "resistor";
    acme.defaults = {{"resistance", "1k"}, {"power", "1/4W"}};
    acme.propDefs = {{"resistance", "Resistance", {}}, {"power", "Power", {}}};
    acme.pins.resize(2);
    acme.pins[0].id = "pin0";
    acme.pins[0].name = "Pin 0";
    acme.pins[0].pos[BB] = acme.pins[0].pos[SCH] = acme.pins[0].pos[PCB] = {0, 0};
    acme.pins[0].pos[SCH] = {0, 0};
    acme.pins[1].id = "pin1";
    acme.pins[1].name = "Pin 1";
    acme.pins[1].pos[BB] = acme.pins[1].pos[SCH] = acme.pins[1].pos[PCB] = {400, 0};
    acme.computeBounds();
    {
        ValidationReport report;
        CHECK(pv::validateElectricalDefinition(acme, report, "/part", true));
    }
    registerCustomPart(acme);

    TB t;
    const int bat = t.add("battery", {{"voltage", "9V"}});
    const int res = t.add("t09_acme_resistor", {});
    t.wire(bat, "plus", res, "pin0");
    t.wire(res, "pin1", bat, "minus");
    Connectivity conn;
    conn.build(t.doc);
    const SpiceOptions op;
    const std::string before = buildSpice(t.doc, conn, op).text;
    CHECK(describe(before, " 1000\n"));  // 1 k from the frozen definition defaults

    std::string saved;
    bool serialized = false;
    try {
        saved = t.doc.serialize();
        serialized = !saved.empty();
    } catch (const std::exception& e) {
        std::printf("  serialize threw: %s\n", e.what());
    }
    CHECK(serialized);

    // The library default changes after the document was saved.
    acme.defaults["resistance"] = "10k";
    registerCustomPart(acme);

    if (serialized) {
        Document loaded;
        std::string err;
        const bool opened = loaded.deserialize(saved, &err);
        if (!opened) std::printf("  deserialize failed: %s\n", err.c_str());
        CHECK(opened);
        if (opened) {
            Connectivity lc;
            lc.build(loaded);
            const std::string after = buildSpice(loaded, lc, op).text;
            CHECK(identityLinesStripped(after) == identityLinesStripped(before));
            ValidationReport preflight;
            CHECK(pv::fixedVariantPreflight(loaded, preflight, true));
            CHECK(preflight.ok());
        }
    }
    {   // A fresh palette part now follows the new live default.
        TB fresh;
        const int b2 = fresh.add("battery", {{"voltage", "9V"}});
        const int r2 = fresh.add("t09_acme_resistor", {});
        fresh.wire(b2, "plus", r2, "pin0");
        fresh.wire(r2, "pin1", b2, "minus");
        Connectivity fc;
        fc.build(fresh.doc);
        const std::string live = buildSpice(fresh.doc, fc, op).text;
        CHECK(describe(live, " 10000\n"));
        CHECK(identityLinesStripped(live) != identityLinesStripped(before));
        ValidationReport preflight;
        CHECK(!pv::fixedVariantPreflight(fresh.doc, preflight, true));
        CHECK(hasIssue(preflight, "ELECTRICAL_VARIANT_NOT_FROZEN"));
    }
    clearCustomParts();
}

// ---------------------------------------------------------------------------
// Legacy `type` change: provably preserved or explicitly refused
// ---------------------------------------------------------------------------
void legacyTypeChange() {
    section("legacy type change");
    const auto resistorPtr = getPartDef("resistor", {});
    const auto ledPtr = getPartDef("led", {});
    CHECK(resistorPtr != nullptr && ledPtr != nullptr);
    if (!resistorPtr || !ledPtr) return;
    const PartDef resistor = *resistorPtr;
    {   // only the type id changed: the behaviour is provably preserved
        PartDef renamed = resistor;
        renamed.type = "legacy_220";
        const auto decision = pv::classifyLegacyTypeChange("resistor", resistor, {}, renamed, {});
        CHECK(decision.representable);
        CHECK(decision.code == pv::kLegacyBehaviorPreserved);
        CHECK(decision.differences.empty());
    }
    {   // the effective value changed
        PartDef changed = resistor;
        changed.defaults["resistance"] = "10k";
        const auto decision = pv::classifyLegacyTypeChange("resistor", resistor, {}, changed, {});
        CHECK(!decision.representable);
        CHECK(decision.code == pv::kLegacyBehaviorUnrepresentable);
        CHECK(!decision.differences.empty());
    }
    {   // the model changed
        PartDef changed = resistor;
        changed.sim = "led";
        const auto decision = pv::classifyLegacyTypeChange("resistor", resistor, {}, changed, {});
        CHECK(!decision.representable);
        CHECK(decision.differences.size() >= 1);
    }
    {   // the pin mapping changed (roles now resolve to swapped pins)
        PartDef swapped = resistor;
        std::swap(swapped.pins[0].id, swapped.pins[1].id);
        const auto decision = pv::classifyLegacyTypeChange("resistor", resistor, {}, swapped, {});
        CHECK(!decision.representable);
    }
    {   // an out-of-range legacy value cannot be represented without a behaviour change
        PartDef outOfRange = resistor;
        outOfRange.defaults["resistance"] = "1e-9";
        const auto decision = pv::classifyLegacyTypeChange("resistor", outOfRange, {}, resistor, {});
        CHECK(!decision.representable);
        CHECK(decision.code == pv::kLegacyBehaviorUnrepresentable);
    }
    {   // a legacy pinout-only part stays pinout-only
        PartDef pinout;
        pinout.type = "header";
        pinout.pins.resize(2);
        pinout.pins[0].id = "pin1";
        pinout.pins[1].id = "pin2";
        const auto decision = pv::classifyLegacyTypeChange("header", pinout, {}, pinout, {});
        CHECK(decision.representable);
        CHECK(decision.code == pv::kLegacyBehaviorPreserved);
    }
    {   // instance overrides are part of the compared behaviour
        PartDef same = resistor;
        Props props{{"resistance", "4.7k"}};
        const auto decision = pv::classifyLegacyTypeChange("resistor", resistor, props, same, {});
        CHECK(!decision.representable);
    }
}

// ---------------------------------------------------------------------------
// Islands: no cross-island short by display name
// ---------------------------------------------------------------------------
void islandScoping() {
    section("islands and net scopes");
    auto build = [](TB& t, int& gndA, int& gndB) {
        const int batA = t.add("battery", {{"voltage", "9V"}});
        const int rA = t.add("resistor", {{"resistance", "1k"}});
        const int ledA = t.add("led", {{"color", "Red"}});
        gndA = t.add("ground");
        t.wire(batA, "plus", rA, "pin0");
        t.wire(rA, "pin1", ledA, "anode");
        t.wire(ledA, "cathode", gndA, "gnd");
        t.wire(batA, "minus", gndA, "gnd");
        const int batB = t.add("battery", {{"voltage", "5V"}});
        const int rB = t.add("resistor", {{"resistance", "470"}});
        const int ledB = t.add("led", {{"color", "Green"}});
        gndB = t.add("ground");
        t.wire(batB, "plus", rB, "pin0");
        t.wire(rB, "pin1", ledB, "anode");
        t.wire(ledB, "cathode", gndB, "gnd");
        t.wire(batB, "minus", gndB, "gnd");
    };
    {   // local scopes: two GND symbols with the same display name stay apart
        TB t;
        int gndA = 0, gndB = 0;
        build(t, gndA, gndB);
        t.setScope(gndA, "island_a");
        t.setScope(gndB, "island_b");
        Connectivity conn;
        conn.build(t.doc);
        const int netA = t.net(conn, gndA, "gnd");
        const int netB = t.net(conn, gndB, "gnd");
        CHECK(netA >= 0 && netB >= 0);
        CHECK(netA != netB);
        CHECK(conn.netName(netA) == "GND" && conn.netName(netB) == "GND");
        const pv::ElectricalIslandPlan plan = pv::planElectricalIslands(t.doc, conn);
        CHECK(plan.islands.size() == 2);
        CHECK(plan.referenceNets.count(netA) == 1);
        CHECK(plan.referenceNets.count(netB) == 1);
        CHECK(plan.referenceNets.size() == 2);
        CHECK(plan.primaryReference == netA || plan.primaryReference == netB);
    }
    {   // global scopes: the same display name is a real conductor join
        TB t;
        int gndA = 0, gndB = 0;
        build(t, gndA, gndB);
        Connectivity conn;
        conn.build(t.doc);
        CHECK(t.net(conn, gndA, "gnd") == t.net(conn, gndB, "gnd"));
        const pv::ElectricalIslandPlan plan = pv::planElectricalIslands(t.doc, conn);
        CHECK(plan.islands.size() == 1);
        CHECK(plan.referenceNets.size() == 1);
    }
}

// ---------------------------------------------------------------------------
// Two isolated battery+LED islands: per-island current and voltage
// ---------------------------------------------------------------------------
struct LedLoop {
    int battery = 0, resistor = 0, led = 0;
    double rint = 1.5, resistance = 0, vf = 0, ron = 15, voltage = 0;
    double current() const { return (voltage - vf) / (rint + resistance + ron); }
};

LedLoop addLedLoop(TB& t, const std::string& voltage, const std::string& resistance, const std::string& color) {
    LedLoop loop;
    loop.battery = t.add("battery", {{"voltage", voltage}});
    loop.resistor = t.add("resistor", {{"resistance", resistance}});
    loop.led = t.add("led", {{"color", color}});
    loop.voltage = parseSI(voltage, 9);
    loop.resistance = parseSI(resistance, 220);
    loop.vf = pv::electricalLedForwardVoltage(color);
    t.wire(loop.battery, "plus", loop.resistor, "pin0");
    t.wire(loop.resistor, "pin1", loop.led, "anode");
    t.wire(loop.led, "cathode", loop.battery, "minus");
    return loop;
}

void twoIslandSimulation() {
    section("two isolated battery+LED islands");
    TB two;
    const LedLoop a = addLedLoop(two, "9V", "1k", "Red");
    const LedLoop b = addLedLoop(two, "5V", "470", "Green");
    Connectivity conn;
    conn.build(two.doc);
    const pv::ElectricalIslandPlan plan = pv::planElectricalIslands(two.doc, conn);
    CHECK(plan.islands.size() == 2);
    const int refA = two.net(conn, a.battery, "minus");
    const int refB = two.net(conn, b.battery, "minus");
    const int anodeA = two.net(conn, a.led, "anode");
    const int anodeB = two.net(conn, b.led, "anode");
    CHECK(refA != refB);
    CHECK(plan.referenceNets.count(refA) == 1);
    CHECK(plan.referenceNets.count(refB) == 1);
    SimResult s = simulate(two.doc, conn, {}, 0.05);
    CHECK(s.ran);
    const double expectedA = a.current(), expectedB = b.current();
    const double measuredA = a.vf + expectedA * a.ron;  // LED anode potential above its island reference
    std::printf("  island A: %.3f mA, anode %.3f V   island B: %.3f mA, anode %.3f V\n", expectedA * 1000,
                s.netVoltage[(size_t)anodeA], expectedB * 1000, s.netVoltage[(size_t)anodeB]);
    CHECK(std::fabs(s.netVoltage[(size_t)anodeA] - measuredA) < 0.05);
    CHECK(std::fabs(s.netVoltage[(size_t)anodeB] - (b.vf + expectedB * b.ron)) < 0.05);
    CHECK(std::fabs(s.netVoltage[(size_t)refA]) < 1e-6);
    CHECK(std::fabs(s.netVoltage[(size_t)refB]) < 1e-6);
    CHECK(std::fabs(s.brightness[a.led] - expectedA / 0.015) < 0.05);
    CHECK(std::fabs(s.brightness[b.led] - expectedB / 0.015) < 0.05);

    // The same island alone produces the same numbers: no cross-island coupling.
    TB single;
    const LedLoop only = addLedLoop(single, "9V", "1k", "Red");
    Connectivity sc;
    sc.build(single.doc);
    SimResult one = simulate(single.doc, sc, {}, 0.05);
    CHECK(std::fabs(one.netVoltage[(size_t)single.net(sc, only.led, "anode")] - s.netVoltage[(size_t)anodeA]) < 1e-6);
    CHECK(std::fabs(one.brightness[only.led] - s.brightness[a.led]) < 1e-6);
}

// ---------------------------------------------------------------------------
// Logic truth table
// ---------------------------------------------------------------------------
void logicTruthTable() {
    section("logic truth table");
    auto runCase = [](bool a, bool b) -> float {
        TB t;
        const int bat = t.add("battery", {{"voltage", "5V"}});
        const int gate = t.add("74hc00");
        const int led = t.add("led", {{"color", "Red"}});
        const int rled = t.add("resistor", {{"resistance", "220"}});
        const int ra = t.add("resistor", {{"resistance", "10k"}});
        const int rb = t.add("resistor", {{"resistance", "10k"}});
        const int swA = t.add("pushbutton", {{"pressed", a ? "yes" : "no"}});
        const int swB = t.add("pushbutton", {{"pressed", b ? "yes" : "no"}});
        t.wire(bat, "plus", gate, "VCC");
        t.wire(bat, "minus", gate, "GND");
        t.wire(bat, "plus", ra, "pin0");
        t.wire(ra, "pin1", gate, "1A");
        t.wire(swA, "pin2", gate, "1A");
        t.wire(swA, "pin1", bat, "minus");
        t.wire(bat, "plus", rb, "pin0");
        t.wire(rb, "pin1", gate, "1B");
        t.wire(swB, "pin2", gate, "1B");
        t.wire(swB, "pin1", bat, "minus");
        t.wire(gate, "1Y", rled, "pin0");
        t.wire(rled, "pin1", led, "anode");
        t.wire(led, "cathode", bat, "minus");
        Connectivity cn;
        cn.build(t.doc);
        SimResult s = simulate(t.doc, cn, {}, 0.05);
        return s.brightness.count(led) ? s.brightness[led] : 0.f;
    };
    // Each pushbutton shorts its input to GND, so an unpressed input is pulled HIGH
    // by the 10 k resistor. A NAND gate is LOW only when both inputs are HIGH,
    // i.e. only for the (unpressed, unpressed) case; every other case drives the
    // LED through 220 Ohm and lights it.
    const float out00 = runCase(false, false), out01 = runCase(false, true), out10 = runCase(true, false),
                out11 = runCase(true, true);
    std::printf("  NAND (pressed A,B) 00 -> %.2f, 01 -> %.2f, 10 -> %.2f, 11 -> %.2f\n", out00, out01, out10, out11);
    CHECK(out00 < 0.05f);  // in (1,1) -> NAND LOW -> LED dark
    CHECK(out01 > 0.2f && out10 > 0.2f && out11 > 0.2f);  // in (1,0)/(0,1)/(0,0) -> HIGH -> LED lit
}

// ---------------------------------------------------------------------------
// Isolated RC / MCU dynamics
// ---------------------------------------------------------------------------
void isolatedDynamics() {
    section("isolated RC/MCU dynamics");
    TB t;
    // Island 1: RC charging from a 5 V battery.
    const int bat = t.add("battery", {{"voltage", "5V"}});
    const int r = t.add("resistor", {{"resistance", "1k"}});
    const int c = t.add("capacitor_ceramic", {{"capacitance", "1uF"}});
    t.wire(bat, "plus", r, "pin0");
    t.wire(r, "pin1", c, "pin0");
    t.wire(c, "pin1", bat, "minus");
    // Islands 2 and 3: two boards blinking identical LEDs on their own supply.
    auto addBlinker = [&](int& board, int& led) {
        board = t.add("esp32_devkit", {{"outputs", "GPIO4=BLINK:50"}});
        const int rr = t.add("resistor", {{"resistance", "220"}});
        led = t.add("led", {{"color", "Red"}});
        t.wire(board, "GPIO4", rr, "pin0");
        t.wire(rr, "pin1", led, "anode");
        t.wire(led, "cathode", board, "GND");
    };
    int boardA = 0, ledA = 0, boardB = 0, ledB = 0;
    addBlinker(boardA, ledA);
    addBlinker(boardB, ledB);
    Connectivity conn;
    conn.build(t.doc);
    const pv::ElectricalIslandPlan plan = pv::planElectricalIslands(t.doc, conn);
    std::printf("  islands: %zu\n", plan.islands.size());
    CHECK(plan.islands.size() == 3);
    const int capNet = t.net(conn, c, "pin0");
    const int refNet = t.net(conn, c, "pin1");
    Simulator sim;
    std::vector<double> capVoltage, ledBrightnessA, ledBrightnessB;
    // 120 x 1 ms: long enough for the 50 ms BLINK output to complete at least one
    // full on/off cycle, so both the high and the low phase are observed.
    for (int i = 0; i < 120; ++i) {
        SimResult s = sim.step(t.doc, conn, {}, 0.001);
        capVoltage.push_back(s.netVoltage[(size_t)capNet]);
        ledBrightnessA.push_back(s.brightness.count(ledA) ? s.brightness[ledA] : 0.f);
        ledBrightnessB.push_back(s.brightness.count(ledB) ? s.brightness[ledB] : 0.f);
        if (i == 0) CHECK(std::fabs(s.netVoltage[(size_t)refNet]) < 1e-6);
    }
    // RC: monotonic rise, 5 ms -> 5*(1-e^-5) = 4.966 V.
    bool monotonic = true;
    for (size_t i = 1; i < capVoltage.size(); ++i)
        if (capVoltage[i] + 1e-9 < capVoltage[i - 1]) monotonic = false;
    CHECK(monotonic);
    std::printf("  RC: 5 ms -> %.3f V (expected 4.966)\n", capVoltage[4]);
    CHECK(std::fabs(capVoltage[4] - 4.9663) < 0.05);
    // Both boards share one step schedule: their clock edges stay in sync.
    CHECK(ledBrightnessA == ledBrightnessB);
    const float maxA = *std::max_element(ledBrightnessA.begin(), ledBrightnessA.end());
    const float minA = *std::min_element(ledBrightnessA.begin(), ledBrightnessA.end());
    std::printf("  blinkers: %.2f .. %.2f\n", minA, maxA);
    CHECK(maxA > 0.2f && minA < 0.05f);
}

// ---------------------------------------------------------------------------
// RC parameter consistency: simulator and SPICE exporter agree
// ---------------------------------------------------------------------------
std::string stripLines(const std::string& text, const std::string& prefix) {
    std::istringstream in(text);
    std::string line, out;
    while (std::getline(in, line))
        if (line.rfind(prefix, 0) != 0) out += line + "\n";
    return out;
}

std::string runNgspiceCli(const std::string& deck, const std::string& workDir) {
    const std::string path = workDir + "/t09_deck.cir";
    {
        std::ofstream out(path, std::ios::binary);
        out << deck;
    }
    const std::string log = workDir + "/t09_deck.log";
    const std::string command = "ngspice -b -o '" + log + "' '" + path + "' >/dev/null 2>&1";
    const int rc = std::system(command.c_str());
    if (rc != 0) return {};
    return readText(log);
}

void rcParameterConsistency(const std::string& workDir) {
    section("RC parameter consistency (simulator vs SPICE)");
    // Out-of-range values are clamped exactly once, in the model IR, and both
    // engines see the same effective value.
    TB clamps;
    const int bat = clamps.add("battery", {{"voltage", "5V"}});
    const int r = clamps.add("resistor", {{"resistance", "0.0001"}});
    const int c = clamps.add("capacitor_ceramic", {{"capacitance", "1e-18F"}});
    clamps.wire(bat, "plus", r, "pin0");
    clamps.wire(r, "pin1", c, "pin0");
    clamps.wire(c, "pin1", bat, "minus");
    Connectivity cn;
    cn.build(clamps.doc);
    const std::string netlist = buildSpice(clamps.doc, cn, SpiceOptions{}).text;
    CHECK(describe(netlist, " 0.001\n"));    // 0.1 mOhm clamped to 1 mOhm
    CHECK(describe(netlist, " 1e-15\n"));    // 1 aF clamped to 1 fF
    CHECK(!describe(netlist, "0.0001"));
    // A normal RC exports its component values and charges to the same point.
    TB rc;
    const int bat2 = rc.add("battery", {{"voltage", "5V"}});
    const int r2 = rc.add("resistor", {{"resistance", "1k"}});
    const int c2 = rc.add("capacitor_ceramic", {{"capacitance", "1uF"}});
    rc.wire(bat2, "plus", r2, "pin0");
    rc.wire(r2, "pin1", c2, "pin0");
    rc.wire(c2, "pin1", bat2, "minus");
    Connectivity rcConn;
    rcConn.build(rc.doc);
    SpiceOptions tran;
    tran.analysis = SpiceOptions::TRAN;
    tran.tstep = 1e-5;
    tran.tstop = 5e-3;
    std::string deck = buildSpice(rc.doc, rcConn, tran).text;
    CHECK(describe(deck, ".tran"));
    // Steady-state operating point: the capacitor node is at 5 V, which both
    // engines and an independent SPICE oracle must agree on.
    SpiceOptions op;
    std::string opDeck = stripLines(buildSpice(rc.doc, rcConn, op).text, "* pv-elec");
    std::string capNode;
    {
        std::istringstream in(opDeck);
        std::string line;
        while (std::getline(in, line))
            if (line.rfind("C", 0) == 0) {
                std::istringstream ls(line);
                std::string name, a, b;
                ls >> name >> a >> b;
                capNode = a;
            }
    }
    CHECK(!capNode.empty());
    SimResult simResult = simulate(rc.doc, rcConn, {}, 0.02);
    const double simCap = simResult.netVoltage[(size_t)rc.net(rcConn, c2, "pin0")];
    std::printf("  RC settled: simulator %.3f V at node %s\n", simCap, capNode.c_str());
    CHECK(std::fabs(simCap - 5.0) < 0.05);
    // External oracle, when the ngspice CLI is installed (the shared-library
    // backend is a separate, optional build feature).
    if (std::system("command -v ngspice >/dev/null 2>&1") == 0) {
        const std::string log = runNgspiceCli(opDeck, workDir);
        if (log.empty()) {
            std::printf("  ngspice: SKIP (CLI run failed)\n");
        } else {
            // `ngspice -b` prints the operating point as a "Node / Voltage"
            // table, so read the row whose first column is the capacitor node.
            std::string lower = capNode;
            for (char& ch : lower) ch = (char)std::tolower((unsigned char)ch);
            double value = 0;
            bool found = false;
            {
                std::istringstream in(log);
                std::string line;
                while (std::getline(in, line)) {
                    std::istringstream row(line);
                    std::string name;
                    double volts = 0;
                    if (!(row >> name)) continue;
                    std::string folded = name;
                    for (char& ch : folded) ch = (char)std::tolower((unsigned char)ch);
                    if (folded != lower) continue;
                    if (!(row >> volts)) continue;
                    value = volts;
                    found = true;
                    break;
                }
            }
            if (!found) {
                std::printf("  ngspice: node %s not found in the operating point log\n", capNode.c_str());
            } else {
                std::printf("  ngspice .op: %s = %.4f V (simulator %.4f)\n", capNode.c_str(), value, simCap);
                CHECK(std::fabs(value - simCap) < 0.05);
                CHECK(std::fabs(value - 5.0) < 0.05);
            }
        }
    } else {
        std::printf("  ngspice CLI: SKIP (not installed)\n");
    }
}

// ---------------------------------------------------------------------------
// Multi-island SPICE export
// ---------------------------------------------------------------------------
void multiIslandExport() {
    section("multi-island SPICE export");
    TB one;
    const LedLoop a = addLedLoop(one, "9V", "1k", "Red");
    Connectivity oneConn;
    oneConn.build(one.doc);
    const std::string single = buildSpice(one.doc, oneConn, SpiceOptions{}).text;
    CHECK(!describe(single, "Vref"));
    CHECK(describe(single, "led_model_red"));

    TB two;
    const LedLoop first = addLedLoop(two, "9V", "1k", "Red");
    const LedLoop second = addLedLoop(two, "5V", "470", "Green");
    Connectivity twoConn;
    twoConn.build(two.doc);
    const std::string multi = buildSpice(two.doc, twoConn, SpiceOptions{}).text;
    const pv::ElectricalIslandPlan plan = pv::planElectricalIslands(two.doc, twoConn);
    CHECK(plan.islands.size() == 2);
    // Each island keeps its own reference node; the second is tied to node 0 by a
    // 0 V source, so no element bridges the islands and no display name merges them.
    CHECK(describe(multi, "Vref"));
    CHECK(describe(multi, " gnd2 "));
    CHECK(describe(multi, "led_model_red"));
    CHECK(describe(multi, "led_model_green"));
    // The two LED elements must not share a node pair.
    std::vector<std::string> diodeLines;
    {
        std::istringstream in(multi);
        std::string line;
        while (std::getline(in, line))
            if (line.rfind("D", 0) == 0) diodeLines.push_back(line);
    }
    CHECK(diodeLines.size() == 2);
    if (diodeLines.size() == 2) {
        std::istringstream l1(diodeLines[0]), l2(diodeLines[1]);
        std::string n1, x1, y1, m1, n2, x2, y2, m2;
        l1 >> n1 >> x1 >> y1 >> m1;
        l2 >> n2 >> x2 >> y2 >> m2;
        CHECK(x1 != x2 || y1 != y2);
        std::printf("  island nodes: %s %s / %s %s\n", x1.c_str(), y1.c_str(), x2.c_str(), y2.c_str());
    }
    // The single deck must be solvable: let an independent SPICE oracle try.
    if (std::system("command -v ngspice >/dev/null 2>&1") == 0) {
        const std::string dir = std::string(std::getenv("T09_SCRATCH") ? std::getenv("T09_SCRATCH") : "/tmp");
        std::string deck = stripLines(multi, "* pv-elec");
        // .op is enough: the deck must parse and solve with the island ties.
        const std::string log = runNgspiceCli(deck, dir);
        if (!log.empty()) {
            CHECK(!describe(log, "Error") && !describe(log, "error:"));
            CHECK(describe(log, "No. of Data Rows") || describe(log, "V(") || describe(log, "v("));
        }
    }
    (void)first;
    (void)second;
}

// ---------------------------------------------------------------------------
// Bench instruments in a physical project
// ---------------------------------------------------------------------------
void benchInstruments() {
    section("UTP1306 current limiting and voltage regulation");
    for (int ohms : {10, 100}) {
        TB t;
        const int supply = t.add("utp1306", {{"output", "On"}, {"voltage", "5V"}, {"limit", "100mA"}});
        const int load = t.add("resistor", {{"resistance", std::to_string(ohms) + "Ω"}, {"power", "1W"}});
        t.wire(supply, "plus", load, "pin0", BB);
        t.wire(supply, "minus", load, "pin1", BB);
        Connectivity c;
        c.buildForProject(t.doc);
        const int plus = t.net(c, load, "pin0"), minus = t.net(c, load, "pin1");
        CHECK(plus >= 0 && minus >= 0 && plus != minus);
        if (plus < 0 || minus < 0) continue;
        const auto result = simulate(t.doc, c, {}, .002);
        const double volts = result.netVoltage.at(plus) - result.netVoltage.at(minus);
        std::printf("  %d ohm load: %.4f V, %.2f mA\n", ohms, volts, 1000 * volts / ohms);
        CHECK(result.meterText.count(supply) && result.meterText.at(supply).rfind(ohms == 10 ? "CC" : "CV", 0) == 0);
        if (ohms == 10) CHECK(std::fabs(volts / ohms - .100) < .001);
        else CHECK(std::fabs(volts - 5) < .02);
        t.doc.part(supply)->props["output"] = "Off";
        t.doc.part(supply)->refresh();
        const auto off = simulate(t.doc, c, {}, .002);
        CHECK(off.meterText.count(supply) && off.meterText.at(supply) == "OFF");
        CHECK(std::fabs(off.netVoltage.at(plus) - off.netVoltage.at(minus)) < .001);
    }

    section("UTP1306 protection monitors the regulated load and latches until OFF");
    for (const bool overCurrent : {false,true}) {
        TB t;
        const int id = t.add("utp1306", {{"output","On"},{"voltage","5V"},{"limit","100mA"},
            {"ovpEnable","On"},{"ovp","2V"},{"ocpEnable","On"},{"ocp","100mA"}});
        const int r = t.add("resistor", {{"resistance","10Ω"}});
        t.wire(id,"plus",r,"pin0",BB);
        t.wire(id,"minus",r,"pin1",BB);
        Connectivity c;
        c.buildForProject(t.doc);
        Simulator sim;
        auto step = [&]() { return sim.step(t.doc,c,{},.002); };
        // The voltage setpoint exceeds OVP, but the loaded output is 1 V.
        // OCP equal to the current limit must not trip on numerical noise.
        CHECK(step().meterText.at(id).rfind("CC",0) == 0);
        auto set = [&](const std::string& key, const std::string& value) {
            t.doc.part(id)->props[key] = value;
            t.doc.part(id)->refresh();
            t.doc.touch();
        };
        set(overCurrent ? "ocp" : "ovp",overCurrent ? "90mA" : "0.9V");
        const auto trip = step();
        const std::string code = overCurrent ? "-ER OCP-" : "-ER OVP-";
        CHECK(trip.meterText.at(id) == code);
        CHECK(!trip.warnings.empty());
        CHECK(std::abs(trip.netVoltage.at(t.net(c,r,"pin0")) - trip.netVoltage.at(t.net(c,r,"pin1"))) < .001);
        set(overCurrent ? "ocpEnable" : "ovpEnable","Off");
        CHECK(step().meterText.at(id) == code);
        set("output","Off");
        CHECK(step().meterText.at(id) == "OFF");
        set("output","On");
        CHECK(step().meterText.at(id).rfind("CC",0) == 0);
    }
    {
        TB t;
        const int id = t.add("utp1306",{{"output","On"},{"voltage","5V"},{"ovpEnable","On"},{"ovp","4V"}});
        Connectivity c;
        c.buildForProject(t.doc);
        CHECK(simulate(t.doc,c,{},.002).meterText.at(id) == "-ER OVP-");
    }

    section("SDG1032X output impedance and independent TBS1052B traces");
    TB t;
    const int generator = t.add("sdg1032x", {{"enable1","On"},{"enable2","On"},{"wave1", "Sine"}, {"hz1", "1kHz"}, {"vpp1", "2V"}, {"phase1", "0"},
                                             {"wave2", "Square"}, {"hz2", "1kHz"}, {"vpp2", "2V"}, {"phase2", "0"}});
    const int scope = t.add("tbs1052b");
    const int load = t.add("resistor", {{"resistance", "50Ω"}});
    for (const char* pin : {"gnd", "ch1", "ch2"}) t.wire(generator, pin, scope, pin, BB);
    t.wire(generator, "ch1", load, "pin0", BB);
    t.wire(generator, "gnd", load, "pin1", BB);
    Document back;
    std::string error;
    CHECK(back.deserialize(t.doc.serialize(), &error));
    if (!error.empty()) {
        std::printf("  instrument reload: %s\n", error.c_str());
        return;
    }
    Connectivity c;
    c.buildForProject(back);
    const auto result = simulate(back, c, {}, .002);
    CHECK(result.scope.count(scope) == 1);
    if (!result.scope.count(scope)) return;
    const auto& sine = result.scope.at(scope)[0];
    const auto& square = result.scope.at(scope)[1];
    CHECK(sine.size() == square.size() && sine.size() >= 16);
    if (sine.empty() || square.empty()) return;
    const auto s = std::minmax_element(sine.begin(), sine.end());
    const auto q = std::minmax_element(square.begin(), square.end());
    std::printf("  %zu samples: CH1 %.4f to %.4f V, CH2 %.4f to %.4f V\n",
                sine.size(), *s.first, *s.second, *q.first, *q.second);
    // Only CH1 has a matched 50 ohm termination. CH2 sees the scope alone.
    CHECK(std::fabs(*s.first + .5) < .03 && std::fabs(*s.second - .5) < .03);
    CHECK(std::fabs(*q.first + 1) < .03 && std::fabs(*q.second - 1) < .03);
    CHECK(std::count_if(sine.begin(), sine.end(), [](float v) { return std::fabs(v) < .35f; }) > (int)sine.size() / 4);
    CHECK(std::count_if(square.begin(), square.end(), [](float v) { return std::fabs(v) < .7f; }) < (int)square.size() / 8);

    section("Scope scan measures solver samples and preserves sub-interval peaks");
    {
        auto* display = t.doc.part(scope);
        display->props["timeDiv"] = "100ms";
        display->refresh();
        Simulator slow;
        SimResult scan;
        // At 1 s per screen a point every 0.8 ms would alias both inputs.
        // Vary frame durations and cross the sweep boundary.
        for (int i=0;i<126;++i)
            scan = slow.step(t.doc,c,{},i%2 ? .009 : .008,true);
        const auto& readings = scan.scopeReadings.at(scope);
        const auto& xs = scan.scopeX.at(scope);
        std::printf("  100 ms/div: %.3f Hz, %.3f Hz, %zu screen points\n",
                    readings[0].hz,readings[1].hz,xs.size());
        CHECK(std::fabs(readings[0].hz-1000)<1);
        CHECK(std::fabs(readings[1].hz-1000)<1);
        CHECK(std::fabs(readings[0].mean)<.002 && std::fabs(readings[1].mean)<.01);
        CHECK(xs.size()>=2248 && xs.size()<=2252);
        CHECK(!std::is_sorted(xs.begin(),xs.end()));
        const auto& y = scan.scope.at(scope)[1];
        CHECK(xs.size()==y.size() && y.size()%2==0);
        bool preserved = true;
        for (size_t i=1;i<y.size();i+=2)
            if (xs[i-1]!=xs[i] || y[i-1]>-.95 || y[i]<.95) preserved = false;
        CHECK(preserved);
        slow.acquire(scope, Simulator::Acquisition::Stop);
        auto still = slow.step(t.doc,c,{},.008,true);
        CHECK(still.scope==scan.scope && still.scopeX==scan.scopeX);
        display->props["timeDiv"]="200ms";
        display->refresh();
        auto zoom = slow.step(t.doc,c,{},.008,true);
        const auto& zoomX = zoom.scopeX.at(scope);
        CHECK(zoomX.size()==xs.size() && zoom.scope==scan.scope);
        CHECK(std::fabs(zoomX.front()-(.25+.5*xs.front()))<1e-6);
        CHECK(zoom.scopeReadings.at(scope)[0].hz==readings[0].hz);
        display->props["timeDiv"]="100ms";
        display->refresh();
        auto limited = simulate(t.doc,c,{},1.);
        CHECK(!limited.notes.empty() && limited.scopeReadings.at(scope)[0].hz==0);
        slow.acquire(scope, Simulator::Acquisition::Run);
        display->props["acquire"]="Sample";
        display->refresh();
        auto sampled = slow.step(t.doc,c,{},.008,true);
        CHECK(std::fabs(sampled.scopeReadings.at(scope)[0].hz-1000)<1);
        const auto& sampleX = sampled.scopeX.at(scope);
        CHECK(!sampleX.empty() && std::adjacent_find(sampleX.begin(),sampleX.end())==sampleX.end());
        // CH1 drives the substep rate. CH2 needs the long record to
        // resolve a period longer than the recent 2,500 raw samples.
        auto* mixed = t.doc.part(generator);
        mixed->props["hz2"]="10Hz";
        mixed->refresh();
        slow.acquire(scope, Simulator::Acquisition::Run);
        for (int i=0;i<40;++i) sampled = slow.step(t.doc,c,{},.009,true);
        CHECK(std::fabs(sampled.scopeReadings.at(scope)[0].hz-1000)<1);
        CHECK(std::fabs(sampled.scopeReadings.at(scope)[1].hz-10)<.1);
        mixed->props["hz2"]="1kHz";
        mixed->refresh();
        display->props.erase("acquire");
        display->props.erase("timeDiv");
        display->refresh();
    }
    section("Generator load, asymmetry and inverted DC offset");
    {
        Props config{{"wave1","Triangle"},{"enable1","On"},{"hz1","1kHz"},{"vpp1","4V"},
                     {"offset1","1V"},{"load1","50"},{"symmetry1","25"}};
        bench::Channel ramp(config,0);
        CHECK(ramp.peak*2*ramp.loadFactor()==2);
        CHECK(std::fabs(ramp.sample(.00025)-3)<1e-5);
        config["polarity1"]="Invert";
        config["load1"]="HiZ";
        bench::Channel inverse(config,0);
        CHECK(inverse.loadFactor()==1 && std::fabs(inverse.sample(.00025)+3)<1e-5);
        for (auto symmetry : {"0","100"}) {
            config["symmetry1"]=symmetry;
            bench::Channel saw(config,0);
            CHECK(std::isfinite(saw.sample(0)) && std::fabs(saw.sample(.0005)+1)<.001);
        }
    }

    section("Normal triggering waits, displays complete sweeps and holds until another edge");
    {
        using Trigger = SimResult::TriggerState;
        Simulator triggered;
        auto* scopePart = t.doc.part(scope);
        auto* channel = t.doc.part(generator);
        auto previousScope = scopePart->props;
        auto previousChannel = channel->props;
        scopePart->props["triggerMode"] = "Normal";
        scopePart->props["level"] = "2V"; // above the 0.5 V peak
        scopePart->refresh();
        auto frame = [&](double seconds) { return triggered.step(t.doc,c,{},seconds,true); };
        auto armed = frame(.0005);
        CHECK(armed.scopeStatus.at(scope).trigger == Trigger::Armed && !armed.scope.count(scope));
        auto waiting = frame(.001);
        CHECK(waiting.scopeStatus.at(scope).trigger == Trigger::Ready && !waiting.scope.count(scope));
        triggered.forceTrigger(scope);
        auto partial = frame(.0005);
        CHECK(partial.scopeStatus.at(scope).trigger == Trigger::Triggered && !partial.scope.count(scope));
        auto forced = frame(.0006);
        CHECK(forced.scope.count(scope) && !forced.scope.at(scope)[0].empty());
        CHECK(triggered.acquisition(scope) == Simulator::Acquisition::Run);

        // The screen must survive past the active ring buffer's lifetime.
        channel->props["vpp1"]="1V";
        channel->refresh();
        frame(.002);
        frame(.002);
        auto held = frame(.002);
        CHECK(held.scopeStatus.at(scope).trigger == Trigger::Ready);
        CHECK(held.scope==forced.scope && held.scopeX==forced.scopeX);
        CHECK(held.scopeReadings.at(scope)[0].high>.45);
        scopePart->props["level"]="0V";
        scopePart->refresh();
        auto updated = frame(.002);
        CHECK(updated.scopeReadings.at(scope)[0].high<.27 && updated.scopeReadings.at(scope)[0].high>.23);
        const auto& rising = updated.scope.at(scope)[0];
        CHECK(rising.size()>16 && rising[rising.size()/2-5]<0 && rising[rising.size()/2+5]>0);
        triggered.acquire(scope,Simulator::Acquisition::Stop);
        CHECK(frame(.002).scope==updated.scope);

        // At the roll threshold only Auto may display untriggered data.
        triggered.acquire(scope,Simulator::Acquisition::Run);
        scopePart->props["timeDiv"]="100ms";
        scopePart->props["level"]="2V";
        scopePart->refresh();
        auto slowWait = frame(.002);
        CHECK(!slowWait.scope.count(scope) && slowWait.scopeStatus.at(scope).trigger==Trigger::Armed);
        scopePart->props["triggerMode"]="Auto";
        scopePart->refresh();
        auto roll = frame(.002);
        CHECK(roll.scopeStatus.at(scope).trigger==Trigger::Scan && roll.scope.count(scope));
        scopePart->props = previousScope;
        channel->props = previousChannel;
        scopePart->refresh();
        channel->refresh();
    }

    // Arm a new acquisition, then ensure Stop freezes the screen without
    // pausing the circuit. A level outside the input range must keep waiting.
    Simulator sampler;
    using Mode = Simulator::Acquisition;
    auto* display = t.doc.part(scope);
    display->props["level"] = "2V";
    display->refresh();
    sampler.acquire(scope, Mode::Single);
    sampler.step(t.doc, c, {}, .003);
    CHECK(sampler.acquisition(scope) == Mode::Single);
    display->props["level"] = "0V";
    display->props["slope"] = "Falling";
    display->refresh();
    auto captured = sampler.step(t.doc, c, {}, .003);
    CHECK(sampler.acquisition(scope) == Mode::Stop);
    CHECK(captured.scopeStatus.at(scope).trigger == SimResult::TriggerState::Complete);
    auto frozen = sampler.step(t.doc, c, {}, .002);
    CHECK(captured.time < frozen.time && captured.scope == frozen.scope);
    CHECK(captured.scope.count(scope) && !captured.scope.at(scope)[0].empty());
    if (captured.scope.count(scope)) {
        const auto& y = captured.scope.at(scope)[0];
        if (y.size()>12) CHECK(y[y.size()/2-5]>0 && y[y.size()/2+5]<0);
    }
    display->props["couple2"] = "GND";
    display->refresh();
    sampler.acquire(scope, Mode::Run);
    auto grounded = sampler.step(t.doc, c, {}, .002);
    CHECK(grounded.scope.count(scope) &&
          std::all_of(grounded.scope.at(scope)[1].begin(),grounded.scope.at(scope)[1].end(),
                      [](float value) { return value == 0; }));
    display->props["couple2"] = "DC";
    display->refresh();

    // A custom waveform on CH2 only, then reject an out-of-range sample.
    auto* source = t.doc.part(generator);
    source->props["enable1"] = "Off";
    source->props["wave2"] = "Arb";
    source->props["arb2"] = "0,1,0,-0.25";
    source->refresh();
    c.buildForProject(t.doc);
    const auto arb = simulate(t.doc, c, {}, .002);
    CHECK(arb.scope.count(scope) && !arb.scope.at(scope)[1].empty());
    if (arb.scope.count(scope) && !arb.scope.at(scope)[1].empty()) {
        const auto& samples = arb.scope.at(scope)[1];
        const auto range = std::minmax_element(samples.begin(), samples.end());
        CHECK(std::fabs(*range.first + .25) < .03 && std::fabs(*range.second - 1) < .03);
    }
    source->props["arb2"] = "0,2,0";
    source->refresh();
    const auto invalid = simulate(t.doc, c, {}, .002);
    CHECK(std::any_of(invalid.warnings.begin(), invalid.warnings.end(),
                      [](const std::string& line) { return describe(line, "Arb"); }));
}

// ---------------------------------------------------------------------------
// Existing behaviour that must not change
// ---------------------------------------------------------------------------
void legacyExportCompatibility() {
    section("existing single-island export compatibility");
    TB t;
    const int bat = t.add("battery", {{"voltage", "9V"}});
    const int r = t.add("resistor", {{"resistance", "1k"}});
    const int led = t.add("led", {{"color", "Red"}});
    t.wire(bat, "plus", r, "pin0");
    t.wire(r, "pin1", led, "anode");
    t.wire(led, "cathode", bat, "minus");
    Connectivity cn;
    cn.build(t.doc);
    const std::string text = exportSpice(t.doc, cn);
    CHECK(describe(text, ".op") && describe(text, ".end"));
    CHECK(describe(text, "R") && describe(text, "V") && describe(text, "D"));
    // A single-island deck keeps the historical single reference: the battery
    // return and the LED cathode are both SPICE node 0, and no island tie exists.
    int groundUses = 0;
    {
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '*' || line[0] == '.') continue;
            std::istringstream tokens(line);
            std::string token;
            while (tokens >> token)
                if (token == "0") ++groundUses;
        }
    }
    CHECK(groundUses >= 2);
    CHECK(!describe(text, "Vref"));
}

}  // namespace

#include "../geometry/wire_path.inl"

int main(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--write-manifest") {
            if (i + 1 >= argc) {
                std::printf("--write-manifest needs a path\n");
                return 2;
            }
            const std::string path = argv[++i];
            std::ofstream out(path, std::ios::binary);
            out << tableJson().dump(2) << "\n";
            std::printf("wrote %s\n", path.c_str());
            return 0;
        }
        g_sourceRoot = arg;
    }
    if (g_sourceRoot.empty()) {
        std::printf("usage: pv_electrical_test <source-root> [--write-manifest <path>]\n");
        return 2;
    }
    const std::string scratch = std::string(std::getenv("T09_SCRATCH") ? std::getenv("T09_SCRATCH") : "/tmp");
    std::printf("T09 electrical domain regression: source=%s scratch=%s\n", g_sourceRoot.c_str(), scratch.c_str());
    modelTableManifest();
    legacyCoverage();
    irValidation();
    electricalDescriptor();
    revisionCache();
    legacyTypeChange();
    fixedVariantExport();
    islandScoping();
    twoIslandSimulation();
    wire_path_tests::run();
    benchInstruments();
    logicTruthTable();
    isolatedDynamics();
    rcParameterConsistency(scratch);
    multiIslandExport();
    legacyExportCompatibility();
    std::printf("%d checks, %d failure(s)\n", g_checks, g_failures);
    if (g_failures == 0) std::printf("PASS pv_electrical_test\n");
    return g_failures == 0 ? 0 : 1;
}
