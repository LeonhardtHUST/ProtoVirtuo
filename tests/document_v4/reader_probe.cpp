#include "doc.h"
#ifndef PV_OLD_READER
#include "resources/resource_registry.h"
#endif

#include <cstdlib>
#include <iostream>
#include <filesystem>
#include <stdexcept>

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr); } while (false)

static void emitPartition(const Document& document) {
    Connectivity graph;
    graph.build(document);
    for (const auto& part : document.parts) {
        std::cout << part.id << ' ' << part.label << ' ' << part.type << ' ' << partDefToJson(*part.def).dump() << '\n';
        for (size_t k = 0; k < part.def->pins.size(); ++k) {
            const auto& pin = part.def->pins[k];
            std::cout << pin.id << ' ' << graph.netOf(part.id, int(k));
            for (int view = 0; view != NUM_VIEWS; ++view) if (part.inView(view)) {
                const auto pos = part.pinPos(int(k), view);
                std::cout << ' ' << view << ':' << pos.x << ',' << pos.y << ':' << graph.viewGroup(view, part.id, int(k));
            }
            std::cout << '\n';
        }
    }
    for (const auto& wire : document.wires) {
        std::cout << "wire " << wire.id << ' ' << wire.view << ' ' << wire.layer << ' ' << graph.wireNet(wire.id);
        for (const auto& pos : wire.pts) std::cout << ' ' << pos.x << ',' << pos.y;
        std::cout << '\n';
    }
}

static void emitWorldBoards(const Document& document) {
    std::cout << std::hexfloat;
    for (const auto& p : document.parts) {
        CHECK(p.def->isBreadboard);
        std::cout << p.id << ' ' << p.def->pins.size() << ' ' << p.def->buses.size() << '\n';
        auto pose = [&](Vec2 point) {
            point = p.place[BB].apply(point);
            std::cout << point.x << ',' << point.y << ' ';
        };
        for (const auto& pin : p.def->pins) { std::cout << pin.id << ' '; pose(pin.pos[BB]); std::cout << '\n'; }
        for (const auto& bus : p.def->buses) {
            for (const auto pin : bus) std::cout << p.def->pins[pin].id << ' ';
            std::cout << '\n';
        }
        for (const auto& g : p.def->gfx[BB]) {
            std::cout << g.kind << ' ' << g.w << ' ' << g.r << ' ' << g.fill << ' ' << g.stroke << ' ';
            if (g.kind != Prim::POLY) pose(g.a);
            if (g.kind == Prim::LINE || g.kind == Prim::RECT) pose(g.b);
            for (Vec2 p : g.pts) pose(p);
            std::cout << g.text << '\n';
        }
    }
}

static void emitSubstrate(const Document& document) {
    for (const auto& p : document.parts) if (p.type == "pcb_board") {
        CHECK(p.def && p.def->isBoard && p.def->pins.empty() && p.def->buses.empty());
        const auto bounds = p.worldBounds(PCB);
        std::cout << std::hexfloat << "pcb_board id=" << p.id << " pins=" << p.def->pins.size()
                  << " bounds=" << bounds.x << ',' << bounds.y << ',' << bounds.w << ',' << bounds.h
                  << " width=" << p.prop("width") << " height=" << p.prop("height") << " layers=" << p.prop("layers") << '\n';
    }
}

