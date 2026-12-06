// Test-only executable linked to the unmodified application's CMake objects.
#include "doc.h"
#include <algorithm>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>

static void require(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}

static Json board(const char* size, int holes, int buses, const std::string& dir) {
    Document d;
    const auto& p = d.addPart("breadboard", {{"size", size}}, {0, 0});
    require(bool(p.def), "missing board definition");
    const auto& def = *p.def;
    require(int(def.pins.size()) == holes && int(def.buses.size()) == buses, "board count changed");
    Connectivity c;
    c.build(d);
    require(c.numNets() == buses, "isolated board partition count differs from bus count");
    std::set<int> seenPins, seenNets;
    std::map<int, int> hist;
    for (const auto& bus : def.buses) {
        require(!bus.empty(), "empty bus");
        int net = c.netOf(p.id, bus.front());
        require(net >= 0 && seenNets.insert(net).second, "unassigned or shared bus net");
        for (int pin : bus)
            require(c.netOf(p.id, pin) == net && seenPins.insert(pin).second, "missing or duplicate pin in partition");
        ++hist[int(bus.size())];
    }
    require(int(seenPins.size()) == holes, "partition does not cover holes");
    std::string key = std::string(size) == "HUST EIC Lesson" ? "hust-eic-lesson" : size;
    std::ofstream out(dir + "/" + key + ".json");
    out << partDefToJson(def).dump() << '\n';
    require(bool(out), "could not write template golden");
    Json j = Json::object(), h = Json::object();
    for (const auto& entry : hist) h.set(std::to_string(entry.first), entry.second);
    j.set("size", size); j.set("holes", holes); j.set("buses", buses);
    j.set("bus_size_histogram", h); j.set("connectivity_nets", c.numNets());
    j.set("join_count", holes - c.numNets());
    return j;
}

static Json load(const std::string& path, int version, bool annotation, bool grouped) {
    std::ifstream in(path);
    require(bool(in), "could not open fixture");
    std::string input((std::istreambuf_iterator<char>(in)), {});
    const Json source = Json::parse(input);
    require(source["version"].i() == version, "unexpected fixture input version");
    Document d;
    std::string err;
    if (!d.deserialize(input, &err)) throw std::runtime_error(err);
    require(d.annos.empty() != annotation, "annotation coverage changed");
    if (grouped) require(d.parts.size() == 2 && d.parts[0].group > 0 && d.parts[0].group == d.parts[1].group,
                         "v3 group was not preserved");
    if (version != 1) {
        require(d.parts.size() == 2 && d.parts[0].type == "resistor" && d.parts[0].type == d.parts[1].type,
                "same-type variant fixture changed");
        require(d.parts[0].prop("resistance") == "1kΩ" && d.parts[1].prop("resistance") == "10kΩ" &&
                d.parts[0].prop("package") != d.parts[1].prop("package") &&
                d.parts[0].def->pins[1].drill > 0 && d.parts[1].def->pins[1].drill == 0,
                "built-in variant properties or generated pad geometry lost");
        require(d.wires.size() == 1 && d.wires[0].ends[0].attached() && d.wires[0].ends[1].attached(),
                "named pin attachment lost");
    }
    Connectivity c;
    c.build(d);
    if (version != 1) require(c.numNets() == (version == 4 ? 2 : 3) && c.netOf(1, 1) == c.netOf(2, 1),
                              "variant net partition changed");
#ifndef BASELINE_LEGACY
    if (version == 4) require(d.netLabels.size() == 2 && c.netOf(1, 0) == c.netOf(2, 0) &&
                              c.netOf(1, 0) != c.netOf(1, 1) && c.netByName("SIGNAL") == c.netOf(1, 0),
                              "named net did not merge the unwired pins");
#endif
    const auto saved = d.toJson();
    int rewrite = version == 4 ? 4 : 3;
    require(saved["version"].i() == rewrite, "unexpected rewrite version");
    if (version != 1) require(saved["library"].size() == 1, "serializer no longer collapses library by type");
    Document reloaded;
    require(reloaded.fromJson(saved, &err) && reloaded.snapshot() == d.snapshot(), "roundtrip changed domain snapshot");
    Json r = Json::object();
    r.set("version", version); r.set("parts", int(d.parts.size())); r.set("wires", int(d.wires.size()));
    r.set("nets", c.numNets()); r.set("annotations", int(d.annos.size())); r.set("rewrite_version", rewrite);
    r.set("rewrite_library_entries", int(saved["library"].size()));
    return r;
}

