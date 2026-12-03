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