#ifndef PV_OLD_READER
static void checkSubstrateSchema() {
    const auto descriptor = Json::parse(R"pcb({
      "format":"ProtoVirtuo-part","version":3,"meta":{"id":"pcb_board"},
      "compatibility":{"legacy_type":"pcb_board"},
      "variant":{"id":"default","kind":"resolved","geometry_properties":{"width":"80","height":"50","layers":"two layers (double-sided)"}},
      "part":{"type":"pcb_board","isBoard":true,"views":["pcb"],"pins":[],"buses":[],"holes":[],
        "properties":{"width":"80","height":"50","layers":"two layers (double-sided)"},
        "graphics":{"pcb":[{"k":"rect","a":[0,0],"b":[3149.6064453125,1968.50390625]}]}}})pcb");
    pv::ResourceValidationOptions document;
    document.allowResolvedLegacy = document.allowDocumentPcbSubstrate = true;
    auto validate = [](const Json& json, const pv::ResourceValidationOptions& options) {
        pv::ResourceIssues issues;
        auto result = pv::validateResource(json, issues, options).root;
        CHECK(bool(result) == issues.report().ok());
        return result;
    };
    const auto exact = validate(descriptor, document);
    CHECK(exact && exact->ref().id == "pcb_board" && exact->ref().contentHash == pv::sha256(exact->canonicalBytes()));
    CHECK(!validate(descriptor, {}));
    auto storage = document; storage.allowDocumentPcbSubstrate = false;
    CHECK(!validate(descriptor, storage));
    storage.allowLegacyComponent = true;
    CHECK(!validate(descriptor["part"], storage));
    auto generic = descriptor; generic.erase("compatibility");
    generic.findMember("meta")->set("id", "arbitrary");
    generic.findMember("part")->set("type", "arbitrary");
    CHECK(!validate(generic, document));
    auto hole = descriptor;
    hole.findMember("meta")->set("id", "hole");
    hole.findMember("compatibility")->set("legacy_type", "hole");
    hole.findMember("part")->set("type", "hole");
    CHECK(!validate(hole, document));
    auto row = pv::definitionRefJson(exact->ref()); row.set("document", descriptor);
    auto bundle = Json::parse(R"({"format":"protovirtuo-bundle","version":1,"kind":"catalog","meta":{"id":"test"},"members":[],"resources":[]})");
    bundle.findMember("members")->push(pv::definitionRefJson(exact->ref()));
    bundle.findMember("resources")->push(row);
    CHECK(!validate(bundle, storage) && !validate(bundle, document));
    bundle.set("kind", "assembly"); bundle.erase("members"); bundle.set("assembly", Json::parse(R"({"parts":[]})"));
    CHECK(!validate(bundle, document));
    for (const auto& field : {"electrical", "block"}) {
        auto bad = descriptor; bad.set(field, Json());
        CHECK(!validate(bad, document));
    }
    for (const auto& field : {"netProp", "sim", "simParams", "electrical"}) {
        auto bad = descriptor; bad.findMember("part")->set(field, Json());
        CHECK(!validate(bad, document));
    }
    for (const auto& spec : {std::pair{"pins", R"([{"id":"ghost"}])"}, std::pair{"buses", R"([["ghost","x"]])"},
                            std::pair{"views", R"(["breadboard"] )"}, std::pair{"isBoard", "false"}}) {
        auto bad = descriptor; bad.findMember("part")->set(spec.first, Json::parse(spec.second));
        CHECK(!validate(bad, document));
    }
    for (const auto& spec : {std::pair{"width", "10001"}, std::pair{"height", "NaN"}, std::pair{"layers", "three"}}) {
        auto bad = descriptor;
        bad.findMember("part")->findMember("properties")->set(spec.first, spec.second);
        bad.findMember("variant")->findMember("geometry_properties")->set(spec.first, spec.second);
        CHECK(!validate(bad, document));
    }
    auto changedOutline = descriptor;
    changedOutline.findMember("part")->findMember("graphics")->findMember("pcb")->findItem(0)->set("b", Json::parse("[1,2]"));
    CHECK(!validate(changedOutline, document));
    pv::ResourceIssues rewrite;
    CHECK(!pv::rewriteResourceIdentity(exact, "", {}, rewrite));
    CHECK(exact->documentOnly());
    pv::DocumentResources local;
    CHECK(local.add(exact) && local.resolve(exact->ref())->descriptor() == exact);
    pv::ResourceRegistry registry;
    const auto ordinary = validate(Json::parse(R"({"format":"protovirtuo-bundle","version":1,"kind":"catalog","meta":{"id":"test"},"members":[],"resources":[]})"), {});
    CHECK(ordinary && !ordinary->documentOnly());
    pv::ResourceIssues initial;
    CHECK(registry.scan({{ordinary, pv::ResourceOrigin::User}}, {}, initial));
    for (const auto origin : {pv::ResourceOrigin::Builtin, pv::ResourceOrigin::User, pv::ResourceOrigin::Bundle, pv::ResourceOrigin::Document}) {
        pv::ResourceIssues denied;
        CHECK(!registry.scan({{exact, origin}}, {}, denied));
        CHECK(denied.report().issues.at(0).code == "PCB_SUBSTRATE_DOCUMENT_ONLY");
        CHECK(!registry.exact(exact->ref()) && registry.exact(ordinary->ref()) == ordinary);
    }
    for (pv::ValidatedInput batch : {pv::ValidatedInput{exact, {}}, pv::ValidatedInput{ordinary, {exact}}}) {
        const auto root = batch.root;
        const auto deps = batch.dependencies;
        pv::ResourceIssues denied;
        std::vector<pv::ImportChoice> choices;
        const auto plan = pv::planRegistryImport(registry, batch, {}, choices, denied);
        CHECK(plan.registrations.empty() && plan.selections.empty() && choices.empty());
        CHECK(denied.report().issues.at(0).code == "PCB_SUBSTRATE_DOCUMENT_ONLY");
        CHECK(batch.root == root && batch.dependencies == deps);
    }
    std::cout << "PASS registry plan/scan reject document-only root/dependency without mutation\n";
    std::cout << "PASS document-only pcb_board schema (external/storage/catalog/assembly/generic/hole rejected)\n";
}

static Json legacy() {
    return Json::parse(R"({"format":"designElectronics","version":4,"parts":[
      {"id":1,"type":"resistor","label":"R1","views":{"schematic":{"at":[2000,2000]}}},
      {"id":2,"type":"ground","label":"G1","views":{"schematic":{"at":[-1000,900]}}}],"wires":[]})");
}
static void saveChecked(const std::string& name, const std::string& text) { CHECK(writeTextFile(name, text)); }

