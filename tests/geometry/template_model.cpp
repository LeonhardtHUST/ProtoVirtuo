#include "resources/resource_service.h"
#include "resources/template_model.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <stdexcept>

namespace {

#define CHECK(x) do { if (!(x)) throw std::runtime_error("line " + std::to_string(__LINE__) + ": " #x); } while (false)

Json parse(const std::string& bytes) {
    Json j;
    StrictJsonError error;
    CHECK(Json::parseStrict(bytes, j, error));
    return j;
}
std::string canonical(const Json& value) {
    std::string bytes;
    CHECK(value.canonicalize(bytes));
    return bytes;
}
Json load(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    CHECK(stream);
    return parse(std::string(std::istreambuf_iterator<char>(stream), {}));
}
Json& part(Json& doc) { return *doc.findMember("part"); }
Json& pin(Json& doc, std::size_t i) { return *part(doc).findMember("pins")->findItem(i); }
Json point(double x, double y) { Json j = Json::array(); j.push(x); j.push(y); return j; }
void addIsolated(Json& doc, const char* id, double x, double y) {
    Json socket = Json::object();
    socket.set("id", id);
    socket.set("breadboard", point(x,y));
    part(doc).findMember("pins")->push(std::move(socket));
    if (!part(doc).has("isolated_pins")) part(doc).set("isolated_pins", Json::array());
    part(doc).findMember("isolated_pins")->push(id);
}

pv::ResourceValidationOptions options() {
    pv::ResourceValidationOptions o;
    o.normalizeTemplate = pv::normalizeTemplate;
    return o;
}
pv::ResourceSnapshot validate(const Json& doc) {
    pv::ResourceIssues issues;
    auto result = pv::validateResource(doc, issues, options()).root;
    for (const auto& i : issues.report().issues) std::cerr << i.code << ' ' << i.jsonPointer << '\n';
    CHECK(result && issues.report().ok());
    return result;
}
void reject(const Json& doc, const char* code, const char* path) {
    pv::ResourceIssues issues;
    CHECK(!pv::validateResource(doc, issues, options(), "/entry~1example").root);
    const auto pointer = std::string("/entry~1example") + path;
    const auto& list = issues.report().issues;
    CHECK(std::any_of(list.begin(), list.end(), [&](const auto& i) {
        return i.code == code && i.jsonPointer == pointer && i.severity == pv::Severity::Error;
    }));
}

void exactVector(const Json& vector) {
    pv::ResourceService service(options());
    pv::ResourceRegistry registry;
    const auto& source = vector["source_utf8"].str();
    const auto plan = service.preview(pv::InlineResource{source}, {"synthetic-root", 0}, registry);
    CHECK(plan.validation.ok());
    CHECK(plan.inputDigest == vector["input_digest"].str());
    CHECK(plan.normalizedDigest == vector["normalized_digest"].str());
    CHECK(plan.inputDigest != plan.normalizedDigest);
    pv::ResourceIssues issues;
    const auto batch = service.pin(plan.id, issues);
    CHECK(batch && issues.report().ok() && batch->bytes() == source);
    const auto& snapshot = batch->descriptors.root;
    CHECK(snapshot->ref().variant == "default");
    CHECK(snapshot->canonicalBytes() == canonical(vector["normalized"]));
    CHECK(validate(snapshot->projection())->ref() == snapshot->ref());

    Json moved = parse(source);
    pin(moved, 0).set("breadboard", point(60,5));
    pin(moved, 1).set("breadboard", point(160,5));
    auto& rect = *part(moved).findMember("graphics")->findMember("breadboard")->findItem(0);
    rect.set("a", point(20,-30));
    rect.set("b", point(200,40));
    moved.findMember("regions")->findItem(0)->set("at", point(110,5));
    CHECK(validate(moved)->ref() == snapshot->ref());
}

void wholeFrame(Json doc) {
    auto& p = part(doc);
    p.set("views", parse(R"(["breadboard","schematic","pcb"])"));
    pin(doc, 0).set("pcb", point(83.5,5.25)); pin(doc, 1).set("pcb", point(-31.5,9.75));
    p.set("graphics", parse(R"({"breadboard":[{"k":"line","a":[0,1],"b":[10,2],"w":4,"extra":{"at":[99,72]}},{"k":"rect","a":[10,-60],"b":[190,10],"r":3},{"k":"poly","pts":[[10,20],[20,30],[30,20]]}],"schematic":[{"k":"circle","c":[0,1],"r":30},{"k":"arc","c":[100,80],"r":4,"a0":45,"a1":180}],"pcb":[{"k":"text","at":[9,8],"size":25,"text":"test"}]})"));
    p.set("holes", parse(R"([{"at":[33,-9],"diameter":11}])"));
    p.set("bounds", parse(R"({"min":[0,-100],"max":[200,100]})"));
    doc.set("bounds", parse(R"({"min":[0,-100],"max":[200,100]})"));
    doc.set("regions", parse(R"([{"id":"a","at":[1,2],"bounds":{"min":[0,0],"max":[5,6]},"cache":{"at":[3,7]}}])"));
    doc.set("display_addresses", parse(R"([{"label":"A1","at":[51,-20]},{"label":"A2"}])"));
    const auto snapshot = validate(doc);
    const auto& out = snapshot->projection();
    const auto& op = out["part"];
    const auto& gp = op["graphics"];
    auto eq = [](const Json& a, const char* b) { CHECK(canonical(a) == b); };
    eq(op["pins"][std::size_t{0}]["schematic"], "[-50,25]");
    eq(op["pins"][std::size_t{1}]["pcb"], "[-81.5,34.75]");
    eq(gp["breadboard"], R"([{"a":[-50,26],"b":[-40,27],"extra":{"at":[99,72]},"k":"line","w":4},{"a":[-40,-35],"b":[140,35],"k":"rect","r":3},{"k":"poly","pts":[[-40,45],[-30,55],[-20,45]]}])");
    eq(gp["schematic"], R"([{"c":[-50,26],"k":"circle","r":30},{"a0":45,"a1":180,"c":[50,105],"k":"arc","r":4}])");
    eq(gp["pcb"], R"([{"at":[-41,33],"k":"text","size":25,"text":"test"}])");
    eq(op["holes"], R"([{"at":[-17,16],"diameter":11}])");
    eq(op["bounds"], R"({"max":[150,125],"min":[-50,-75]})");
    eq(out["bounds"], R"({"max":[150,125],"min":[-50,-75]})");
    eq(out["regions"], R"([{"at":[-49,27],"bounds":{"max":[-45,31],"min":[-50,25]},"cache":{"at":[3,7]},"id":"a"}])");
    eq(out["display_addresses"], R"([{"at":[1,5],"label":"A1"},{"label":"A2"}])");
    eq(out["grid"], R"({"anchor_pin":"a1","mirror":true,"pitch_mil":100,"rotations":[0,90,180,270],"unit":"mil"})");
    CHECK(validate(out)->ref() == snapshot->ref());
}

void rawChecks(const Json& source) {
    // With the T01 anchor [50,-25], binary64 subtraction makes these
    // distinct x coordinates equal. A raw inverted box is still invalid.
    const auto inverted = parse(R"({"min":[1.0000000000000002,0],"max":[1,0]})");
    pv::ResourceService service(options());
    pv::ResourceRegistry registry;
    const auto rejectBounds = [&](const Json& candidate, const char* path) {
        reject(candidate, "TEMPLATE_BOUNDS_ORDER", path);
        const auto bytes = canonical(candidate);
        const auto plan = service.preview(pv::InlineResource{bytes}, {"synthetic-root", 0}, registry);
        CHECK(plan.inputDigest == pv::sha256(bytes));
        CHECK(!plan.validation.ok() && plan.id.empty() && plan.normalizedDigest.empty());
        CHECK(std::any_of(plan.validation.issues.begin(), plan.validation.issues.end(), [&](const auto& i) {
            return i.code == "TEMPLATE_BOUNDS_ORDER" && i.jsonPointer == path && i.severity == pv::Severity::Error;
        }));
    };
    auto box = source;
    box.set("bounds", inverted);
    rejectBounds(box, "/bounds");
    box = source;
    part(box).set("bounds", inverted);
    rejectBounds(box, "/part/bounds");
    box = source;
    box.findMember("regions")->findItem(0)->set("bounds", inverted);
    rejectBounds(box, "/regions/0/bounds");
    box = source;
    box.set("bounds", parse(R"({"min":[1,0],"max":[1.0000000000000002,0]})"));
    CHECK(canonical(validate(box)->projection()["bounds"]) == R"({"max":[-49,25],"min":[-49,25]})");

    auto at = source;
    pin(at, 0).set("breadboard", point(0,0));
    pin(at, 1).set("breadboard", point(100.01,-100.01));
    addIsolated(at, "a3", -200.01, 200.01);
    addIsolated(at, "a4", -400, -200);
    addIsolated(at, "far", 9'000'000.01, -9'000'000.01); // phase and float tolerance at a large magnitude
    const auto accepted = validate(at);
    CHECK(canonical(accepted->projection()["part"]["pins"][std::size_t{1}]["breadboard"]) == "[100.01,-100.01]");
    CHECK(canonical(accepted->projection()["part"]["pins"][std::size_t{4}]["breadboard"]) == "[9000000.01,-9000000.01]");
    pin(at, 1).set("breadboard", point(std::nextafter(100.01, 101.0),-100.01));
    reject(at, "TEMPLATE_HOLE_OFF_GRID", "/part/pins/1/breadboard/0");
    pin(at, 1).set("breadboard", point(100.01,std::nextafter(-100.01, -101.0)));
    reject(at, "TEMPLATE_HOLE_OFF_GRID", "/part/pins/1/breadboard/1");
    pin(at, 1).set("breadboard", point(100,-100));
    pin(at, 3).set("breadboard", point(-350,-200));
    reject(at, "TEMPLATE_HOLE_OFF_GRID", "/part/pins/3/breadboard/0");
    auto invalid = source;
    pin(invalid, 1).set("breadboard", point(50,-25));
    reject(invalid, "TEMPLATE_HOLE_DUPLICATE", "/part/pins/1/breadboard");
    invalid = source;
    pin(invalid, 1).set("id", "a1");
    reject(invalid, "PIN_ID", "/part/pins/1/id");
    invalid = source;
    part(invalid).set("buses", parse(R"([["a1","missing"]])"));
    reject(invalid, "BUS_PIN_UNKNOWN", "/part/buses/0/1");
    part(invalid).set("buses", parse(R"([["a1","a2"],["a1","a2"]])"));
    reject(invalid, "BUS_PIN_OVERLAP", "/part/buses/1/0");
    part(invalid).set("buses", Json::array());
    reject(invalid, "TEMPLATE_PIN_UNASSIGNED", "/part/pins/0/id");
    part(invalid).set("isolated_pins", parse(R"(["a1","a1","a2"])"));
    reject(invalid, "BUS_PIN_OVERLAP", "/part/isolated_pins/1");
    invalid = source;
    invalid.findMember("grid")->set("anchor_pin", "unknown");
    reject(invalid, "TEMPLATE_ANCHOR_PIN", "/grid/anchor_pin");
    invalid = source;
    invalid.findMember("grid")->set("pitch_mil", 50);
    invalid.findMember("grid")->set("rotations", parse("[0,45]"));
    reject(invalid, "UNSUPPORTED_GRID", "/grid/pitch_mil");
    reject(invalid, "UNSUPPORTED_TRANSFORM", "/grid/rotations/1");
    invalid = source;
    pin(invalid, 1).set("breadboard", point(10000001,0));
    reject(invalid, "COORDINATE", "/part/pins/1/breadboard");
    invalid = source;
    pin(invalid, 0).set("breadboard", point(-50,-25));
    invalid.set("display_addresses", parse(R"([{"at":[10000000,0]}])"));
    reject(invalid, "TEMPLATE_TRANSLATED_COORDINATE", "/display_addresses/0/at/0");
    auto unchanged = canonical(invalid);
    pv::ResourceIssues direct;
    CHECK(!pv::normalizeTemplate(invalid, direct, ""));
    CHECK(canonical(invalid) == unchanged);
    invalid = source;
    part(invalid).set("views", parse(R"(["breadboard","schematic"])"));
    pin(invalid, 1).set("schematic", point(9000000.125, 0));
    reject(invalid, "COORDINATE_PRECISION", "/part/pins/1/schematic/0");
    invalid = source;
    pin(invalid, 1).set("breadboard", point(9000050,-25));
    addIsolated(invalid, "near", 9000050.001,-25);
    reject(invalid, "TEMPLATE_HOLE_COLLAPSE", "/part/pins/2/breadboard");
}

void baselineBoards(const std::filesystem::path& base, const Json& source) {
    std::size_t sockets = 0;
    for (const char* file : {"mini.json", "half+.json", "full+.json", "hust-eic-lesson.json"}) {
        Json doc = source;
        const auto raw = load(base / file);
        const auto& pins = raw["pins"];
        doc.set("part", raw);
        const auto& anchor = pins[std::size_t{0}];
        doc.findMember("grid")->set("anchor_pin", anchor["id"]);
        const auto board = validate(doc);
        const auto& normalized = board->projection()["part"];
        CHECK(canonical(normalized["buses"]) == canonical(raw["buses"]));
        for (std::size_t i = 0; i < pins.size(); ++i) {
            CHECK(normalized["pins"][i]["id"].str() == pins[i]["id"].str());
            for (std::size_t axis = 0; axis < 2; ++axis)
                CHECK(normalized["pins"][i]["breadboard"][axis].num() == pins[i]["breadboard"][axis].num() - anchor["breadboard"][axis].num());
        }
        sockets += pins.size();
        const auto last = pins.size() - 1;
        pin(doc, last).set("breadboard", point(pins[last]["breadboard"][std::size_t{0}].num()+50, pins[last]["breadboard"][std::size_t{1}].num()));
        const auto path = "/part/pins/" + std::to_string(last) + "/breadboard/0";
        reject(doc, "TEMPLATE_HOLE_OFF_GRID", path.c_str());
    }
    CHECK(sockets == 4200);
}

} // namespace

int main(int argc, char** argv) {
    try {
        CHECK(argc == 3);
        auto vector = load(argv[1]);
        const auto source = parse(vector["source_utf8"].str());
        exactVector(vector);
        wholeFrame(source);
        rawChecks(source);
        baselineBoards(argv[2], source);
        std::cout << "T07 template: exact T01 byte and normalized digests, 4,200 baseline sockets, owned geometry, negative cases PASS\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
