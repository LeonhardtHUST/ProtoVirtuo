#include "partmodels.h"
#include "resources/resource_service.h"

#include <iostream>
#include <stdexcept>

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error(std::string(#expr) + " at line " + std::to_string(__LINE__)); } while (false)

int main() try {
    // A v2 legacy wrapper containing only a real datasheet block, not a mocked
    // resolver. It includes a model, pin roles/order and a geometry property.
    Json source = Json::object();
    source.set("format","designElectronics-part");
    source.set("version",2);
    source.set("block",R"([YX301]
package = DIP-8
pins = A B C D E F G H
ids = numbers
sim = resistor
)");
    PartModel original;
    std::string error;
    CHECK(partModelFromJson(source,original,&error));
    CHECK(original.def.pins.size() == 8 && original.def.defaults.at("package") == "DIP-8");
    auto options = pv::classicPartResourceOptions();
    pv::ResourceIssues issues;
    auto validated = pv::validateResource(source,issues,options);
    if (!validated.root) for (const auto& i : issues.report().issues) std::cerr << i.code << ' ' << i.jsonPointer << '\n';
    CHECK(validated.root && issues.report().ok());
    PartModel adapted;
    CHECK(pv::partModelFromSnapshot(validated.root,adapted,&error));
    CHECK(adapted.def.type == original.def.type && adapted.def.defaults == original.def.defaults);
    CHECK(!isKnownType(adapted.def.type)); // preview/conversion didn't register by type
    Json exported;
    CHECK(pv::legacyPartDescriptor(validated.root,exported,&error) && exported["version"].i() == 2);
    std::string exportedBytes;
    CHECK(exported.canonicalize(exportedBytes));
    Json wire;
    StrictJsonError strictError;
    CHECK(Json::parseStrict(exportedBytes,wire,strictError));
    PartModel replay;
    CHECK(partModelFromJson(wire,replay,&error));
    std::string oldPart, newPart;
    CHECK(partDefToJson(original.def).canonicalize(oldPart) && partDefToJson(replay.def).canonicalize(newPart) && oldPart == newPart);

    auto validateBlock = [&](const std::string& block, pv::ResourceIssues& report) {
        auto wrapper = source;
        wrapper.set("block",block);
        return pv::validateResource(wrapper,report,options).root;
    };
    const std::string header = "[YX301]\npackage = ";
    const std::string pins = "\npins = A B C D E F G H\nids = numbers\n";
    for (const auto* package : {"DIP-8", "hdr-2x4 P2.54", "SOIC-8 p1.27 5x4", "QFN-8 3x3 P.5 EP1x1"}) {
        pv::ResourceIssues report;
        CHECK(validateBlock(header+package+pins.substr(0,pins.size()-1),report));
    }
    auto checkSchematic = [&](const std::string& block, const std::string& firstName, float firstX, float secondX) {
        auto wrapper = source;
        wrapper.set("block",block);
        pv::ResourceIssues report;
        PartModel classic, frozen;
        CHECK(partModelFromJson(wrapper,classic,&error));
        CHECK(pv::partModelFromSnapshot(validateBlock(block,report),frozen,&error));
        CHECK(frozen.def.pins.size() == 8 && frozen.def.pins[0].name == firstName);
        CHECK(frozen.def.pins[0].pos[SCH].x == firstX && frozen.def.pins[1].pos[SCH].x == secondX);
        std::string oldJson, frozenJson;
        CHECK(partDefToJson(classic.def).canonicalize(oldJson) && partDefToJson(frozen.def).canonicalize(frozenJson) && oldJson == frozenJson);
    };
    checkSchematic(header+"DIP-8\npins = 5000 B C D E F G H\nsch = left: 5000\n","5000",0,800);
    checkSchematic(header+"DIP-8"+pins+"sch = left: 5000 002\n","A",800,0);
    // Above INT_MAX: an exact name still wins. An unmatched token must not
    // wrap to pad 1, and a much larger decimal must not disturb later tokens.
    checkSchematic(header+"DIP-8\npins = 4294967297 B C D E F G H\nsch = left: 4294967297\n","4294967297",0,900);
    checkSchematic(header+"DIP-8"+pins+"sch = left:\n  4294967296 4294967297 "+std::string(100,'9')+" 002\n","A",800,0);
    auto rejectBlock = [&](const std::string& bytes, const char* message) {
        pv::ResourceIssues report;
        CHECK(!validateBlock(bytes,report));
        CHECK(!report.report().issues.empty());
        const auto& issue = report.report().issues.front();
        CHECK(issue.code == "LEGACY_BLOCK_UNRESOLVED" && issue.jsonPointer == "/block" && issue.message.find(message) != std::string::npos);
    };
    for (const auto* package : {
             "DIP-1000000000", "DIP-99999999999999999999999W", "SOIC-8192W", "QFN-4294967304",
             "HDR-2x1073741825", "HDR-2147483647x2", "HDR-2x-2147483648", "HDR-2x4junk", "HDR",
             "DIP-8 P1e9999", "SOIC-8 D1000000", "QFN-8 3x4e1000", "QFN-8 EP1x1e9999",
             "DIP-8, HDR-2x1073741825"})
        rejectBlock(header+package+pins,"legacy package count, dimensions or syntax");
    rejectBlock(header+"DIP-8"+pins+"sch = left: "+std::string(257,'9')+"\n","pin and schematic token limit");
    rejectBlock(header+"BGA-8 4x4 P.5"+pins+"pins = A2147483648:A\n","BGA column");
    rejectBlock(header+"DIP-8"+pins+std::string(128*1024,' '),"expansion byte limit");
    rejectBlock(header+"DIP-8\npins = "+std::string(257,'A')+"\n","pin and schematic token limit");

    const auto builtin = getPartDef("74hc02", {});
    CHECK(builtin && isBuiltinPartType("74hc02"));
    const auto builtinSnapshot = pv::validateResource(partDefToJson(*builtin),issues,options);
    CHECK(builtinSnapshot.root && builtinSnapshot.root->ref().id == "legacy-74hc02");
    CHECK(pv::legacyPartDescriptor(builtinSnapshot.root,exported,&error));
    const auto native = [&] {
        auto j = builtinSnapshot.root->projection();
        j.erase("compatibility");
        j.findMember("meta")->set("id","new_logic");
        return pv::validateResource(j,issues,options);
    }();
    CHECK(native.root && !pv::legacyPartDescriptor(native.root,exported,&error) && error == "LEGACY_BEHAVIOR_UNREPRESENTABLE");
    std::cout << "PASS: real legacy block, legacy built-in aliases, v2 replay and fail-closed native downgrade\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
