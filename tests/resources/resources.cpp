#include "resources/resource_service.h"

#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace pv;
#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::string(#expr) + " at line " + std::to_string(__LINE__)); } while (false)

static Json parse(const std::string& s) { Json j; StrictJsonError e; CHECK(Json::parseStrict(s,j,e)); return j; }
static std::string read(const std::filesystem::path& path) {
    std::ifstream in(path,std::ios::binary);
    CHECK(in.good());
    return {std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>()};
}
static std::string canonical(const Json& j) { std::string s; CHECK(j.canonicalize(s)); return s; }
static bool has(const ValidationReport& report, const char* code, const char* pointer = nullptr) {
    for (const auto& i : report.issues) if (i.code == code && (!pointer || i.jsonPointer == pointer)) return true;
    return false;
}
static ValidatedInput valid(const Json& j, ResourceValidationOptions options = {}) {
    ResourceIssues issues;
    auto result = validateResource(j,issues,options);
    if (!issues.report().ok()) for (auto& i : issues.report().issues) std::cerr << i.code << " " << i.jsonPointer << '\n';
    CHECK(issues.report().ok() && result.root);
    return result;
}

static void strictJson() {
    struct Bad { std::string text, code, pointer; };
    for (const auto& bad : std::vector<Bad>{
        {"{\"a/b~\":{\"x\":0,\"\\u0078\":1}}","JSON_DUPLICATE_KEY","/a~1b~0/x"},
        {"{\"😀\":0,\"\\uD83D\\uDE00\":1}","JSON_DUPLICATE_KEY","/😀"},
        {"[0,01]","JSON_NUMBER","/1"}, {"-01","JSON_NUMBER",""},
        {"1.","JSON_NUMBER",""}, {"1e+","JSON_NUMBER",""},
        {"1e309","JSON_NUMBER_RANGE",""}, {"1 true","JSON_TRAILING_DATA",""},
        {"{\"a\":\"\\uD800\"}","JSON_SURROGATE","/a"}, {"\"\\udc00\"","JSON_SURROGATE",""},
        {"\"\\ud800\\u0000\"","JSON_SURROGATE",""}, {"\"\\u11tt\"","JSON_ESCAPE",""},
        {"\"\\v\"","JSON_ESCAPE",""}, {"\"\n\"","JSON_CONTROL",""},
        {"\"\xc0\x80\"","JSON_UTF8",""}, {"\"\xed\xa0\x80\"","JSON_UTF8",""},
        {"\"\xf4\x90\x80\x80\"","JSON_UTF8",""}, {"\"\xf0\x9f\"","JSON_UTF8",""},
        {"[1,]","JSON_SYNTAX","/1"}, {"{\"a\":1,}","JSON_SYNTAX",""},
        {"+1","JSON_SYNTAX",""}, {"nan","JSON_SYNTAX",""}, {"Infinity","JSON_SYNTAX",""},
        {std::string("0\0",2),"JSON_TRAILING_DATA",""}, {"\xef\xbb\xbf{}","JSON_SYNTAX",""}}) {
        Json j(123); StrictJsonError e;
        CHECK(!Json::parseStrict(bad.text,j,e));
        CHECK(e.code == bad.code && e.pointer == bad.pointer && j.num() == 123);
    }
    const auto nest = [](size_t n) { return std::string(n,'[')+"0"+std::string(n,']'); };
    CHECK(parse(nest(64)).isArray());
    Json j; StrictJsonError e;
    CHECK(!Json::parseStrict(nest(65),j,e) && e.code == "JSON_DEPTH");
    CHECK(!Json::parseStrict("[1] ",j,e,3) && e.code == "RESOURCE_BYTES_LIMIT");
    CHECK(Json::parseStrict("[1]",j,e,3));
    for (auto text : {"9007199254740991", "-9007199254740991.000e00", "1.20e1", "0.000e9999999999999"}) CHECK(parse(text).exactSafeInteger());
    for (auto text : {"9007199254740992", "9007199254740990.99", "2.999999999999999999", "1e-9999", "0.1", "true"}) CHECK(!parse(text).exactSafeInteger());
    CHECK(parse("-1e-999").num() == 0);
    CHECK(canonical(parse("{\"x\\u0000z\":\"\\u0000\",\"x\":9}")) == "{\"x\":9,\"x\\u0000z\":\"\\u0000\"}");
    std::string err, unused;
    CHECK(!Json(std::numeric_limits<double>::infinity()).canonicalize(unused));
    CHECK(Json::parse("{\"x\":1,\"x\":2}trailing",&err)["x"].num() == 1 && err.empty());
    CHECK(!Json::parse("{\"x\":1,\"x\":2}").canonicalize(unused));
    CHECK(!Json("\xed\xa0\x80").canonicalize(unused));
}