static void writeProjects(const std::string& dir) {
    Document d;
    d.title = "T00 resistor variants (synthetic)";
    d.addPart("resistor", {{"resistance", "1kΩ"}}, {0, 0});
    d.addPart("resistor", {{"resistance", "10kΩ"}, {"package", "0805 [SMD]"}}, {1500, 0});
    Wire wire;
    wire.id = d.newId(); wire.view = SCH;
    wire.ends[0] = {1, 1}; wire.ends[1] = {2, 1};
    wire.pts = {d.parts[0].pinPos(1, SCH), d.parts[1].pinPos(1, SCH)};
    d.wires.push_back(wire);
    Anno a;
    a.id = d.newId(); a.view = SCH; a.a = {-300, -200}; a.b = {1800, 200};
    d.annos.push_back(a);
#ifdef BASELINE_LEGACY
    for (int version : {2, 3}) {
        if (version == 3) require(d.groupParts({1, 2}), "could not group fixture parts");
#else
    for (int version : {4}) {
        require(d.groupParts({1, 2}), "could not group fixture parts");
        d.setNetLabel(1, 0, "SIGNAL");
        d.setNetLabel(2, 0, "signal");
#endif
        const Json raw = d.toJson();
        require(raw["version"].i() == std::max(3, version), "unexpected producer version");
        Json j = Json::object();
        for (const auto& kv : raw.members())
            if (kv.first != "saved") j.set(kv.first, kv.second);
        j.set("version", version);  // v2 is a synthetic back-version, with no group.
        std::ofstream out(dir + (version == 2 ? "/v2-annotations.dez" : version == 3 ? "/v3-same-type.dez" : "/v4-named-net.dez"));
        out << j.dump(2) << '\n';
        require(bool(out), "could not write fixture");
    }
}

int main(int argc, char** argv) try {
    require(argc == 3, "usage: probe FIXTURE_DIR CAPTURE_DIR | probe --generate-projects FIXTURE_DIR");
    if (std::string(argv[1]) == "--generate-projects") { writeProjects(argv[2]); return 0; }
    const std::string fixtures = argv[1], capture = argv[2];
    Json report = Json::object(), templates = Json::array(), projects = Json::array();
    templates.push(board("half+", 396, 64, capture));
    templates.push(board("full+", 834, 130, capture));
    templates.push(board("mini", 170, 34, capture));
    templates.push(board("HUST EIC Lesson", 2800, 504, capture));
    projects.push(load(fixtures + "/v1-led.dez", 1, false, false));
    projects.push(load(fixtures + "/v2-annotations.dez", 2, true, false));
    projects.push(load(fixtures + "/v3-same-type.dez", 3, true, true));
#ifndef BASELINE_LEGACY
    projects.push(load(fixtures + "/v4-named-net.dez", 4, true, true));
#endif
    report.set("templates", templates); report.set("projects", projects);
    Json entries = Json::array();
    for (const auto& e : partLibrary()) {
        const auto d = getPartDef(e.type, e.props);
        require(bool(d), "missing catalogue definition");
        Json item = Json::object();
        item.set("type", e.type); item.set("title", e.title); item.set("category", e.category);
        item.set("model", d->sim); item.set("model_params", d->simParams);
        item.set("pins", int(d->pins.size())); item.set("view_mask", int(d->views));
        Json props = Json::object();
        for (const auto& kv : e.props) props.set(kv.first, kv.second);
        item.set("preset", props);
        entries.push(item);
    }
    report.set("library_entries", entries);
    require(checkPartData().empty(), "part data validation failed");
    std::cout << report.dump(2) << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