static void checkDomain(const std::string& example) {
    std::string err;
    Document d;
    CHECK(d.deserialize(readTextFile(example), &err));
    CHECK(d.ports.size() == 1 && d.ports.front().pin.pin == 0 && d.netLabels.at(1).scope.localId == "seed_scope");
    CHECK(d.assemblyInstances.at(0).members[AssemblyInstance::Ports] == std::vector<int>({2}));
    const std::string snapshot = d.snapshot(), epoch = d.epoch(), uid = d.uid;
    auto second = d;
    second.title = "revision test";
    CHECK(d.commitEdit(second, epoch, 0, &err) && d.liveRevision() == 1);
    const auto redo = d.snapshot();
    CHECK(d.restoreSnapshot(snapshot, &err) && d.liveRevision() == 2 && d.epoch() == epoch);
    CHECK(d.restoreSnapshot(redo, &err) && d.liveRevision() == 3 && d.epoch() == epoch);
    CHECK(d.restoreSnapshot(redo, &err) && d.liveRevision() == 3);
    CHECK(!d.commitEdit(second, epoch, 0, &err) && err == "STALE_DOCUMENT");
    CHECK(!d.deserialize("{", &err) && d.epoch() == epoch && d.liveRevision() == 3);
    CHECK(d.deserialize(snapshot, &err) && d.uid == uid && d.epoch() != epoch && d.liveRevision() == 0);
    auto rejectWithoutMutation = [&](Json malformed, const std::string& pointer) {
        pv::ValidationReport rejected;
        const auto stamp = d.epoch(); const auto content = d.snapshot(); const auto rev = d.liveRevision();
        CHECK(!d.fromJson(malformed, &err, &rejected));
        CHECK(!rejected.ok() && rejected.issues.at(0).jsonPointer == pointer);
        CHECK(d.epoch() == stamp && d.liveRevision() == rev && d.snapshot() == content);
    };
    {
        const auto valid = Json::parse(snapshot);
        for (auto key : {"title", "author", "project_notes", "rules", "github"}) {
            auto malformed = valid; malformed.set(key, 123);
            rejectWithoutMutation(malformed, std::string("/") + key);
        }
        auto malformed = valid;
        malformed.set("notes", Json::parse(R"([{"id":4,"view":"schematic","at":[0,0],"text":false}])"));
        rejectWithoutMutation(malformed, "/notes/0/text");
        malformed = valid;
        malformed.set("annotations", Json::parse(R"([{"id":4,"view":"schematic","kind":42,"a":[0,0],"b":[1,1]}])"));
        rejectWithoutMutation(malformed, "/annotations/0/kind");
        malformed = valid;
        malformed.set("wires", Json::parse(R"([{"id":4,"view":"schematic","points":[[0,0],[10,0]],"from":null,"to":null,"tidy":"true"}])"));
        rejectWithoutMutation(malformed, "/wires/0/tidy");
        malformed = valid;
        malformed.set("wires", Json::parse(R"([{"id":4,"view":"breadboard","points":[[0,0],[10,0]],"from":null,"to":null,"color":"not-a-color"}])"));
        rejectWithoutMutation(malformed, "/wires/0/color");
        for (const auto* field : {"stroke", "fill"}) {
            malformed = valid;
            Json annotations = Json::parse(R"([{"id":4,"view":"schematic","kind":"rect","a":[0,0],"b":[1,1]}])");
            annotations.findItem(0)->set(field, "#00xz11");
            malformed.set("annotations", annotations);
            rejectWithoutMutation(malformed, std::string("/annotations/0/") + field);
        }
        for (const auto* image : {"", "missing-image-key"}) {
            auto broken = legacy();
            Json annotations = Json::parse(R"([{"id":4,"view":"schematic","kind":"image","a":[0,0],"b":[1,1]}])");
            if (*image) annotations.findItem(0)->set("image", image);
            broken.set("annos", annotations);
            rejectWithoutMutation(broken, "/annos/0/image");
        }
    }
    CHECK(!d.commitEdit(second, d.epoch(), d.liveRevision(), &err) && err == "STALE_DOCUMENT");
    const auto reopened = d.epoch(); d.clear(); CHECK(d.epoch() != reopened && d.uid != uid && d.liveRevision() == 0);

    Json project = Json::parse(snapshot);
    Json resource = project["resources"][size_t(0)];
    Json changed = resource["document"];
    changed.findMember("part")->findMember("properties")->set("resistance", "2k");
    pv::ResourceIssues issues;
    auto exact = pv::validateResource(changed, issues).root;
    CHECK(exact);
    Json row = pv::definitionRefJson(exact->ref()); row.set("document", changed);
    project.findMember("resources")->push(row);
    Json instance = project["parts"][size_t(0)];
    instance.set("definition", pv::definitionRefJson(exact->ref())); instance.set("id", 3);
    instance.set("properties", Json::object());
    project.findMember("parts")->push(instance);
    CHECK(d.fromJson(project, &err));
    CHECK(d.parts.at(0).definition->ref().id == d.parts.at(1).definition->ref().id);
    CHECK(d.parts.at(0).definition->ref().contentHash != d.parts.at(1).definition->ref().contentHash);
    PartDef competing = *d.parts.at(0).def;
    competing.defaults["resistance"] = "99k";
    registerCustomPart(competing);
    CHECK(d.deserialize(d.compactJson(), &err));
    for (auto& part : d.parts) part.refresh();
    CHECK(d.parts.at(0).prop("resistance") == "1k" && d.parts.at(1).prop("resistance") == "2k");
    auto missing = project;
    Json only = Json::array(); only.push(row); missing.set("resources", only);
    const auto saved = d.snapshot();
    CHECK(!d.fromJson(missing, &err) && err.find("DEFINITION_UNRESOLVED") != std::string::npos && d.snapshot() == saved);
    project.findMember("resources")->push(row);
    CHECK(!d.fromJson(project, &err) && err.find("DUPLICATE_CLOSURE_REF") != std::string::npos);
    unregisterCustomPart(competing.type);

    const auto vectorPath = std::filesystem::path(example).parent_path() / "template-normalization.json";
    const Json vector = Json::parse(readTextFile(vectorPath.string()));
    Json board = Json::parse(R"({"format":"ProtoVirtuo","version":4,"uid":"normalized-test","resources":[],"parts":[],"ports":[],"junctions":[],"assembly_instances":[]})");
    pv::DefinitionRef ref{pv::ResourceKind::Template, "demo_phase", vector["normalized_digest"].str(), "default"};
    Json templateRow = pv::definitionRefJson(ref);
    templateRow.set("document", Json::parse(vector["source_utf8"].str()));
    board.findMember("resources")->push(templateRow);
    auto placed = Json::parse(R"({"id":1,"properties":{},"placement":{"breadboard":{"at":[0,0],"rotation":90,"flip":true}}})");
    placed.set("definition", pv::definitionRefJson(ref));
    board.findMember("parts")->push(placed);
    CHECK(d.fromJson(board, &err));
    CHECK(d.parts.front().definition->ref() == ref && dist(d.parts.front().pinPos(1, BB), {0, -100}) == 0);
    CHECK(d.deserialize(d.snapshot(), &err)); // normalization must not shift it twice

    auto j = legacy();
    for (int v : {1, 2, 3}) { j.set("version", v); CHECK(d.fromJson(j, &err)); }
    j.erase("version"); CHECK(d.fromJson(j, &err));
    j.set("version", 4);
    j.set("netLabels", Json::parse(R"([{"part":1,"pin":0,"name":"obsolete"},{"part":1,"pin":0,"name":" gnd "},{"part":1,"pin":0,"name":"  "},{"part":999,"pin":0,"name":"ignored"},{"part":1,"pin":99,"name":"ignored"}])"));
    pv::ValidationReport report;
    CHECK(d.fromJson(j, &err, &report));
    CHECK(report.totalIssues == 3 && report.issues.front().jsonPointer == "/netLabels/2/name");
    CHECK(d.netLabels.size() == 1 && d.netLabels[0].name == "gnd" && d.wires.empty());
    Connectivity before, after;
    before.build(d, Connectivity::Semantics::Legacy090);
    CHECK(before.netOf(1, 0) == before.netOf(2, 0));
    CHECK(d.deserialize(d.snapshot(), &err));
    after.build(d);
    CHECK(before.samePartition(after) && after.viewGroup(SCH, 1, 0) == after.viewGroup(SCH, 2, 0));
    std::string exportText = "untouched";
    CHECK(!d.exportLegacyV3(exportText, &err) && err.find("LEGACY_BEHAVIOR_UNREPRESENTABLE") == 0 && exportText == "untouched");
    saveChecked("named-v4.dez", d.snapshot());

    // Positions line up without needing an old-reader net flatten. Include one
    // real explicit wire, testing both geometry and an actual connected conductor.
    j = legacy();
    j.set("version", 3);
    j.set("wires", Json::parse(R"([{"id":3,"view":"schematic","points":[[2000,2000],[100,2000],[-1000,900]],"from":{"part":1,"pin":"pin0"},"to":{"part":2,"pin":"gnd"}}])"));
    CHECK(d.fromJson(j, &err));
    if (!d.exportLegacyV3(exportText, &err)) throw std::runtime_error(err);
    saveChecked("accepted-v3.dez", exportText);
    saveChecked("same-native.dez", d.snapshot());
    const auto sound = d.snapshot();
    Wire pure;
    pure.id = d.newId(); pure.view = SCH; pure.pts = {{5000,5000}, {6000,5000}};
    d.wires.push_back(pure);
    CHECK(!d.exportLegacyV3(exportText, &err) && err.find("pure-wire conductor identity") != std::string::npos);
    CHECK(d.deserialize(sound, &err));
    d.parts.at(0).code = "opaque sketch";
    CHECK(!d.exportLegacyV3(exportText, &err));
    // Persisted junctions, not visual intersections or metadata ports, create
    // conductive edges. A pure wire component still has a conductor identity.
    Json native = Json::parse(snapshot);
    native.set("junctions", Json::parse(R"([{"id":6,"view":"pcb","at":[2000,0],"layers":["top","bottom"],"via":true}])"));
    native.set("wires", Json::parse(R"([
      {"id":4,"view":"pcb","layer":"top","points":[[1000,0],[2000,0]],"from":null,"to":{"kind":"junction","junction":6}},
      {"id":5,"view":"pcb","layer":"bottom","points":[[2000,0],[3000,0]],"from":{"kind":"junction","junction":6},"to":null},
      {"id":7,"view":"pcb","layer":"bottom","points":[[1000,0],[1500,0]],"from":null,"to":null}])"));
    native.findMember("ports")->push(Json::parse(R"({"id":8,"name":"OUT","binding":{"kind":"wire_end","wire":5,"end":1}})"));
    CHECK(d.fromJson(native, &err));
    after.build(d);
    CHECK(after.wireNet(4) >= 0 && after.wireNet(4) == after.wireNet(5) && after.wireNet(4) != after.wireNet(7));
    CHECK(d.deserialize(d.snapshot(), &err) && d.ports.size() == 2);
    d.removeWire(5); CHECK(d.ports.size() == 1);
    d.removePart(1); CHECK(d.ports.empty() && d.assemblyInstances.front().members[AssemblyInstance::Ports].empty());
    CHECK(d.assemblyInstances.front().scopeIds == std::vector<std::string>{"seed_scope"});

    auto scoped = legacy();
    scoped.findMember("parts")->push(Json::parse(R"({"id":3,"type":"ground","views":{"schematic":{"at":[9000,9000]}}})"));
    CHECK(d.fromJson(scoped, &err));
    d.part(2)->netScope.localId = "lhs"; d.part(3)->netScope.localId = "rhs";
    CHECK(d.deserialize(d.snapshot(), &err));
    after.build(d);
    CHECK(after.netOf(2, 0) != after.netOf(3, 0) && after.netByName("GND") == -1);
    d.netLabels = {{1, 0, "SAME", {}}, {1, 1, "same", {"lhs"}}};
    d.clearNetLabels("same");
    CHECK(d.netLabels.size() == 1 && d.netLabels.front().scope.localId == "lhs");
    const auto afterClear = d.revision;
    d.clearNetLabels("same");
    CHECK(d.revision == afterClear);
    const auto withScopes = d.snapshot();
    CHECK(!d.exportLegacyV3(exportText, &err) && d.snapshot() == withScopes);

    auto clipped = legacy();
    Json invalid = Json::object(), array = Json::array();
    invalid.set("part", 1); invalid.set("pin", 0); invalid.set("name", std::string(47, 'x') + "é");
    array.push(invalid); clipped.set("netLabels", array);
    CHECK(!d.fromJson(clipped, &err) && err.find("NET_LABEL_UNREPRESENTABLE") == 0 && d.snapshot() == withScopes);

    auto emptySymbols = legacy();
    emptySymbols.findMember("parts")->findItem(1)->set("props", Json::parse(R"({"net":""})"));
    emptySymbols.findMember("parts")->push(Json::parse(R"({"id":3,"type":"ground","props":{"net":""},"views":{"schematic":{"at":[5000,5000]}}})"));
    CHECK(d.fromJson(emptySymbols, &err));
    before.build(d, Connectivity::Semantics::Legacy090);
    CHECK(d.deserialize(d.snapshot(), &err));
    after.build(d);
    CHECK(before.samePartition(after) && after.netOf(2, 0) == after.netOf(3, 0));
    CHECK(after.viewGroup(SCH, 2, 0) == after.viewGroup(SCH, 3, 0));

    // A legacy visual T in the middle of a segment is not an attachment.
    auto visualT = legacy();
    visualT.set("wires", Json::parse(R"([
      {"id":3,"view":"schematic","points":[[7000,7000],[9000,7000]]},
      {"id":4,"view":"schematic","points":[[8000,7000],[8000,8000]]}])"));
    CHECK(d.fromJson(visualT, &err));
    CHECK(d.deserialize(d.snapshot(), &err));
    after.build(d);
    CHECK(after.wireNet(3) != after.wireNet(4) && d.junctions.empty());
    const auto tSnapshot = d.snapshot();
    visualT.set("wires", Json::parse(R"([
      {"id":3,"view":"pcb","layer":"top","points":[[7000,7000],[9000,7000]]},
      {"id":4,"view":"pcb","layer":"bottom","points":[[9001,7000],[8000,8000]]}])"));
    CHECK(!d.fromJson(visualT, &err) && err.find("LEGACY_CONNECTIVITY_UNREPRESENTABLE") == 0);
    CHECK(d.snapshot() == tSnapshot);

    Document pictures;
    ImageBlob img{"image/svg+xml", R"(<svg xmlns="http://www.w3.org/2000/svg" width="4" height="4"><rect width="4" height="4"/></svg>)", 4, 4, true};
    Anno anno;
    anno.id = pictures.newId(); anno.kind = AnnoKind::Image;
    anno.a = {0.01234f, -0.002f}; anno.b = {1200.004f, 900.006f}; anno.textSize = 108.001f;
    anno.image = pictures.addImage(img); pictures.annos.push_back(anno);
    auto pictureSnapshot = pictures.snapshot();
    Document independent;
    CHECK(independent.deserialize(pictures.compactJson(), &err));
    CHECK(independent.image(anno.image) && independent.image(anno.image)->bytes == img.bytes);
    CHECK(dist(independent.annos[0].a, anno.a) == 0 && dist(independent.annos[0].b, anno.b) == 0);
    CHECK(independent.annos[0].textSize == anno.textSize);
    auto removed = pictures;
    removed.removeAnno(anno.id); removed.pruneImages();
    CHECK(pictures.commitEdit(removed, pictures.epoch(), 0, &err) && !pictures.image(anno.image));
    CHECK(pictures.restoreSnapshot(pictureSnapshot, &err) && pictures.image(anno.image));
    CHECK(pictures.liveRevision() == 2);

    std::cout << "PASS closure, membership, undo/redo, v1-v4, gnd partition and v3 refusal gates\n";
}

static void checkSubstrateFixture(const std::string& path) {
    std::string error;
    const auto source = readTextFile(path);
    Document full;
    const auto before = full.snapshot();
    CHECK(!full.deserialize(source, &error));
    CHECK(error == "AMBIGUOUS_LEGACY_OVERRIDE at /parts/2" && full.snapshot() == before);
    std::cout << "BLOCKED full historical v1 document: " << error << " (resistor artwork)\n";
    Json project;
    StrictJsonError strict;
    CHECK(Json::parseStrict(source, project, strict));
    Json parts = Json::array(), library = Json::array();
    for (const auto& part : project["parts"].items()) if (part["type"].str() == "pcb_board") parts.push(part);
    for (const auto& part : project["library"].items()) if (part["type"].str() == "pcb_board") library.push(part);
    CHECK(parts.size() == 1 && library.size() == 1);
    CHECK(parts[size_t{0}]["props"]["width"].str() == "45" && library[size_t{0}]["properties"]["width"].str() == "80");
    project.set("parts", parts); project.set("library", library); project.set("wires", Json::array());
    Document live;
    if (!live.fromJson(project, &error)) throw std::runtime_error(error);
    CHECK(live.part(5)->def->pins.empty() && live.part(5)->prop("height") == "35");
    const auto exact = live.part(5)->definition->ref();
    CHECK(exact.id == "pcb_board" && exact.kind == pv::ResourceKind::Component);
    const auto saved = live.serialize();
    saveChecked("substrate-native.dez", saved);
    const auto content = live.snapshot(), epoch = live.epoch();
    auto invalid = project;
    invalid.findMember("library")->findItem(0)->findMember("graphics")->findMember("pcb")->findItem(0)->set("b", Json::parse("[100,100]"));
    CHECK(!live.fromJson(invalid, &error) && error.find("AMBIGUOUS_LEGACY_PCB_SUBSTRATE") == 0);
    invalid = project;
    invalid.findMember("parts")->findItem(0)->findMember("props")->set("layers", "invalid");
    CHECK(!live.fromJson(invalid, &error) && error.find("PCB_SUBSTRATE_LAYER") == 0);
    CHECK(live.epoch() == epoch && live.liveRevision() == 0 && live.snapshot() == content);
    CHECK(readTextFile(path) == source);

    Document noFallback;
    auto missing = Json::parse(saved); missing.set("resources", Json::array());
    CHECK(!noFallback.fromJson(missing, &error) && error.find("DEFINITION_UNRESOLVED") == 0);
    PartDef competing = *live.part(5)->def;
    competing.defaults["width"] = "95";
    competing.gfx[PCB].front().b.x = 4000;
    registerCustomPart(competing);
    CHECK(noFallback.deserialize(saved, &error));
    CHECK(noFallback.part(5)->definition->ref() == exact && noFallback.part(5)->prop("width") == "45");
    CHECK(noFallback.snapshot() == content);
    unregisterCustomPart("pcb_board");

    Document fresh;
    const int id = fresh.addPart("pcb_board", {{"width", "45"}, {"height", "35"}, {"layers", "one layer (single-sided)"}}, {0, 0}).id;
    CHECK(fresh.deserialize(fresh.snapshot(), &error));
    CHECK(fresh.part(id)->def->pins.empty() && fresh.part(id)->prop("layers") == "one layer (single-sided)");
    auto checkEncodeReject = [&](const Document& invalid, const std::string& expected) {
        try { (void)invalid.serialize(); }
        catch (const std::runtime_error& e) { CHECK(std::string(e.what()).find(expected) == 0); return; }
        CHECK(false);
    };
    Document invalidBoard = fresh;
    invalidBoard.part(id)->code = "unrepresentable";
    checkEncodeReject(invalidBoard, "PCB_SUBSTRATE_NO_ELECTRICAL");
    CHECK(!fresh.commitEdit(invalidBoard, fresh.epoch(), fresh.liveRevision(), &error));
    CHECK(fresh.part(id)->code.empty() && fresh.liveRevision() == 0);
    invalidBoard = fresh;
    invalidBoard.part(id)->props["unknown"] = "bad";
    checkEncodeReject(invalidBoard, "PCB_SUBSTRATE_PROPERTIES");
    invalidBoard = fresh;
    invalidBoard.part(id)->place[PCB].pos.x = 1e8f;
    checkEncodeReject(invalidBoard, "PLACEMENT_INVALID");
    invalidBoard = fresh;
    invalidBoard.part(id)->netScope.localId = "not-a-symbol";
    checkEncodeReject(invalidBoard, "NET_SCOPE_INVALID");
    CHECK(fresh.deserialize(fresh.serialize(), &error));
    std::cout << "PASS bound substrate encoding rejects code, properties, placement and scope\n";

    const int real = fresh.addPart("resistor", {}, {10, 10}).id;
    Wire wire;
    wire.id = fresh.newId(); wire.view = PCB;
    wire.pts = {fresh.part(real)->pinPos(1, PCB), {7000, 7000}};
    wire.ends[0] = {real, 1}; wire.ends[1] = {id, 0}; // malformed live link must not alias resistor pin 0
    fresh.wires.push_back(wire);
    Connectivity graph; graph.build(fresh);
    CHECK(graph.netOf(id, 0) == -1 && graph.viewGroup(PCB, id, 0) == -1 && !graph.pinConnectedInView(PCB, id, 0));
    CHECK(graph.netOf(real, -1) == -1 && graph.netOf(real, 2) == -1);
    CHECK(graph.netOf(real, 0) >= 0 && graph.netOf(real, 1) == graph.wireNet(wire.id));
    CHECK(graph.netOf(real, 0) != graph.wireNet(wire.id));
    std::cout << "PASS zero-pin substrate and invalid pin indices do not alias real pin/wire nodes\n";
    emitSubstrate(live);
    std::cout << "PASS actual v1 substrate extracted and migrated with frozen exact ref " << exact.contentHash << '\n';
}

static void checkHistoricalHalfPlus(const std::string& path) {
    const auto source = readTextFile(path);
    Json candidate;
    StrictJsonError strict;
    CHECK(Json::parseStrict(source, candidate, strict));
    Json parts = Json::array(), library = Json::array();
    for (const auto& part : candidate["parts"].items()) if (part["type"].str() == "breadboard") parts.push(part);
    for (const auto& part : candidate["library"].items()) if (part["type"].str() == "breadboard") library.push(part);
    CHECK(parts.size() == 1 && library.size() == 1);
    candidate.set("parts", parts); candidate.set("library", library); candidate.set("wires", Json::array());
    Document installed;
    std::string error;
    if (!installed.fromJson(candidate, &error)) throw std::runtime_error(error);
    CHECK(installed.parts.size() == 1 && installed.parts.front().id == 1);
    CHECK(installed.parts.front().def->pins.size() == 396 && installed.parts.front().def->buses.size() == 64);
    CHECK(installed.parts.front().def->gfx[BB].size() == 440);
    const auto ref = installed.parts.front().definition->ref();
    const auto state = installed.snapshot(), epoch = installed.epoch();
    auto modern = candidate;
    Json modernRows = Json::array(); modernRows.push(partDefToJson(*getPartDef("breadboard", {{"size", "half+"}})));
    modern.set("library", modernRows);
    Document control;
    CHECK(control.fromJson(modern, &error) && control.parts.front().definition->ref() == ref);
    CHECK(control.deserialize(state, &error) && control.parts.front().definition->ref() == ref);
    CHECK(control.parts.front().def->propDefs.front().options.back() == "HUST EIC Lesson");
    saveChecked("half-historical.dez", candidate.dump());
    saveChecked("half-native.dez", state);

    auto corrupt = [&](auto mutate) {
        auto changed = candidate;
        mutate(*changed.findMember("library")->findItem(0));
        CHECK(!installed.fromJson(changed, &error) && error == "AMBIGUOUS_LEGACY_OVERRIDE at /parts/0");
        CHECK(installed.epoch() == epoch && installed.liveRevision() == 0 && installed.snapshot() == state);
    };
    corrupt([](Json& row) { row.findMember("pins")->findItem(0)->set("breadboard", Json::parse("[0,310]")); });
    corrupt([](Json& row) { row.findMember("graphics")->findMember("breadboard")->findItem(0)->set("a", Json::parse("[-200,-149]")); });
    corrupt([](Json& row) {
        auto* buses = row.findMember("buses");
        std::swap(*buses->findItem(0)->findItem(0), *buses->findItem(1)->findItem(0));
    });
    corrupt([](Json& row) { row.set("description", "different metadata"); });
    auto later = candidate; later.set("version", 3);
    CHECK(!installed.fromJson(later, &error) && error == "AMBIGUOUS_LEGACY_OVERRIDE at /parts/0");
    auto mini = candidate;
    mini.findMember("parts")->findItem(0)->findMember("props")->set("size", "mini");
    auto miniRow = partDefToJson(*getPartDef("breadboard", {{"size", "mini"}}));
    miniRow.findMember("propertyDefs")->findItem(0)->set("options", Json::parse(R"(["half+","full+","mini"])"));
    *mini.findMember("library")->findItem(0) = std::move(miniRow);
    CHECK(!installed.fromJson(mini, &error) && error == "AMBIGUOUS_LEGACY_OVERRIDE at /parts/0");
    CHECK(readTextFile(path) == source);
    std::cout << "PASS v1 Half+ historical option omission only: same exact ref; pin, geometry, bus and other metadata deltas rejected\n";
}

static void checkBoards() {
    Json j = Json::parse(R"({"format":"designElectronics","version":3,"parts":[],"wires":[]})");
    const char* sizes[] = {"half+", "full+", "mini", "HUST EIC Lesson"};
    {
        Document live;
        std::string err;
        auto edited = live;
        auto& unresolved = edited.addPart("breadboard", {{"size", "mini"}}, {0, 0});
        const auto miniPins = unresolved.def->pins.size();
        unresolved.props["size"] = "full+";
        const auto stamp = live.epoch();
        CHECK(!live.commitEdit(edited, stamp, live.liveRevision(), &err));
        CHECK(err.find("CLASSIC_DEFINITION_INPUT_MISMATCH") == 0);
        CHECK(live.parts.empty() && live.epoch() == stamp && live.liveRevision() == 0);
        unresolved.refresh();
        CHECK(unresolved.def->pins.size() != miniPins);
        CHECK(live.commitEdit(edited, stamp, live.liveRevision(), &err));
        CHECK(live.parts.front().prop("size") == "full+" && live.parts.front().def->pins.size() == 834);
    }
    {
        // The former delimiter-concatenated cache key aliased the two maps.
        const std::string sep(1, '\x1f');
        const Props mini{{"a", "x" + sep + "size=full+" + sep + "z=y"}, {"size", "mini"}};
        const Props full{{"a", "x"}, {"size", "full+"}, {"z", "y" + sep + "size=mini"}};
        Document live;
        std::string err;
        auto edited = live;
        auto& unresolved = edited.addPart("breadboard", mini, {0, 0});
        CHECK(unresolved.def->pins.size() == 170);
        CHECK(getPartDef("breadboard", full)->pins.size() == 834);
        unresolved.props = full;
        CHECK(!live.commitEdit(edited, live.epoch(), 0, &err));
        CHECK(err.find("CLASSIC_DEFINITION_INPUT_MISMATCH") == 0 && live.parts.empty());
        unresolved.refresh();
        CHECK(live.commitEdit(edited, live.epoch(), 0, &err) && live.parts.front().def->pins.size() == 834);
    }
    int id = 0;
    for (auto size : sizes) {
        Json o = Json::object(), props = Json::object(), views = Json::object(), bb = Json::object(), at = Json::array();
        o.set("type", "breadboard"); o.set("id", ++id); props.set("size", size);
        at.push(id * 20000); at.push(id * -3000);
        bb.set("at", at); bb.set("rot", (id - 1) * 90); bb.set("flip", id % 2 == 1);
        views.set("breadboard", bb); o.set("views", views); o.set("props", props);
        j.findMember("parts")->push(o);
    }
    // Emulate old same-type deduplication: only a single board made it into library.
    Json embedded = Json::array(); embedded.push(partDefToJson(*getPartDef("breadboard", {{"size", "mini"}})));
    j.set("library", embedded);
    Document d; std::string err;
    if (!d.fromJson(j, &err)) throw std::runtime_error(err);
    CHECK(d.deserialize(d.snapshot(), &err));
    saveChecked("boards-v3.dez", j.dump()); saveChecked("boards-v4.dez", d.snapshot());
    const auto before = d.snapshot();
    auto wrong = d;
    wrong.part(3)->props["size"] = "full+";
    CHECK(!d.commitEdit(wrong, d.epoch(), 0, &err) && err.find("GEOMETRY_OVERRIDE_REQUIRES_NEW_DEFINITION") == 0);
    CHECK(d.snapshot() == before && d.liveRevision() == 0 && d.part(3)->prop("size") == "mini");
    auto wrongFile = Json::parse(before);
    wrongFile.findMember("parts")->findItem(2)->findMember("properties")->set("size", "full+");
    CHECK(!d.fromJson(wrongFile, &err) && err.find("/parts/2/properties/size") != std::string::npos && d.snapshot() == before);
    int i = 0;
    for (const auto& p : d.parts) {
        auto original = getPartDef("breadboard", {{"size", sizes[i]}});
        Xform pose; pose.rot = i; pose.flip = (i + 1) % 2 == 1; pose.pos = {float((i + 1) * 20000), float((i + 1) * -3000)};
        CHECK(p.id == i + 1 && p.def->pins.size() == original->pins.size() && p.def->buses == original->buses);
        for (size_t k = 0; k < original->pins.size(); ++k) {
            CHECK(p.def->pins[k].id == original->pins[k].id);
            CHECK(dist(p.pinPos(int(k), BB), pose.apply(original->pins[k].pos[BB])) <= .01f);
        }
        CHECK(p.def->gfx[BB].size() == original->gfx[BB].size());
        for (size_t k = 0; k < original->gfx[BB].size(); ++k) {
            const auto& g = p.def->gfx[BB][k]; const auto& old = original->gfx[BB][k];
            CHECK(g.kind == old.kind && g.r == old.r && g.w == old.w);
            if (g.kind != Prim::POLY) CHECK(dist(p.place[BB].apply(g.a), pose.apply(old.a)) <= .01f);
            if (g.kind == Prim::RECT || g.kind == Prim::LINE) CHECK(dist(p.place[BB].apply(g.b), pose.apply(old.b)) <= .01f);
        }
        std::cout << sizes[i++] << ": " << p.def->pins.size() << " IDs/world positions, " << p.def->buses.size() << " buses\n";
    }
}
#endif

int main(int argc, char** argv) try {
    if (argc != 3) return 64;
#ifndef PV_OLD_READER
    if (std::string(argv[1]) == "half-plus-fixture") { checkHistoricalHalfPlus(argv[2]); return 0; }
    if (std::string(argv[1]) == "substrate-fixture") { checkSubstrateFixture(argv[2]); return 0; }
    if (std::string(argv[1]) == "substrate-schema") { checkSubstrateSchema(); return 0; }
    if (std::string(argv[1]) == "test") { checkDomain(argv[2]); checkBoards(); return 0; }
#endif
    const std::string command = argv[1];
    if (command != "read" && command != "world-boards" && command != "substrate-evidence") return 64;
    Document document; std::string error;
    if (!document.deserialize(readTextFile(argv[2]), &error)) { std::cerr << error << '\n'; return 2; }
    if (command == "world-boards") emitWorldBoards(document);
    else if (command == "substrate-evidence") emitSubstrate(document);
    else emitPartition(document);
    return 0;
} catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