static void vectors(const std::filesystem::path& fixtures) {
    CHECK(sha256("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(sha256("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    CHECK(sha256(std::string(1000000,'a')) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    const auto hv = parse(read(fixtures/"hash-vector.json"));
    auto proj = hv["descriptor"];
    for (auto k : {"local_path","cache","installed_at","content_hash"}) proj.erase(k);
    CHECK(canonical(proj) == hv["canonical_utf8"].str());
    CHECK(sha256(canonical(proj)) == hv["sha256"].str());
    CHECK(canonical(parse("{\"\\ue000\":0,\"😀\":1,\"\\u0080\":2,\"z\":3}")) == "{\"z\":3,\"\xc2\x80\":2,\"😀\":1,\"\xee\x80\x80\":0}");
    CHECK(canonical(parse("[-0,0.000001,0.0000001,1e20,1e21,1e23,5e-324,1.7976931348623157e308,333333333.33333329,2e-3]")) ==
        "[0,0.000001,1e-7,100000000000000000000,1e+21,1e+23,5e-324,1.7976931348623157e+308,333333333.3333333,0.002]");
    // RFC 8785 Appendix B values for rounding, exponent transitions and ties.
    for (const auto& value : std::vector<std::pair<uint64_t,const char*>>{
        {0x44b52d02c7e14af5ULL,"9.999999999999997e+22"}, {0x44b52d02c7e14af6ULL,"1e+23"},
        {0x44b52d02c7e14af7ULL,"1.0000000000000001e+23"}, {0x444b1ae4d6e2ef4eULL,"999999999999999700000"},
        {0x444b1ae4d6e2ef4fULL,"999999999999999900000"}, {0x444b1ae4d6e2ef50ULL,"1e+21"},
        {0x3eb0c6f7a0b5ed8cULL,"9.999999999999997e-7"}, {0x3eb0c6f7a0b5ed8dULL,"0.000001"},
        {0x43143ff3c1cb0959ULL,"1424953923781206.2"}, {0x4430000000000000ULL,"295147905179352830000"}}) {
        double d;
        static_assert(sizeof d == sizeof value.first, "binary64 required");
        std::memcpy(&d,&value.first,sizeof d);
        CHECK(canonical(Json(d)) == value.second);
    }
    const auto receipt = parse(read(fixtures/"operation-receipt.json"));
    CHECK(canonical(receipt["digest_preimage"]) == receipt["canonical_utf8"].str());
    CHECK(sha256(receipt["canonical_utf8"].str()) == receipt["receipt"]["request_digest"].str());
    const auto vector = parse(read(fixtures/"template-normalization.json"));
    const auto bytes = vector["source_utf8"].str();
    CHECK(sha256(bytes) == vector["input_digest"].str());
    CHECK(sha256(canonical(vector["normalized"])) == vector["normalized_digest"].str());
    ResourceIssues issues;
    CHECK(!validateResource(parse(bytes),issues).root && has(issues.report(),"TEMPLATE_NORMALIZER_UNAVAILABLE"));
    ResourceValidationOptions opts;
    size_t calls = 0;
    // Boundary test only: inject the frozen T07 output, not another geometry
    // implementation. The T07 production callback needs its own vector test.
    opts.normalizeTemplate = [&](Json& d, ResourceIssues&, const std::string& p) {
        CHECK(p.empty()); ++calls;
        CHECK(d["variant"]["id"].str() == "default" && d["local_path"].str() == "input-only");
        d = vector["normalized"];
        return true;
    };
    ResourceService service(opts);
    const auto plan = service.preview(InlineResource{bytes},{"test",8},{});
    CHECK(plan.validation.ok() && calls == 1);
    CHECK(plan.inputDigest == vector["input_digest"].str() && plan.normalizedDigest == vector["normalized_digest"].str());
    const auto held = service.pin(plan.id,issues);
    ResourceIssues commit;
    CHECK(held && recheckPreparedBatch(*held,{"test",8},commit) && calls == 1);
}

static void validation(const Json& comp) {
    auto j = comp;
    auto error = [&](const char* code,const char* pointer) {
        ResourceIssues issues;
        CHECK(!validateResource(j,issues).root && has(issues.report(),code,pointer));
    };
    j.set("version",parse("3.00000000000000001")); error("UNSUPPORTED_VERSION","/version");
    j.set("version",9007199254740992.0); error("UNSUPPORTED_VERSION","/version");
    j.set("version","3"); error("UNSUPPORTED_VERSION","/version");
    j = comp;
    auto* part = j.findMember("part");
    auto* pin = part->findMember("pins")->findItem(0);
    pin->erase("breadboard"); error("COORDINATE","/part/pins/0/breadboard");
    pin->set("breadboard",parse("[false,0]")); error("COORDINATE","/part/pins/0/breadboard");
    pin->set("breadboard",parse("[10000001,0]")); error("COORDINATE","/part/pins/0/breadboard");
    pin->set("breadboard",parse("[9000000.25,0]")); error("COORDINATE_PRECISION","/part/pins/0/breadboard/0");
    pin->set("breadboard",parse("[123,17]"));
    pin->set("square",1); error("FIELD_TYPE","/part/pins/0/square"); pin->erase("square");
    part->set("buses",parse("[[\"1\",\"bogus\"]]")); error("BUS_PIN_UNKNOWN","/part/buses/0/1");
    part->set("buses",parse("[[\"1\",2]]")); error("BUS_PIN_UNKNOWN","/part/buses/0/1");
    part->set("buses",parse("[[\"1\",\"1\"]]")); error("BUS_PIN_OVERLAP","/part/buses/0/1");
    part->set("buses",parse("[[\"1\",\"2\"],[\"1\",\"2\"]]")); error("BUS_PIN_OVERLAP","/part/buses/1/0");
    part->set("buses",parse("[[\"1\"]]")); error("BUS_SIZE","/part/buses/0");
    part->set("buses",parse("[[\"1\",\"2\"]]"));
    CHECK(valid(j).root); // arbitrary PCB/component coordinates, no template lattice imposed
    auto reversed = j;
    auto pins = Json::array();
    pins.push(j["part"]["pins"][1]); pins.push(j["part"]["pins"][size_t{0}]);
    reversed.findMember("part")->set("pins",pins);
    CHECK(valid(reversed).root->ref().contentHash != valid(j).root->ref().contentHash);
    j = comp;
    auto* prim = j.findMember("part")->findMember("graphics")->findMember("breadboard")->findItem(0);
    prim->set("k","script"); error("PRIMITIVE_KIND","/part/graphics/breadboard/0/k");
    j = comp;
    {
        auto* mesh = j.findMember("part")->findMember("graphics")->findMember("breadboard")->findItem(0);
        mesh->set("k","mesh");
        mesh->set("pts",parse("[[0,0],[100,0],[0,100]]"));
        mesh->set("fill","#c81e1e");
        CHECK(valid(j).root);  // a whole-triangle mesh is accepted
    }
    j = comp;
    {
        auto* mesh = j.findMember("part")->findMember("graphics")->findMember("breadboard")->findItem(0);
        mesh->set("k","mesh");
        mesh->set("pts",parse("[[0,0],[100,0],[0,100],[10,10]]"));
        error("PRIMITIVE_POINTS","/part/graphics/breadboard/0/pts");
    }
    j = comp;
    j.findMember("meta")->set("id","legacy-74hc00"); error("LEGACY_ALIAS_RESERVED","/meta/id");
    j = comp; j.findMember("variant")->set("id","other-v1");
    CHECK(valid(j).root->ref().variant == "other-v1");
    j = comp; j.findMember("variant")->erase("id");
    CHECK(valid(j).root->ref() == valid(comp).root->ref());
    j = comp; j.erase("variant");
    CHECK(valid(j).root->ref().variant == "default");
    CHECK(valid(j).root->projection()["variant"]["id"].str() == "default");
    j = comp; j.set("local_path","ignored"); j.set("cache",true); j.set("content_hash","garbage"); j.set("installed_at","ignored");
    CHECK(valid(j).root->ref() == valid(comp).root->ref());
    j.findMember("meta")->set("cache",true);
    CHECK(valid(j).root->ref().contentHash != valid(comp).root->ref().contentHash);
    ResourceIssues pages(1,2);
    for (size_t i=0;i<6;++i) pages.add("X",pointerChild("",i));
    CHECK(pages.report().issues.size() == 2 && pages.report().issues[size_t{0}].jsonPointer == "/1" && pages.report().totalIssues == 6 && pages.report().nextCursor == "3");
}

// A derived component (borrowed breadboard look): document-only, same behaviour and
// schematic/PCB as its base, free to change breadboard graphics and pin positions.
static void derived(const Json& comp) {
    const auto base = valid(comp).root;
    auto make = [&]() {
        Json j = comp;
        j.findMember("meta")->set("id","fz_derived_demo");
        auto* variant = j.findMember("variant");
        variant->set("kind","derived");
        Json baseRef = definitionRefJson(base->ref());
        variant->set("base", baseRef);
        Json skin = Json::object();
        skin.set("id","fz-0001");
        skin.set("title","Demo artwork");
        skin.set("author","Someone");
        skin.set("source","demo.fzpz");
        skin.set("license","CC BY-SA 4.0");
        variant->set("skin", skin);
        // breadboard geometry is the only thing a skin may change
        auto* part = j.findMember("part");
        auto* bb = part->findMember("graphics")->findMember("breadboard");
        Json mesh = Json::object();
        mesh.set("k","mesh");
        mesh.set("pts", parse("[[0,0],[100,0],[0,100]]"));
        mesh.set("fill","#c81e1e");
        Json arr = Json::array();
        arr.push(mesh);
        *bb = arr;  // the skin replaces the breadboard drawing
        auto* pins = part->findMember("pins");
        auto* first = pins->findItem(size_t{0});
        first->set("breadboard", parse("[200,0]"));
        return j;
    };
    ResourceValidationOptions opts;
    opts.allowDocumentDerivedComponent = true;
    const auto accepted = valid(make(), opts).root;
    CHECK(accepted && accepted->derived() && accepted->documentOnly());
    {
        ResourceIssues issues;
        CHECK(!validateResource(make(), issues).root);
        CHECK(has(issues.report(), "DERIVED_COMPONENT_DOCUMENT_ONLY", "/variant/kind"));
    }
    {
        auto j = make();
        j.findMember("variant")->erase("base");
        ResourceIssues issues;
        CHECK(!validateResource(j, issues, opts).root);
        CHECK(has(issues.report(), "DERIVED_BASE_REQUIRED", "/variant/base"));
    }
    {
        auto j = make();
        j.findMember("variant")->erase("skin");
        ResourceIssues issues;
        CHECK(!validateResource(j, issues, opts).root);
        CHECK(has(issues.report(), "DERIVED_SKIN_REQUIRED", "/variant/skin"));
    }
    // The base must be in the same closure and differ only in breadboard geometry.
    auto derivedDescriptor = comp;
    {
        auto* part = derivedDescriptor.findMember("part");
        Json arr = Json::array();
        Json mesh = Json::object();
        mesh.set("k","mesh");
        mesh.set("pts", parse("[[0,0],[100,0],[0,100]]"));
        mesh.set("fill","#c81e1e");
        arr.push(mesh);
        part->findMember("graphics")->set("breadboard", arr);
        part->findMember("pins")->findItem(size_t{0})->set("breadboard", parse("[200,0]"));
    }
    std::string code, pointer;
    CHECK(checkDerivedClosure(derivedDescriptor, comp, &code, &pointer));
    {
        auto j = derivedDescriptor;
        j.findMember("part")->findMember("pins")->findItem(size_t{0})->set("pcb", parse("[1,1]"));
        CHECK(!checkDerivedClosure(j, comp, &code, &pointer) && code == "DERIVED_PIN_MISMATCH" &&
              pointer == "/part/pins/0/pcb");
    }
    {
        auto j = derivedDescriptor;
        j.findMember("part")->set("type","other");
        CHECK(!checkDerivedClosure(j, comp, &code, &pointer) && code == "DERIVED_TYPE_MISMATCH" &&
              pointer == "/part/type");
    }
    {
        auto j = derivedDescriptor;
        j.findMember("part")->set("sim","different");
        CHECK(!checkDerivedClosure(j, comp, &code, &pointer) && code == "DERIVED_BEHAVIOR_MISMATCH" &&
              pointer == "/part/sim");
    }
    {
        auto j = derivedDescriptor;
        j.set("electrical", parse("{\"model\":\"other\"}"));
        CHECK(!checkDerivedClosure(j, comp, &code, &pointer) && code == "DERIVED_BEHAVIOR_MISMATCH" &&
              pointer == "/electrical");
    }
    {
        auto j = derivedDescriptor;
        Json arr = Json::array();
        Json line = Json::object();
        line.set("k","line"); line.set("a", parse("[0,0]")); line.set("b", parse("[10,0]"));
        arr.push(line);
        j.findMember("part")->findMember("graphics")->set("schematic", arr);  // must stay the base's
        CHECK(!checkDerivedClosure(j, comp, &code, &pointer) && code == "DERIVED_GRAPHICS_MISMATCH" &&
              pointer == "/part/graphics/schematic");
    }
}

static void compatibility(const Json& comp) {
    ResourceValidationOptions opts; opts.allowLegacyComponent = true;
    auto legacy = comp["part"];
    legacy.set("type","74hc00");
    auto snapshot = valid(legacy,opts).root;
    CHECK(snapshot->ref().id == "legacy-74hc00" && snapshot->projection()["compatibility"]["legacy_type"].str() == "74hc00");
    CHECK(snapshot->projection()["part"]["type"].str() == "74hc00");
    auto custom = legacy; custom.set("type","123-custom");
    CHECK(valid(custom,opts).root->ref().id == "legacy-" + sha256("123-custom"));
    const auto wrapper = parse(R"({"format":"designElectronics-part","version":2,"block":"synthetic","meta":{"replaces":true}})");
    opts.resolveLegacyBlock = [&](const Json&,Json& resolved,std::string&) { resolved = legacy; return true; };
    CHECK(valid(wrapper,opts).root->requestsLegacyOverrideReview());
    ResourceIssues failure;
    auto bad = wrapper;
    bad.set("part",Json::object());
    CHECK(!validateResource(bad,failure,opts).root && has(failure.report(),"PART_TYPE","/part/type"));
    auto expect = [&](Json x,const char* code) { ResourceIssues i; CHECK(!validateResource(x,i,opts).root && has(i.report(),code)); };
    expect(parse(R"({"meta":{},"type":"foo"})"),"UNSUPPORTED_FORMAT");
    expect(parse(R"({"block":"raw"})"),"UNSUPPORTED_FORMAT");
    bad = legacy; bad.set("format","unknown"); expect(bad,"UNSUPPORTED_FORMAT");
    bad = wrapper; bad.set("version",4); expect(bad,"UNSUPPORTED_VERSION");
    expect(snapshot->projection(),"LEGACY_ALIAS_RESERVED");
    opts.allowResolvedLegacy = true;
    CHECK(valid(snapshot->projection(),opts).root->ref() == snapshot->ref());
    ResourceService service(opts);
    auto p = service.previewLegacyObject(legacy,{"root",1},{});
    const auto held = service.pin(p.id,failure);
    CHECK(held && held->provenance == InputProvenance::LegacyObjectProjection && held->bytes() == canonical(legacy));
    CHECK(p.inputDigest == sha256(held->bytes()) && p.inputDigest != p.normalizedDigest);
    // JCS spells both of these as version 2; only the exact token qualifies.
    auto exact = wrapper;
    exact.erase("meta");
    CHECK(!service.previewLegacyObject(exact,{"root",1},{}).id.empty());
    auto rounded = exact;
    rounded.set("version",parse("2.00000000000000001"));
    CHECK(canonical(rounded) == canonical(exact));
    const auto badPlan = service.previewLegacyObject(rounded,{"root",1},{});
    CHECK(badPlan.id.empty() && badPlan.inputDigest == sha256(canonical(exact)) &&
          has(badPlan.validation,"UNSUPPORTED_VERSION","/version"));
    auto decorated = legacy;
    decorated.set("local_path","not part of the object projection");
    const auto projected = service.previewLegacyObject(decorated,{"root",1},{});
    CHECK(!projected.id.empty() && projected.inputDigest == p.inputDigest && projected.normalizedDigest == p.normalizedDigest);
}

static void registryAndService(const Json& comp,const Json& catalog,const std::filesystem::path& scratch) {
    const auto a = valid(comp).root;
    auto revised = comp; revised.findMember("meta")->set("name","revised");
    const auto b = valid(revised).root;
    const auto key = logicalResource(a->ref());
    ResourceIssues setup;
    ResourceRegistry registry;
    CHECK(registry.scan({{a,ResourceOrigin::User},{a,ResourceOrigin::User},{b,ResourceOrigin::User}}, {}, setup));
    CHECK(registry.conflicted(key) && !registry.active(key) && registry.candidates(key).size() == 2);
    CHECK(registry.exact(a->ref()) == a && registry.exact(b->ref()) == b);
    auto badRef = a->ref(); badRef.variant = "other";
    CHECK(!registry.exact(badRef));
    CHECK(registry.scan({{a,ResourceOrigin::User},{b,ResourceOrigin::User}},{{key,b->ref()}},setup));
    CHECK(registry.scan({{b,ResourceOrigin::User},{a,ResourceOrigin::User}}, {},setup));
    CHECK(registry.active(key) == std::optional<DefinitionRef>(b->ref()));
    const auto saved = registry.exact(b->ref());
    CHECK(registry.scan({{a,ResourceOrigin::User}}, {},setup));
    CHECK(!registry.active(key) && saved == b && !registry.exact(b->ref()));
    CHECK(registry.scan({{a,ResourceOrigin::User}}, {{key,a->ref()}},setup));
    ResourceService svc;
    const LibraryVersion rev{"isolated",42};
    const auto bytes = canonical(revised);
    auto p = svc.preview(InlineResource{bytes},rev,registry);
    CHECK(p.id.empty() && has(p.validation,"RESOURCE_CONFLICT","/choices/0") && p.normalizedDigest == b->ref().contentHash);
    auto act = RequestedImportChoices{{b->ref(),{ImportDecision::SetActive,a->ref(),{}}}};
    p = svc.preview(InlineResource{bytes},rev,registry,act);
    CHECK(!p.id.empty() && p.validation.ok() && registry.active(key) == std::optional<DefinitionRef>(a->ref()));
    auto held = svc.pin(p.id,setup);
    CHECK(held && held->changes.registrations.size() == 1 && held->changes.selections.at(key) == std::optional<DefinitionRef>(b->ref()));
    CHECK(!recheckPreparedBatch(*held,{"different",42},setup) && has(setup.report(),"STALE_LIBRARY_BINDING"));
    CHECK(!recheckPreparedBatch(*held,{"isolated",43},setup));
    svc.forget(p.id);
    CHECK(!svc.pin(p.id,setup) && has(setup.report(),"PLAN_EXPIRED") && recheckPreparedBatch(*held,rev,setup));
    act[b->ref()].activeBefore = b->ref();
    CHECK(has(svc.preview(InlineResource{bytes},rev,registry,act).validation,"ACTIVE_REF_CHANGED"));
    CHECK(registry.scan({{a,ResourceOrigin::Builtin}},{{key,a->ref()}},setup));
    act[b->ref()].activeBefore = a->ref();
    CHECK(has(svc.preview(InlineResource{bytes},rev,registry,act).validation,"BUILTIN_ACTIVE_PROTECTED"));
    act[b->ref()].decision = ImportDecision::InstallInactive;
    p = svc.preview(InlineResource{bytes},rev,registry,act);
    CHECK(p.validation.ok() && svc.pin(p.id,setup)->changes.selections.empty());
    p = svc.preview(InlineResource{canonical(comp)},rev,registry);
    CHECK(p.validation.ok() && svc.pin(p.id,setup)->changes.registrations.empty());
    act[b->ref()].decision = ImportDecision::KeepExisting;
    p = svc.preview(InlineResource{bytes},rev,registry,act);
    CHECK(p.validation.ok() && p.choices[size_t{0}].resultingRef == std::optional<DefinitionRef>(a->ref()));
    act[b->ref()].decision = ImportDecision::CopyAsNewId;
    p = svc.preview(InlineResource{bytes},rev,registry,act);
    CHECK(p.validation.ok() && p.choices[size_t{0}].resultingRef->id == b->ref().id + "-copy-1" && p.normalizedDigest != b->ref().contentHash);
    const auto cat = valid(catalog);
    auto choice = RequestedImportChoices{{a->ref(),{ImportDecision::CopyAsNewId,a->ref(),"cloned-resistor"}}};
    p = svc.preview(InlineResource{canonical(catalog)},rev,registry,choice);
    CHECK(p.validation.ok() && p.dependencyClosure[size_t{0}].id == "cloned-resistor" && p.normalizedDigest != cat.root->ref().contentHash);
    held = svc.pin(p.id,setup);
    CHECK(held && valid(held->descriptors.root->projection()).root->ref() == held->descriptors.root->ref());
    CHECK(registry.exact(a->ref()) == a); // no preflight rewrite of installed snapshots
    auto catalogWithExtension = catalog;
    auto extension = parse(R"({"parts":[{},null,{"definition":null}]})");
    extension.findMember("parts")->findItem(2)->set("definition",definitionRefJson(a->ref()));
    catalogWithExtension.set("assembly",extension);
    p = svc.preview(InlineResource{canonical(catalogWithExtension)},rev,registry,choice);
    held = svc.pin(p.id,setup);
    CHECK(held && p.dependencyClosure.front().id == "cloned-resistor");
    const auto& afterCopy = held->descriptors.root->projection();
    CHECK(canonical(afterCopy["assembly"]) == canonical(extension));
    CHECK(afterCopy["members"][size_t{0}]["id"].str() == "cloned-resistor");

    ResourceRegistry catalogRegistry;
    CHECK(catalogRegistry.scan({{cat.root,ResourceOrigin::User}}, {}, setup));
    auto changedCatalog = catalog;
    changedCatalog.findMember("meta")->set("name","changed catalog");
    const auto changedCatalogRef = valid(changedCatalog).root->ref();
    p = svc.preview(InlineResource{canonical(changedCatalog)},rev,catalogRegistry);
    CHECK(has(p.validation,"RESOURCE_CONFLICT") && p.dependencyClosure.size() == 2);
    p = svc.preview(InlineResource{canonical(changedCatalog)},rev,catalogRegistry,
                    {{changedCatalogRef,{ImportDecision::KeepExisting,cat.root->ref(),{}}}});
    CHECK(p.validation.ok() && p.choices.size() == 1);
    held = svc.pin(p.id,setup);
    CHECK(held && held->changes.registrations.empty() && held->changes.selections.empty());
    // The original root resolves exactly, but copying one dependency changes
    // the projected root identity. Retaining the root must not leak either the
    // copied dependency or any other registrations/selections from the batch.
    p = svc.preview(InlineResource{canonical(catalog)},rev,catalogRegistry,
                    {{cat.root->ref(),{ImportDecision::KeepExisting,cat.root->ref(),{}}},
                     {a->ref(),{ImportDecision::CopyAsNewId,std::nullopt,"discarded-copy"}}});
    held = svc.pin(p.id,setup);
    CHECK(held && p.choices.size() == 1 && p.choices.back().resultingRef == std::optional<DefinitionRef>(cat.root->ref()));
    CHECK(!(held->descriptors.root->ref() == cat.root->ref()));
    CHECK(held->changes.registrations.empty() && held->changes.selections.empty());
    CHECK(!std::filesystem::exists(scratch/"incoming.dezpart"));
    const auto path = scratch/"incoming.dezpart";
    { std::ofstream f(path,std::ios::binary); f << canonical(comp); CHECK(f.good()); }
    p = svc.preview(PathResource{path},rev,registry);
    held = svc.pin(p.id,setup);
    CHECK(held && held->provenance == InputProvenance::ExactSourceBytes && recheckPreparedBatch(*held,rev,setup));
    { std::ofstream f(path,std::ios::binary|std::ios::app); f << '\n'; CHECK(f.good()); }
    CHECK(!recheckPreparedBatch(*held,rev,setup) && has(setup.report(),"SOURCE_CHANGED"));
    CHECK(has(svc.preview(PathResource{scratch},rev,registry).validation,"SOURCE_NOT_REGULAR"));
    CHECK(has(svc.preview(UriResource{"unimplemented:synthetic"},rev,registry).validation,"SOURCE_URI_UNSUPPORTED"));
    CHECK(has(svc.preview(InlineResource{std::string(kMaxResourceBytes+1,' ')},rev,registry).validation,"RESOURCE_BYTES_LIMIT"));
    p = svc.preview(InlineResource{"{}garbage"},rev,registry);
    CHECK(p.id.empty() && p.inputDigest == sha256("{}garbage") && has(p.validation,"JSON_TRAILING_DATA"));
    ResourceService instant({}, {1,kMaxResourceBytes,std::chrono::milliseconds(0)});
    p = instant.preview(InlineResource{canonical(comp)},rev,registry);
    CHECK(!p.id.empty() && !instant.pin(p.id,setup));
    ResourceService capacity({}, {1,kMaxResourceBytes,std::chrono::hours(1)});
    p = capacity.preview(InlineResource{canonical(comp)},rev,registry);
    held = capacity.pin(p.id,setup);
    capacity.forget(p.id);
    CHECK(has(capacity.preview(InlineResource{canonical(comp)},rev,registry).validation,"PREPARED_BATCH_CAPACITY"));
    held.reset();
    CHECK(capacity.preview(InlineResource{canonical(comp)},rev,registry).validation.ok());
}

static void bundles(const Json& catalog,const Json& assembly) {
    const auto root = valid(catalog);
    CHECK(root.dependencies.size() == 2 && root.dependencies[size_t{0}]->ref().contentHash == catalog["resources"][size_t{0}]["content_hash"].str());
    CHECK(valid(assembly).dependencies.size() == 3);
    auto change = catalog;
    change.findMember("resources")->findItem(0)->findMember("document")->set("local_path","/ignored");
    CHECK(valid(change).root->ref() == root.root->ref());
    change.findMember("resources")->findItem(0)->set("local_path","not a descriptor field");
    auto check = [&](const Json& j,const char* code) { ResourceIssues i; CHECK(!validateResource(j,i).root && has(i.report(),code)); };
    check(change,"CLOSURE_REF");
    change = catalog;
    change.findMember("resources")->findItem(0)->findMember("document")->findMember("meta")->set("local_path","/included");
    check(change,"CLOSURE_REF_MISMATCH");
    change = catalog;
    change.findMember("resources")->push(catalog["resources"][size_t{0}]);
    check(change,"DUPLICATE_CLOSURE_REF");
    change = catalog; change.set("resources",Json::array()); check(change,"UNRESOLVED_DEFINITION_REF");
    change = catalog; change.findMember("resources")->findItem(0)->set("kind","catalog_bundle"); check(change,"NESTED_BUNDLE");
    change = catalog; change.findMember("members")->findItem(0)->erase("variant"); check(change,"DEFINITION_REF");
    change = catalog; auto rows = Json::array();
    for (size_t i=0;i<=kMaxBundleDefinitions;++i) rows.push(Json());
    change.set("resources",rows); check(change,"BUNDLE_DEFINITION_LIMIT");
    change = assembly; auto parts = Json::array();
    for (size_t i=0;i<=kMaxBundleInstances;++i) parts.push(Json());
    change.findMember("assembly")->set("parts",parts); check(change,"BUNDLE_INSTANCE_LIMIT");
    change = assembly;
    change.findMember("assembly")->findMember("parts")->findItem(0)->findMember("placement")->findMember("pcb")->set("rotation",45);
    check(change,"INVALID_ROTATION");
}

int main(int argc,char** argv) try {
    CHECK(argc == 3);
    const std::filesystem::path fixtures = argv[1], scratch = argv[2];
    strictJson();
    vectors(fixtures);
    const auto catalog = parse(read(fixtures/"catalog.v1.json"));
    const auto assembly = parse(read(fixtures/"assembly.v1.json"));
    const auto& component = catalog["resources"][size_t{0}]["document"];
    validation(component);
    derived(component);
    compatibility(component);
    bundles(catalog,assembly);
    registryAndService(component,catalog,scratch);
    std::cout << "PASS: strict JSON, identity vectors, raw validation, compatibility, closure, registry and prepared batch\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
