// ProtoVirtuo — the single MCP ToolSpec table (T14A).
//
// One declaration per tool: name, description, input schema, output schema and
// effect traits. Everything the protocol layer needs is derived from this table:
// `tools/list` descriptors, runtime argument validation, write/effect annotations
// and the legacy attach policy. Effect traits never appear in the descriptor.
//
// The input schemas are real JSON Schema documents (a bounded subset: type,
// properties, required, additionalProperties, items, enum, array bounds, object conditionals). `validateArguments`
// enforces them at runtime; unknown fields and wrong value types are rejected
// instead of being coerced to defaults.
#pragma once

#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "json.h"

namespace pv {
namespace mcp {

// ---------------------------------------------------------------------------
// Effects
// ---------------------------------------------------------------------------
enum ToolEffect : unsigned {
    kNoEffects = 0u,
    kDocumentWrite = 1u << 0,    // mutates the in-memory document
    kLibraryWrite = 1u << 1,     // installs/removes resources in the user library
    kFilesystemWrite = 1u << 2,  // writes an explicit file (save/export/import path)
    kTargetReplace = 1u << 3,    // replaces the whole document target (open/new/example)
    kBenchControl = 1u << 5,     // transient instrument state only
    kLongCompute = 1u << 4,      // simulation, DRC, routing or export prep
};

struct ToolTraits {
    unsigned effects = kNoEffects;

    constexpr bool has(ToolEffect effect) const { return (effects & effect) != 0; }
    constexpr bool readOnly() const {
        return (effects & (kDocumentWrite | kLibraryWrite | kFilesystemWrite | kTargetReplace | kBenchControl)) == 0;
    }
    constexpr bool documentWrite() const { return has(kDocumentWrite); }
    constexpr bool libraryWrite() const { return has(kLibraryWrite); }
    constexpr bool filesystemWrite() const { return has(kFilesystemWrite); }
    constexpr bool targetReplace() const { return has(kTargetReplace); }
    constexpr bool longCompute() const { return has(kLongCompute); }
};

struct ToolSpec {
    std::string name;
    std::string description;
    Json inputSchema;
    Json outputSchema;
    ToolTraits traits;
};

// One argument-schema violation. `pointer` is an RFC 6901 pointer into the request
// (always /arguments/...); `argument` is the dotted/indexed path for the message.
struct SchemaViolation {
    std::string argument;
    std::string pointer;
    std::string message;
};

// ---------------------------------------------------------------------------
// Schema helpers
// ---------------------------------------------------------------------------
inline Json prop(const char* type, const char* description) {
    Json j = Json::object();
    j.set("type", type);
    j.set("description", description);
    return j;
}

inline Json propOf(Json type, const char* description) {
    Json j = Json::object();
    j.set("type", std::move(type));
    j.set("description", description);
    return j;
}

inline Json stringOrInteger(const char* description) {
    Json types = Json::array();
    types.push("string");
    types.push("integer");
    return propOf(std::move(types), description);
}

inline Json arrayOf(const char* itemType, const char* description) {
    Json j = Json::object();
    j.set("type", "array");
    j.set("description", description);
    Json items = Json::object();
    items.set("type", itemType);
    j.set("items", items);
    return j;
}

inline Json enumProp(const char* type, const char* description, std::initializer_list<const char*> values) {
    Json j = prop(type, description);
    Json allowed = Json::array();
    for (const char* value : values) allowed.push(value);
    j.set("enum", std::move(allowed));
    return j;
}

inline Json uniqueStringArray(const char* description) {
    Json j = arrayOf("string", description);
    j.set("uniqueItems", true);
    return j;
}

inline Json objectSchema(std::initializer_list<std::pair<const char*, Json>> properties,
                         std::initializer_list<const char*> required = {}) {
    Json s = Json::object();
    s.set("type", "object");
    Json p = Json::object();
    for (const auto& kv : properties) p.set(kv.first, kv.second);
    s.set("properties", p);
    Json r = Json::array();
    for (const char* key : required) r.push(key);
    if (r.size()) s.set("required", r);
    s.set("additionalProperties", false);
    return s;
}

// Free-form object (an arbitrary property bag); unknown members are allowed.
inline Json freeObject(const char* description) {
    Json j = Json::object();
    j.set("type", "object");
    j.set("description", description);
    return j;
}

inline Json outputSchema(std::initializer_list<std::pair<const char*, Json>> properties = {}) {
    Json s = Json::object();
    s.set("type", "object");
    Json p = Json::object();
    for (const auto& kv : properties) p.set(kv.first, kv.second);
    s.set("properties", p);
    return s;
}

// An output schema that declares every field the adapter emits: an undeclared
// field is a defect, not an extension point. Nested payloads owned by another
// module (a T12 insertion report, a descriptor projection) stay open objects
// because that module owns their shape.
inline Json strictOutput(std::initializer_list<std::pair<const char*, Json>> properties = {}) {
    Json s = outputSchema(properties);
    s.set("additionalProperties", false);
    return s;
}

inline Json nullable(const char* type) {
    Json types = Json::array();
    types.push(type);
    types.push("null");
    return Json(types);
}

inline Json objectOutput(std::initializer_list<std::pair<const char*, Json>> properties = {},
                         std::initializer_list<const char*> required = {}) {
    Json s = objectSchema(properties, required);
    return s;
}

inline Json arrayOfSchema(Json items, const char* description) {
    Json j = Json::object();
    j.set("type", "array");
    j.set("description", description);
    j.set("items", std::move(items));
    return j;
}

inline Json plainObject(const char* description) {
    Json j = Json::object();
    j.set("type", "object");
    j.set("description", description);
    return j;
}

// ---------------------------------------------------------------------------
// The tool table (23 frozen names)
// ---------------------------------------------------------------------------
inline Json wireSamples() {
    auto points = arrayOfSchema(objectSchema({{"x",prop("number","World X in mils")},
                                             {"y",prop("number","World Y in mils")}},{"x","y"}),
                                "Intermediate stroke samples in order. Endpoints come from the two pins.");
    points.set("minItems",1);
    points.set("maxItems",2048);
    return points;
}

inline Json wireStyleChoice() {
    return enumProp("string","Auto follows the last wire on the starting pin in this view. Probes, instruments and VEP pins start freehand. Other pins start routed. "
                     "Stroke samples imply freehand and require one explicit non-PCB view.",{"auto","freehand","routed"});
}

inline const std::vector<ToolSpec>& toolSpecs() {
    static const std::vector<ToolSpec> specs = [] {
        std::vector<ToolSpec> t;
        auto add = [&](const char* name, const char* description, Json input, Json output, unsigned effects) {
            t.push_back(ToolSpec{name, description, std::move(input), std::move(output), ToolTraits{effects}});
        };

        const Json partRef = stringOrInteger("Part label (e.g. \"R1\") or numeric id");
        const Json pinRef =
            stringOrInteger("Pin id or name (e.g. \"anode\", \"GPIO2\", \"D13\", \"pin0\"); see get_part_info");

        add("list_parts",
            "Search the parts library (resistors, LEDs, ICs, Arduino/ESP32/Raspberry Pi boards, sensors, displays, breadboards…). "
            "Use a returned type with get_part_info for pins, then add_part for placement.",
            objectSchema({{"query", prop("string", "Words to match in the title or type, e.g. \"esp32\", \"74hc595\", \"led\"")},
                          {"category", prop("string", "Optional category, e.g. Microcontroller, Logic, Sensors")}}),
            outputSchema({{"parts", prop("array", "Matching part types")},
                          {"categories", prop("array", "Categories (only for an empty query)")},
                          {"note", prop("string", "Present when the result was truncated")}}),
            kNoEffects);

        add("get_part_info", "Pins, properties (with allowed values) and simulation behaviour of a part type.",
            objectSchema({{"type", prop("string", "Part type id from list_parts")},
                          {"properties", freeObject("Optional property values, e.g. {\"pins\":\"16\"}")}},
                         {"type"}),
            outputSchema({{"type", prop("string", "Part type id")},
                          {"title", prop("string", "Display name")},
                          {"category", prop("string", "Category")},
                          {"description", prop("string", "Description")},
                          {"properties", prop("object", "Effective properties")},
                          {"propertyDefinitions", prop("array", "Editable property metadata")},
                          {"pins", Json::object()},
                          {"simulation", prop("string", "Simulation model, or \"none (pinout only)\"")},
                          {"datasheet", prop("string", "Datasheet reference, when present")},
                          {"tags", prop("array", "Search tags, when present")},
                          {"silkscreen", prop("string", "Silkscreen label, when present")},
                          {"custom", prop("boolean", "True for a user-installed model")}}),
            kNoEffects);

        add("list_part_models",
            "List part models: the built-in library plus the models installed from .dezpart files. Returns the id, name, "
            "category, pin count and source of each one. Use get_part_model for the full definition.",
            objectSchema({{"query", prop("string", "Words to match in the name, id, category or tags")},
                          {"scope", enumProp("string", "all (default), builtin or custom", {"all", "builtin", "custom"})}}),
            outputSchema({{"models", prop("array", "Matching models")}, {"count", prop("integer", "Number of models")}}),
            kNoEffects);

        add("get_part_model",
            "The full model of one part: metadata (name, category, datasheet, tags, author), pins with their position in every "
            "view, internal connections (buses), the drawing primitives and the simulation definition. This is the document "
            "export_part_model writes and import_part_model accepts.",
            objectSchema({{"type", prop("string", "Part type id from list_part_models")}}, {"type"}),
            outputSchema({{"format", prop("string", "designElectronics-part")},
                          {"version", prop("integer", "Descriptor version")},
                          {"meta", prop("object", "Part metadata")},
                          {"part", prop("object", "Part definition")},
                          {"block", prop("string", "Datasheet block source, when the model came from one")}}),
            kNoEffects);

        add("import_part_model",
            "Import a part model: a file (path), a model document (json), or one datasheet block in the parts/*.txt format "
            "(`block`, e.g. \"[74HC03]\\ntitle = Quad NAND\\npackage = DIP-14\\npins = 1A 1B 1Y …\"). The model is validated, "
            "written to the user library and registered, so list_parts and add_part can use it immediately. A type that "
            "collides with a built-in part needs \"replaces\": true in its meta.",
            objectSchema({{"path", prop("string", "File to read (.dezpart or .json)")},
                          {"json", freeObject("Model document, as returned by get_part_model")},
                          {"block", prop("string", "One [PART] datasheet block")},
                          {"overwrite", prop("boolean", "Replace the installed model of the same type")}}),
            outputSchema({{"ok", prop("boolean", "True when the model was installed")},
                          {"type", prop("string", "Installed type id")},
                          {"name", prop("string", "Display name")},
                          {"pins", prop("integer", "Pin count")},
                          {"file", prop("string", "Installed .dezpart path")},
                          {"warnings", prop("array", "Non-fatal findings")},
                          {"hint", prop("string", "How to use the model")}}),
            kLibraryWrite | kFilesystemWrite);

        add("export_part_model",
            "Write a part model to a .dezpart file (without a path the JSON is returned inline). Works for built-in parts too, "
            "which is the easiest way to start a custom model from an existing one.",
            objectSchema({{"type", prop("string", "Part type id from list_part_models")},
                          {"path", prop("string", "Output file; omit to get the JSON inline")}},
                         {"type"}),
            outputSchema({{"format", prop("string", "designElectronics-part, when returned inline")},
                          {"meta", prop("object", "Part metadata, when returned inline")},
                          {"part", prop("object", "Part definition, when returned inline")},
                          {"ok", prop("boolean", "True when a file was written")},
                          {"path", prop("string", "Written file")},
                          {"type", prop("string", "Part type id")}}),
            kFilesystemWrite);

        add("delete_part_model", "Delete a user model from the library. Built-in parts can't be deleted.",
            objectSchema({{"type", prop("string", "Part type id")}}, {"type"}),
            outputSchema({{"ok", prop("boolean", "True when the model was removed")},
                          {"removed", prop("string", "Removed type id")}}),
            kLibraryWrite | kFilesystemWrite);

        add("new_design", "Start a new, empty design (discards the in-memory design).",
            objectSchema({{"title", prop("string", "Design title")}, {"notes", prop("string", "Project description")}}),
            outputSchema({{"ok", prop("boolean", "True")}, {"hint", prop("string", "Suggested next steps")}}),
            kDocumentWrite | kTargetReplace);

        add("open_design", "Open a project file (.pvt, or a .dez file from 0.x).",
            objectSchema({{"path", prop("string", "Path to a .pvt or legacy .dez project file")}}, {"path"}),
            outputSchema({{"title", prop("string", "Design title")},
                          {"parts", prop("array", "Parts in the design")},
                          {"wires", prop("array", "Wires in the design")},
                          {"nets", prop("array", "Named nets")},
                          {"specs", prop("array", "Stored requirements, when present")},
                          {"routing", prop("object", "Per-view routing status")},
                          {"path", prop("string", "Opened file")}}),
            kDocumentWrite | kTargetReplace);

        add("load_example",
            "Load a built-in example (LED with battery, Arduino LED, 555 blinker, ESP32 blink, Raspberry Pi LED, …).",
            objectSchema({{"name", stringOrInteger("Example title or index; omit to list examples")}}),
            outputSchema({{"examples", prop("array", "Example titles, when listing")},
                          {"title", prop("string", "Loaded design title")},
                          {"parts", prop("array", "Parts in the design")},
                          {"wires", prop("array", "Wires in the design")},
                          {"nets", prop("array", "Named nets")},
                          {"specs", prop("array", "Stored requirements, when present")},
                          {"routing", prop("object", "Per-view routing status")}}),
            kDocumentWrite | kTargetReplace);

        add("save_design",
            "Save the design as a .pvt file (open it in the ProtoVirtuo app on any device; a .dez path is still accepted). Every save is also kept as a version "
            "in the app's Version History.",
            objectSchema({{"path", prop("string", "Output path ending in .pvt (or .dez); defaults to the last opened/saved path")},
                          {"message", prop("string", "Optional note for this version, e.g. \"Added status LED\"")}}),
            outputSchema({{"saved", prop("string", "Written file")},
                          {"version", prop("integer", "History version number")},
                          {"changes", prop("string", "Summary of what changed")}}),
            kFilesystemWrite);

        add("get_design",
            "Identify project and parts. Full view includes nets, wiring and routing. Use check_specs for requirements or look for live images.",
            objectSchema({{"summary", prop("boolean", "Only target, part IDs/labels/types and counts (default false)")}}),
            outputSchema({{"title", prop("string", "Design title")},
                          {"summary", prop("object", "Wire and spec counts in summary mode")},
                          {"notes", prop("string", "Project notes")},
                          {"path", prop("string", "Bound file, when saved")},
                          {"standalone", prop("boolean", "True for this server's own design")},
                          {"note", prop("string", "What the session is attached to")},
                          {"parts", prop("array", "Parts in the design")},
                          {"wires", prop("array", "Wires in the design")},
                          {"nets", prop("array", "Named nets")},
                          {"specs", prop("array", "Stored requirements, when present")},
                          {"routing", prop("object", "Per-view routing status")}}),
            kNoEffects);

        add("add_part",
            "Add a part. Without positions it is placed in free space in every view. Returns its label and pins. "
            "Coordinates are mils (1/1000 inch); breadboard holes are 100 mil apart.",
            objectSchema({{"type", prop("string", "Part type id from list_parts")},
                          {"properties", freeObject("Property overrides, e.g. {\"resistance\":\"220Ω\"} or {\"color\":\"Red\"}")},
                          {"label", prop("string", "Optional label (default R1, LED1, U1…)")},
                          {"x", prop("number", "Optional x for all views")},
                          {"y", prop("number", "Optional y for all views")}},
                         {"type"}),
            outputSchema({{"id", prop("integer", "Part id")},
                          {"label", prop("string", "Part label")},
                          {"type", prop("string", "Part type id")},
                          {"title", prop("string", "Display name")},
                          {"properties", prop("object", "Effective properties")},
                          {"position", prop("object", "Placement per view")},
                          {"pins", prop("array", "Pin list")}}),
            kDocumentWrite);

        add("set_part_properties",
            "Change properties of a part (value, colour, Pin outputs of a dev board, …) and/or its label. For a microcontroller board, "
            "properties.code sets its program (Arduino C++ sketch) which runs in the simulator.",
            objectSchema({{"part", partRef}, {"properties", freeObject("Properties to set")},
                          {"label", prop("string", "New label")},
                          {"hidden_in", uniqueStringArray("Views to hide the part in (visual only), e.g. [\"breadboard\"]; [] shows it everywhere")},
                          {"locked", prop("boolean", "Lock so it can't be moved or deleted in the editor")}},
                         {"part"}),
            outputSchema({{"id", prop("integer", "Part id")},
                          {"label", prop("string", "Part label")},
                          {"type", prop("string", "Part type id")},
                          {"properties", prop("object", "Effective properties")},
                          {"position", prop("object", "Placement per view")},
                          {"hiddenIn", prop("array", "Views the part is hidden in")},
                          {"locked", prop("boolean", "Part is locked")}}),
            kDocumentWrite);

        add("move_part", "Move/rotate a part in one view.",
            objectSchema({{"part", partRef},
                          {"view", prop("string", "breadboard, schematic or pcb")},
                          {"x", prop("number", "x in mils")},
                          {"y", prop("number", "y in mils")},
                          {"rotation", prop("number", "0, 90, 180 or 270 (clockwise)")},
                          {"flip", prop("boolean", "Mirror horizontally")}},
                         {"part", "view"}),
            outputSchema({{"id", prop("integer", "Part id")},
                          {"label", prop("string", "Part label")},
                          {"type", prop("string", "Part type id")},
                          {"position", prop("object", "Placement per view")}}),
            kDocumentWrite);

        add("place_on_breadboard",
            "Preview with analyze_placement first. Plug a part into a breadboard: moves it in the breadboard view so the given pin sits in the given hole. Holes are a1…j30 "
            "(columns 1–30 on a half+ board; a–e and f–j are connected columns), power rails tp1/tn1 (top +/−) and bp1/bn1 (bottom +/−). "
            "The part's other pins land in the holes they line up with and connect automatically.",
            objectSchema({{"part", partRef}, {"pin", pinRef}, {"breadboard", partRef},
                          {"hole", prop("string", "Hole id, e.g. \"e10\" or \"tp3\"")},
                          {"rotation", prop("number", "Optional 0, 90, 180 or 270 rotation applied first")}},
                         {"part", "pin", "breadboard", "hole"}),
            outputSchema({{"part", prop("string", "Placed part label")},
                          {"pins", prop("object", "Where each pin landed")},
                          {"warnings", prop("array", "Shorts and off-board pins")}}),
            kDocumentWrite);

        add("remove_part", "Delete a part.", objectSchema({{"part", partRef}}, {"part"}),
            outputSchema({{"removed", prop("string", "Removed part label")}}), kDocumentWrite);

        Json pair = arrayOf("string", "Two endpoints, e.g. [\"R1.pin1\", \"LED1.anode\"]");
        pair.set("minItems", 2);
        pair.set("maxItems", 2);
        Json wires = arrayOfSchema(pair, "Pairs of part.pin strings. All pairs must be valid.");
        wires.set("minItems", 1);
        wires.set("maxItems", 256);
        const Json views = uniqueStringArray("Any of breadboard, schematic, pcb");
        const Json color = prop("string", "Breadboard wire colour, e.g. #dc3232");
        Json connect = objectSchema({{"from_part", partRef}, {"from_pin", pinRef}, {"to_part", partRef},
                                     {"to_pin", pinRef}, {"wires", wires}, {"views", views}, {"color", color},
                                     {"style", wireStyleChoice()}, {"points",wireSamples()}});
        // Keep all fields discoverable at the top level. A batch cannot also supply single-wire endpoints.
        Json batch = Json::object();
        Json required = Json::array();
        required.push("wires");
        batch.set("required", required);
        connect.set("if", batch);
        connect.set("then", objectSchema({{"wires", wires}, {"views", views}, {"color", color}, {"style",wireStyleChoice()}}));
        Json single = Json::object();
        Json endpoints = Json::array();
        for (auto key : {"from_part", "from_pin", "to_part", "to_pin"}) endpoints.push(key);
        single.set("required", endpoints);
        connect.set("else", single);
        Json resultTypes = Json::array();
        resultTypes.push("string");
        resultTypes.push("array");
        Json connected = propOf(resultTypes, "Single pin pair, or ordered list of pairs with final net names for a batch");
        connected.set("items", prop("string", "Connected pin pair and net"));
        add("connect",
            "Connect two pins with from_part, from_pin, to_part and to_pin, or supply wires as 1–256 pairs of "
            "part.pin strings for one atomic edit. Shared views and color apply to every pair. Defaults to "
            "breadboard, plus schematic in multi-view projects (use autoroute for PCB traces).",
            connect, outputSchema({{"connected", connected}, {"net", prop("string", "Net name for a single wire")}}),
            kDocumentWrite);

        add("remove_wire", "Delete a wire by id (see get_design wires).",
            objectSchema({{"wire", prop("integer", "Wire id")}}, {"wire"}),
            outputSchema({{"removed", prop("integer", "Removed wire id")}}), kDocumentWrite);

        add("simulate",
            "Snapshot of LEDs, meters, motors, buzzers, damage, warnings, voltages and Serial/errors. For blink, PWM or waveforms use measure. "
            "Set board properties via set_part_properties: outputs (GPIO2=BLINK:500, D9=PWM:30) or code (Arduino sketch).",
            objectSchema({{"seconds", prop("number", "Simulated time (default 0.5 s)")},
                          {"pressed", arrayOf("string", "Labels of pushbuttons held down during the run")}}),
            outputSchema({{"status", prop("string", "Simulator status")},
                          {"simulatedSeconds", prop("number", "Simulated time")},
                          {"ledBrightness", prop("object", "Brightness per LED")},
                          {"displays", prop("object", "Display segments / OLED content")},
                          {"meters", prop("object", "Multimeter readings")},
                          {"activity", prop("object", "Motor/buzzer activity")},
                          {"damaged", prop("array", "Damaged part labels")},
                          {"warnings", prop("array", "Electrical warnings")},
                          {"netVoltages", prop("object", "Voltages by simulated net. Breadboard results also include unambiguous schematic symbol aliases for matching device pins. Generated N numbers can differ from get_design.")},
                          {"serialOutput", prop("object", "Serial text per board")},
                          {"programs", prop("object", "Program run state per board")}}),
            kLongCompute);

        add("autoroute", "Route all PCB connections (two layers with vias). Fit the board first. Verify with run_drc and get_design routing.pcb.unrouted.",
            objectSchema({}),
            outputSchema({{"routed", prop("integer", "Connections routed")},
                          {"failed", prop("integer", "Connections that could not be routed")},
                          {"message", prop("string", "Human-readable summary")}}),
            kDocumentWrite | kLongCompute);

        add("run_drc", "Design rules check of the PCB: clearances, parts off the board, overlaps.",
            objectSchema({}),
            outputSchema({{"issues", prop("array", "DRC findings")}, {"ok", prop("boolean", "True when the board is clean")}}),
            kLongCompute);

        add("export",
            "Export the design. Formats: gerber (zip for PCB fabs; needs path), svg (view), bom (CSV), netlist (XML), spice. "
            "Without a path, text formats are returned inline.",
            objectSchema({{"format", prop("string", "gerber, svg, bom, netlist or spice")},
                          {"path", prop("string", "Output file")},
                          {"view", prop("string", "For svg: breadboard, schematic or pcb")}},
                         {"format"}),
            outputSchema({{"saved", prop("string", "Written file")},
                          {"message", prop("string", "Export note")},
                          {"content", prop("string", "Inline export text when no path was given")}}),
            kFilesystemWrite | kLongCompute);

        // Ported from upstream designElectronics (6dd6f19): agents could only see one
        // `simulate` snapshot, so "does the LED blink, and how fast?" was unanswerable.
        add("measure",
            "Watch signals over time, like an oscilloscope. Simulates `seconds` after a short start-up and returns for each signal "
            "its min/max/mean, frequency_hz and duty when it oscillates, and a waveform sparkline. Signals: a part label for its "
            "output (\"LED1\" brightness, a motor/buzzer's activity), a pin for its net voltage (\"U1.OUT\", \"D1.anode\") or a net "
            "name. Use it to verify timing (blink rates, PWM) instead of guessing from one simulate snapshot.",
            objectSchema({{"signals", arrayOf("string", "Signals to watch, e.g. [\"LED1\", \"U1.OUT\", \"C1.plus\"]")},
                          {"seconds", prop("number", "How long to watch (default 2, max 30)")},
                          {"settle", prop("number", "Start-up time ignored first (default 0.5)")},
                          {"pressed", arrayOf("string", "Buttons held down during the run")}},
                         {"signals"}),
            outputSchema({{"watched_seconds", prop("number", "Simulated seconds traced")},
                          {"signals", prop("object", "Per signal: unit, min, max, mean, frequency_hz, duty, waveform")},
                          {"damaged", prop("array", "Damaged part labels")},
                          {"warnings", prop("array", "Electrical warnings")}}),
            kLongCompute);

        // Ported from upstream designElectronics (6dc6582): the agent can see the view it
        // is editing, so "the LED sits on the wrong pin" is answerable without coordinates.
        add("look",
            "See a view as a PNG picture with the part labels drawn in, the way the user sees it. Works when the server is "
            "attached to the running app (the AI tab, or --mcp while the app is open); a standalone server has no window to "
            "draw, so it says so instead. Use it after wiring or moving parts to check the result.",
            objectSchema({{"view", enumProp("string", "View to draw (default breadboard)", {"breadboard", "schematic", "pcb"})}},
                         {}),
            outputSchema({{"view", prop("string", "View drawn")},
                          {"image", prop("string", "The picture travels as an image content block")},
                          {"bytes", prop("integer", "PNG size in bytes")}}),
            kNoEffects);
        // Living specs (upstream 6dd6f19 / e768690): requirements saved in the design,
        // checked against the simulator and re-checked by the app on every edit.
        add("add_spec",
            "Add a living spec: a requirement the design must keep meeting, saved in the design and checked by the simulator. "
            "It is checked right away (pass/FAIL with the measured value) and re-checked by the app whenever the circuit "
            "changes. Write the spec for what the user asked for before or while building, then iterate until it passes. "
            "Checks: frequency (Hz), duty (a fraction 0–1), mean, range (every sample inside min–max), swing "
            "(max - min at least min), no_damage (no part overloaded; signal ignored).",
            objectSchema({{"signal", prop("string", "\"LED1\", \"U1.OUT\" or a net name; ignored for no_damage")},
                          {"check", enumProp("string", "What to check", {"frequency", "duty", "mean", "range", "swing", "no_damage"})},
                          {"min", prop("number", "Lower limit")},
                          {"max", prop("number", "Upper limit (omit for 'at least min')")},
                          {"note", prop("string", "What the user asked for, in their words")}},
                         {"check"}),
            outputSchema({{"added", prop("string", "The spec, described")},
                          {"specs", prop("array", "Every spec in the design")}}),
            kDocumentWrite | kLongCompute);

        add("remove_spec", "Remove a living spec by its index (see check_specs or get_design).",
            objectSchema({{"index", prop("integer", "Spec index, from 0")}}, {"index"}),
            outputSchema({{"removed", prop("integer", "Removed spec index")},
                          {"specs", prop("array", "Remaining specs")}}),
            kDocumentWrite);

        add("check_specs",
            "Check every living spec of the design against the simulator: pass/FAIL, the measured value and a waveform per "
            "spec, plus a summary. Use it after changing values or wiring to see whether the design still does what was asked.",
            objectSchema({{"tolerances", prop("boolean", "Also scan grouped R, C and DC supply tolerances (up to 13 "
                                              "cases including nominal). Each group moves together. Default false.")}}),
            outputSchema({{"summary", prop("string", "How many specs pass at nominal values")},
                          {"specs", prop("array", "Per spec: description, pass, measured, waveform and optional tolerance "
                                         "with holds, range, first failure and measurement errors")},
                          {"note", prop("string", "Empty design hint or limits of the tolerance scan")}}),
            kLongCompute);

        add("tidy_wires",
            "Re-route attached wires in one view as right-angle runs, preserving connectivity. Skips hand-bent wires "
            "unless include_manual is true. A change is one undo step.",
            objectSchema({{"view", prop("string", "breadboard (default), schematic or pcb")},
                          {"include_manual", prop("boolean", "Also replace manually placed bends (default false)")}}),
            outputSchema({{"tidied", prop("integer", "Wires for which the router found a path")},
                          {"wires_in_view", prop("integer", "Total wires in the requested view")},
                          {"note", prop("string", "Why some wires were left alone")}}),
            kDocumentWrite | kLongCompute);

        return t;
    }();
    return specs;
}

// ---------------------------------------------------------------------------
// T14B: the resource, bundle and transaction tool surface
// ---------------------------------------------------------------------------
//
// These are the MCP entries for the template/component library, both bundle
// kinds, library settings, placement analysis and receipt-targeted undo/redo.
// They are declared in the same single ToolSpec table so `tools/list`, runtime
// argument validation, output schemas and effect traits cannot drift apart. The
// frozen 23 names above are untouched: this table is appended after them.
//
// Tools that need the transactional library (T05/T11) are compiled out of hosts
// that do not build the native storage backend, so `tools/list` never advertises
// an entry point the build cannot honour.
inline const std::vector<ToolSpec>& resourceToolSpecs() {
    static const std::vector<ToolSpec> specs = [] {
        std::vector<ToolSpec> t;
        auto add = [&](const char* name, const char* description, Json input, Json output, unsigned effects) {
            t.push_back(ToolSpec{name, description, std::move(input), std::move(output), ToolTraits{effects}});
        };
        const Json refSchema = objectSchema(
            {{"kind", enumProp("string", "template, component, catalog_bundle or assembly_bundle",
                               {"template", "component", "catalog_bundle", "assembly_bundle"})},
             {"id", prop("string", "logical resource id")},
             {"content_hash", prop("string", "64-character lowercase SHA-256 of the canonical descriptor")},
             {"variant", prop("string", "variant id; \"default\" when the descriptor carries none")}},
            {"kind", "id", "content_hash", "variant"});
        [[maybe_unused]] auto refs = [&](const char* description) {
            return arrayOfSchema(refSchema, description);
        };
        [[maybe_unused]] const Json sourceSchema = objectSchema(
            {{"inline", prop("string", "the exact resource bytes (UTF-8 JSON), at most 16 MiB")},
             {"path", prop("string", "path of the resource file; re-read under the commit lock")}});
        const Json locatorSchema = objectSchema(
            {{"scope", objectSchema({{"domain", enumProp("string", "structural scope domain", {"document"})},
                                     {"instance_id", prop("string", "server instance that produced the receipt")},
                                     {"document_uid", prop("string", "document uid of the receipt epoch")},
                                     {"epoch", prop("string", "document epoch of the receipt")}},
                                    {"domain", "instance_id", "document_uid", "epoch"})},
             {"operation_id", prop("string", "the operation id of the transaction")}},
            {"scope", "operation_id"});
        [[maybe_unused]] const Json decisionSchema =
            enumProp("string", "conflict decision", {"keep_existing", "install_inactive", "set_active", "copy_as_new",
                                                     "reject"});
        [[maybe_unused]] const Json resolutionsSchema = arrayOfSchema(
            objectSchema({{"ref", refSchema},
                          {"decision", decisionSchema},
                          {"active_before", refSchema},
                          {"copy_id", prop("string", "logical id for copy_as_new")}},
                         {"ref", "decision"}),
            "Explicit conflict decisions for the exact incoming refs");
        const Json libraryStampSchema = objectSchema(
            {{"data_root_id", prop("string", "durable data-root identity of the store")},
             {"revision", prop("number", "business library revision (the CAS precondition)")},
             {"generation", prop("number", "storage generation that published this view")}},
            {"data_root_id", "revision", "generation"});
        const Json issueSchema = objectSchema(
            {{"ok", prop("boolean", "no error-severity issue")},
             {"error_count", prop("number", "error-severity issue count")},
             {"total_issues", prop("number", "every issue, including the truncated tail")},
             {"issues", arrayOf("object", "Bounded issue page (20 rows by default)")},
             {"next_cursor", prop("string", "present when the issue page was truncated")}},
            {"ok", "error_count", "total_issues", "issues"});
        const Json receiptSchema = objectSchema(
            {{"receipt_version", prop("number", "1")},
             {"locator", plainObject("the exact {scope,operation_id} pair")},
             {"request_digest", nullable("string")},
             {"state", prop("string", "committed, unchanged, failed, cancelled or unknown")},
             {"changed", prop("boolean", "the write changed visible state")},
             {"before_revision", nullable("number")},
             {"after_revision", nullable("number")},
             {"result", plainObject("the typed result payload recorded in the receipt")}},
            {"receipt_version", "locator", "state", "changed"});
        const Json locatorOutSchema = objectSchema(
            {{"scope", plainObject("structural scope: document or library identity")},
             {"operation_id", prop("string", "the caller-owned durable operation id")}},
            {"scope", "operation_id"});

#if defined(PV_NATIVE_STORAGE)
        add("library_list",
            "List the installed resource library with stable pagination: templates, components and both bundle kinds, "
            "each with its exact reference (kind, id, content_hash, variant), origin, palette-active flag and byte size. "
            "Pages default to 50 rows (at most 200); hand back `next_cursor` for the next page. A cursor is bound to the "
            "library revision, so a changed library answers STALE_CURSOR instead of skipping rows.",
            objectSchema({{"kind", enumProp("string", "only one resource kind",
                                            {"template", "component", "catalog_bundle", "assembly_bundle"})},
                          {"source", enumProp("string", "builtin, user or bundle registrations", {"all", "builtin", "user", "bundle"})},
                          {"query", prop("string", "words matched against the id, display name and version")},
                          {"cursor", prop("string", "next_cursor of the previous page")},
                          {"limit", prop("number", "rows per page (default 50, maximum 200)")}}),
            strictOutput({{"items", arrayOf("object", "Page rows")},
                          {"total", prop("number", "rows matching the query")},
                          {"returned", prop("number", "rows in this page")},
                          {"offset", prop("number", "index of the first row in this page")},
                          {"next_cursor", nullable("string")},
                          {"library", libraryStampSchema}}),
            kNoEffects);

        add("library_get",
            "Read one installed resource by its exact reference. The default is the summary; ask for sections "
            "(\"metadata\", \"variant\", \"electrical\", \"assembly\", \"resources\" for the paginated dependency closure, "
            "or \"descriptor\" / full:true for the complete validated descriptor). The summary is derived from the same "
            "descriptor, so summary and full always agree.",
            objectSchema({{"ref", refSchema},
                          {"sections", arrayOfSchema(
                                           enumProp("string", "a section of the descriptor",
                                                    {"summary", "metadata", "variant", "electrical", "assembly",
                                                     "resources", "descriptor"}),
                                           "Any of summary, metadata, variant, electrical, assembly, resources, descriptor")},
                          {"full", prop("boolean", "include the complete descriptor (same as the descriptor section)")},
                          {"cursor", prop("string", "next_cursor of the previous closure page")},
                          {"limit", prop("number", "closure rows per page (default 50, maximum 200)")}},
                         {"ref"}),
            strictOutput({{"ref", refSchema},
                          {"summary", plainObject("exact ref, origin, active flag, name, version, byte size")},
                          {"metadata", plainObject("the descriptor meta object")},
                          {"variant", plainObject("the descriptor variant object")},
                          {"electrical", plainObject("the descriptor electrical object")},
                          {"assembly", plainObject("the assembly payload of an assembly bundle")},
                          {"descriptor", plainObject("the complete validated descriptor projection")},
                          {"resources", plainObject("paginated dependency closure rows")}}),
            kNoEffects);

        add("library_validate",
            "Validate one external resource source (inline bytes or a path) with the same strict decoder and validator a "
            "library import uses, and report its exact reference and closure. Nothing is installed and the library is not "
            "touched. Exactly one source is accepted.",
            objectSchema({{"source", sourceSchema}}, {"source"}),
            strictOutput({{"ok", prop("boolean", "the source is valid")},
                          {"input_digest", prop("string", "SHA-256 of the exact supplied source bytes")},
                          {"ref", refSchema},
                          {"normalized_digest", prop("string", "content_hash of the resolved descriptor")},
                          {"kind", prop("string", "resolved resource kind")},
                          {"closure", refs("ordered verified dependency closure (root excluded)")},
                          {"issues", issueSchema}}),
            kNoEffects);

        add("library_plan_import",
            "Preflight an import against the current library revision: validates the source, resolves conflicts for "
            "same-id/different-hash candidates with their exact inspected refs, and returns a plan_id. Nothing is "
            "installed; pass the plan_id to library_commit_import. The plan is immutable and bound to the library "
            "revision it was prepared on.",
            objectSchema({{"source", sourceSchema},
                          {"expected_library_revision", prop("number", "the library revision this request was prepared on")},
                          {"resolutions", resolutionsSchema},
                          {"category", enumProp("string", "auto detects both bundle kinds; plain always uses T04's plan",
                                                {"auto", "plain"})}},
                         {"source"}),
            strictOutput({{"input_digest", prop("string", "SHA-256 of the exact supplied source bytes")},
                          {"plan_id", prop("string", "the immutable plan id the commit pins")},
                          {"ready", prop("boolean", "no conflicts and a valid plan")},
                          {"category", prop("string", "plain or catalog")},
                          {"ref", refSchema},
                          {"closure", refs("ordered verified dependency closure (root excluded)")},
                          {"reused", refs("exact refs that are already installed")},
                          {"additions", refs("exact refs this plan would install")},
                          {"choices", arrayOf("object", "one row per planned choice with T04's decision")},
                          {"conflicts", arrayOf("object", "unresolved same-id/different-hash conflicts")},
                          {"entries", arrayOf("object", "catalog plan entries")},
                          {"suggestions", arrayOf("object", "non-destructive copy-as-new resolutions")},
                          {"library", libraryStampSchema},
                          {"issues", issueSchema}}),
            kNoEffects);

        add("library_commit_import",
            "Commit a prepared import plan through the one authoritative library index commit. Binds the plan (exact "
            "validated bytes and closure), the operation id and the expected library revision; returns the durable "
            "receipt and library locator. Replaying the same operation id returns the recorded receipt instead of "
            "installing twice.",
            objectSchema({{"plan_id", prop("string", "plan_id from library_plan_import or catalog_bundle_analyze")},
                          {"operation_id", prop("string", "caller-owned durable retry key")},
                          {"expected_library_revision", prop("number", "the library revision the plan was built on")}},
                         {"plan_id", "operation_id"}),
            strictOutput({{"plan_id", prop("string", "the committed plan")},
                          {"operation_id", prop("string", "the durable operation id")},
                          {"receipt", receiptSchema},
                          {"state", prop("string", "committed or unchanged")},
                          {"changed", prop("boolean", "the visible library changed")},
                          {"replayed", prop("boolean", "the durable index already held this operation's receipt")},
                          {"locator", locatorOutSchema},
                          {"ref", refSchema},
                          {"closure", refs("the installed dependency closure")},
                          {"issues", issueSchema}}),
            kLibraryWrite);

        add("library_export",
            "Export one installed resource, or one validated source, as deterministic canonical bytes: the same "
            "reference always produces the same bytes and SHA-256. Small payloads are returned inline; give a path to "
            "write an artifact instead (required above 128 KiB). Catalogs are re-verified against their closure first.",
            objectSchema({{"ref", refSchema},
                          {"source", sourceSchema},
                          {"path", prop("string", "write the bytes to this file instead of returning them inline")}}),
            strictOutput({{"ref", refSchema},
                          {"bytes", prop("number", "payload size")},
                          {"sha256", prop("string", "SHA-256 of the exported bytes")},
                          {"deterministic", prop("boolean", "canonical (RFC 8785) bytes")},
                          {"content", prop("string", "inline payload")},
                          {"artifact", objectOutput({{"path", prop("string", "written file")},
                                                     {"bytes", prop("number", "payload size")},
                                                     {"sha256", prop("string", "SHA-256 of the written bytes")}},
                                                    {"path", "bytes", "sha256"})}}),
            kFilesystemWrite);

        add("library_remove",
            "Remove one installed resource. Protected, shared, palette-active and document-held references are refused "
            "with their exact reason. T05's index commit has no removal entry point, so this tool reports the retention-"
            "safe removal set and the T11 uninstall limitation honestly instead of editing the index or deleting blobs.",
            objectSchema({{"ref", refSchema},
                          {"expected_library_revision", prop("number", "the library revision this request was prepared on")},
                          {"operation_id", prop("string", "the operation id this removal would use")},
                          {"document_refs", refs("exact refs held by open documents; those are never removed")}},
                         {"ref", "operation_id"}),
            strictOutput({{"ref", refSchema},
                          {"operation_id", prop("string", "the requested durable operation id")},
                          {"durable_commit", prop("boolean", "false: no removal commit exists")},
                          {"removable", refs("exact refs that are retention-safe to drop")},
                          {"retained", arrayOf("object", "exact refs kept back with their reason and owners")},
                          {"performed", prop("boolean", "no durable removal was performed")},
                          {"limitation", prop("string", "why the removal could not be committed")},
                          {"owners", refs("installed bundles that own the reference")},
                          {"library", libraryStampSchema},
                          {"issues", issueSchema}}),
            kLibraryWrite);

        add("get_library_settings",
            "Report the transactional library settings and capabilities: data-root identity, library revision, whether "
            "a pending data-root change still needs a restart, the installed board templates with their palette-default "
            "flag, and which library operations this session can perform.",
            objectSchema({}),
            strictOutput({{"library", libraryStampSchema},
                          {"override_active", prop("boolean", "an explicit data-root override is in force (settings are read-only)")},
                          {"settings_available", prop("boolean", "the data-root setting can be persisted")},
                          {"pending_data_root", objectOutput(
                               {{"present", prop("boolean", "a pending data root is stored")},
                                {"restart_required", prop("boolean", "the live root changes only on restart")}},
                               {"present", "restart_required"})},
                          {"capabilities", plainObject("library_write, default_template_selection, pending_data_root")},
                          {"templates", arrayOf("object", "installed board templates with their active flag")},
                          {"palette_defaults", arrayOf("object", "the active (palette default) ref per logical id")},
                          {"issues", issueSchema}}),
            kNoEffects);

        add("set_library_settings",
            "Change library settings: select the palette-default template (an explicit SetActive choice committed "
            "through the normal library transaction, with a durable receipt) and/or request a data-root change. A "
            "data-root change is persisted as pending and needs a restart; the running process keeps its root.",
            objectSchema({{"default_template_ref", refSchema},
                          {"pending_data_root", nullable("string")},
                          {"operation_id", prop("string", "durable retry key for the selection commit")}}),
            strictOutput({{"ok", prop("boolean", "the settings were accepted")},
                          {"changed", prop("boolean", "a durable change was published")},
                          {"receipt", receiptSchema},
                          {"state", prop("string", "committed or unchanged")},
                          {"locator", locatorOutSchema},
                          {"default_template", refSchema},
                          {"pending_data_root", objectOutput(
                               {{"present", prop("boolean", "a pending data root is stored")},
                                {"restart_required", prop("boolean", "the live root changes only on restart")}},
                               {"present", "restart_required"})},
                          {"issues", issueSchema}}),
            kLibraryWrite | kFilesystemWrite);

        add("catalog_bundle_build",
            "Build a self-contained catalog manifest from exact member references: every member must already resolve in "
            "the library, so a missing or invalid member rejects the whole bundle. The result is byte-deterministic "
            "(same members, same bytes and reference) and can be exported or installed.",
            objectSchema({{"id", prop("string", "the catalog logical id")},
                          {"name", prop("string", "display name (never a selector)")},
                          {"version", prop("string", "human version (never a selector)")},
                          {"members", refs("exact template/component references; order is preserved")},
                          {"include_document", prop("boolean", "include the manifest descriptor in the result")},
                          {"include_content", prop("boolean", "include the canonical manifest bytes (small manifests only)")}},
                         {"id", "members"}),
            strictOutput({{"ok", prop("boolean", "the manifest was built")},
                          {"ref", refSchema},
                          {"members", refs("the member rows in manifest order")},
                          {"closure", refs("the exact self-contained closure rows")},
                          {"bytes", prop("number", "canonical manifest size")},
                          {"sha256", prop("string", "SHA-256 of the canonical manifest")},
                          {"deterministic", prop("boolean", "same request gives the same bytes")},
                          {"document", plainObject("the validated manifest descriptor")},
                          {"content", prop("string", "the canonical manifest bytes")}}),
            kNoEffects);

        add("catalog_bundle_analyze",
            "Preview installing a catalog bundle: T04's plan plus the exact-ref conflict analysis of the self-contained "
            "closure. Reports the catalog reference, closure, reused and new refs, unresolved conflicts (with the exact "
            "inspected refs), the planned action per row and copy-as-new suggestions. Nothing is installed; the plan_id "
            "is what catalog_bundle_install commits.",
            objectSchema({{"source", sourceSchema},
                          {"expected_library_revision", prop("number", "the library revision this request was prepared on")},
                          {"resolutions", resolutionsSchema}},
                         {"source"}),
            strictOutput({{"plan_id", prop("string", "the catalog plan id")},
                          {"input_digest", prop("string", "SHA-256 of the exact supplied source bytes")},
                          {"ready", prop("boolean", "installable without further decisions")},
                          {"category", prop("string", "catalog")},
                          {"ref", refSchema},
                          {"closure", refs("exact closure rows")},
                          {"reused", refs("refs already installed")},
                          {"additions", refs("refs this plan would install")},
                          {"conflicts", arrayOf("object", "unresolved conflicts with exact inspected refs")},
                          {"entries", arrayOf("object", "planned action per row")},
                          {"suggestions", arrayOf("object", "non-destructive copy-as-new resolutions")},
                          {"issues", issueSchema},
                          {"library", libraryStampSchema}}),
            kNoEffects);

        add("catalog_bundle_install",
            "Install an analyzed catalog bundle atomically through the library index commit: tier closure, registrations "
            "and selections publish in one generation. Binds the plan id, the operation id and the expected library "
            "revision; a stale revision, an unresolved conflict or an expired plan rejects without a write.",
            objectSchema({{"plan_id", prop("string", "plan_id from catalog_bundle_analyze")},
                          {"operation_id", prop("string", "caller-owned durable retry key")},
                          {"expected_library_revision", prop("number", "the library revision the plan was built on")}},
                         {"plan_id", "operation_id"}),
            strictOutput({{"plan_id", prop("string", "the committed plan")},
                          {"operation_id", prop("string", "the durable operation id")},
                          {"receipt", receiptSchema},
                          {"state", prop("string", "committed or unchanged")},
                          {"changed", prop("boolean", "the visible library changed")},
                          {"replayed", prop("boolean", "the durable index already held this operation's receipt")},
                          {"locator", locatorOutSchema},
                          {"ref", refSchema},
                          {"closure", refs("the installed dependency closure")},
                          {"issues", issueSchema}}),
            kLibraryWrite);

        add("catalog_bundle_export",
            "Export an installed catalog bundle as its exact deterministic bytes. Every closure row must still resolve "
            "to the installed descriptor and the emitted bytes must revalidate to the same reference, otherwise the "
            "export is refused instead of rewriting data.",
            objectSchema({{"ref", refSchema},
                          {"path", prop("string", "write the bytes to this file instead of returning them inline")}},
                         {"ref"}),
            strictOutput({{"ref", refSchema},
                          {"bytes", prop("number", "payload size")},
                          {"sha256", prop("string", "SHA-256 of the exported bytes")},
                          {"deterministic", prop("boolean", "canonical (RFC 8785) bytes")},
                          {"content", prop("string", "inline payload")},
                          {"artifact", objectOutput({{"path", prop("string", "written file")},
                                                     {"bytes", prop("number", "payload size")},
                                                     {"sha256", prop("string", "SHA-256 of the written bytes")}},
                                                    {"path", "bytes", "sha256"})}}),
            kFilesystemWrite);

        add("catalog_bundle_uninstall_plan",
            "Plan the removal of an installed catalog bundle with the retention rules: shared dependencies, document-"
            "held refs, palette selections, standalone registrations and builtins are never queued for removal. This is "
            "a plan only: the T05 commit has no removal entry point, so no durable uninstall is claimed.",
            objectSchema({{"ref", refSchema},
                          {"document_refs", refs("exact refs held by open documents")}},
                         {"ref"}),
            strictOutput({{"ok", prop("boolean", "the plan was computed")},
                          {"ref", refSchema},
                          {"dependencies", refs("every exact dependency the package owns")},
                          {"removable", refs("retention-safe removals")},
                          {"retained", arrayOf("object", "kept refs with reason and owners")},
                          {"expected_library_revision", prop("number", "the CAS precondition the plan was built on")},
                          {"generation", prop("number", "the storage generation the plan inspected")},
                          {"durable_commit", prop("boolean", "false: no removal commit exists")},
                          {"limitation", prop("string", "the store-side removal limitation")}}),
            kNoEffects);
#endif  // PV_NATIVE_STORAGE

        add("assembly_bundle_capture",
            "Capture a document selection into a self-contained assembly bundle: the conductive closure of the selected "
            "objects, the wire chains that join them, the parts the closure requires (previewed explicitly, never "
            "dropped silently) and the boundary connections turned into ports. Never edits the document. Preview the "
            "support it needs with support.policy=require_explicit before committing to a bundle.",
            objectSchema({{"selection", objectSchema({{"parts", arrayOf("integer", "selected part ids")},
                                                      {"wires", arrayOf("integer", "selected wire ids")},
                                                      {"notes", arrayOf("integer", "selected note ids")},
                                                      {"annotations", arrayOf("integer", "selected annotation ids")}})},
                          {"bundle", objectSchema({{"id", prop("string", "the bundle logical id")},
                                                   {"name", prop("string", "display name")},
                                                   {"version", prop("string", "human version")}})},
                          {"support", objectSchema(
                                          {{"policy", enumProp("string", "support handling",
                                                               {"include_required", "require_explicit", "include_all"})},
                                           {"accepted", arrayOf("integer", "part ids explicitly accepted as supports")}})},
                          {"named_nets", objectSchema(
                                             {{"preserve_global", prop("boolean", "keep bundle net names global")}})},
                          {"include_bundle", prop("boolean", "include the validated bundle descriptor")},
                          {"include_manifest", prop("boolean", "include the capture provenance manifest")}}),
            strictOutput({{"command", prop("string", "stable command id")},
                          {"version", prop("number", "command result version")},
                          {"ok", prop("boolean", "the capture produced a bundle")},
                          {"code", prop("string", "stable rejection code")},
                          {"summary", plainObject("included object, scope, support and boundary counts")},
                          {"support", arrayOf("object", "support preview rows with reason and contacts")},
                          {"boundary", arrayOf("object", "every cut connection and how it is represented")},
                          {"bundle", refSchema},
                          {"bundle_bytes", prop("number", "canonical bundle size")},
                          {"capture_digest", prop("string", "content-stable capture manifest digest")},
                          {"document", plainObject("the validated bundle descriptor (inspection view)")},
                          {"bundle_content", prop("string", "the exact canonical bundle bytes (lossless transport form)")},
                          {"manifest", plainObject("capture provenance, selection and summary")},
                          {"manifest_digest", prop("string", "digest of the capture manifest")},
                          {"issues", issueSchema}}),
            kNoEffects);

        add("assembly_bundle_insert",
            "Insert an assembly bundle into the document. The default is a validation-only preview that reports the "
            "exact IDs, port bindings, host contacts and conductor partition an insertion would produce. apply:true "
            "commits exactly one transaction (one checkpoint, one revision) with explicit per-view anchors/rotation/flip "
            "and explicit port bindings; an unintended host contact is refused, not silently shorted. Pass bundle_ref "
            "to use an installed bundle, or bundle for an inline descriptor.",
            objectSchema({{"bundle", plainObject("the complete assembly bundle descriptor")},
                          {"bundle_content", prop("string", "the exact canonical bundle bytes (lossless transport form)")},
                          {"bundle_ref", refSchema},
                          {"views", plainObject("per-view {anchor:[x,y], rotation:0|90|180|270, flip:bool}")},
                          {"port_bindings", arrayOf("object", "explicit external port targets")},
                          {"global_named_nets", enumProp("string", "keep or re-scope bundle-global net names",
                                                         {"keep", "isolate"})},
                          {"preview", prop("boolean", "validation-only preview (the default)")},
                          {"apply", prop("boolean", "commit exactly one document transaction")},
                          {"operation_id", prop("string", "caller-owned retry key for the insertion")}}),
            strictOutput({{"command", prop("string", "stable command id")},
                          {"version", prop("number", "command result version")},
                          {"ok", prop("boolean", "the insertion (or preview) is valid")},
                          {"preview", prop("boolean", "validation-only result")},
                          {"replayed", prop("boolean", "the receipt replayed an already committed insertion")},
                          {"code", prop("string", "stable rejection code")},
                          {"bundle", refSchema},
                          {"assembly_instance", prop("number", "the inserted assembly instance id")},
                          {"inserted", plainObject("inserted objects grouped by kind")},
                          {"objects", arrayOf("object", "every inserted object with its fresh id")},
                          {"port_bindings", arrayOf("object", "port bindings and their host contacts")},
                          {"host_contacts", arrayOf("object", "member contacts with the host document")},
                          {"required_support_contacts", arrayOf("string", "support contacts the insertion needs")},
                          {"warnings", arrayOf("string", "non-fatal insertion notes")},
                          {"partition", plainObject("conductor partition evidence")},
                          {"connection_changes", plainObject("host nets merged by the insertion")},
                          {"revision", plainObject("before/after revision and applied/no-op flags")},
                          {"issues", issueSchema},
                          {"receipt", receiptSchema},
                          {"locator", locatorOutSchema},
                          {"target", plainObject("the document target after the call")}}),
            kDocumentWrite);

        add("undo_transaction",
            "Undo exactly one named transaction, targeting its receipt locator (scope plus operation id) and refusing "
            "when the document moved after it (UNDO_CONFLICT) instead of overwriting newer work. The undo is itself a "
            "document transaction, so the revision stays monotonic and one further redo is available.",
            objectSchema({{"locator", locatorSchema},
                          {"operation_id", prop("string", "retry key for this undo request")}},
                         {"locator"}),
            strictOutput({{"undone", prop("boolean", "the transaction was undone")},
                          {"replayed", prop("boolean", "this undo request already ran")},
                          {"locator", plainObject("the undone transaction locator")},
                          {"before_revision", prop("number", "the revision before the undo")},
                          {"after_revision", prop("number", "the revision the undo published")},
                          {"receipt", receiptSchema}}),
            kDocumentWrite);

        add("redo_transaction",
            "Redo the transaction previously undone by undo_transaction. Requires that the document still sits at the "
            "revision the undo published; any later edit refuses with REDO_CONFLICT. The redo is a new document "
            "transaction, so it publishes a new monotonic revision.",
            objectSchema({{"locator", locatorSchema},
                          {"operation_id", prop("string", "retry key for this redo request")}},
                         {"locator"}),
            strictOutput({{"redone", prop("boolean", "the transaction was redone")},
                          {"replayed", prop("boolean", "this redo request already ran")},
                          {"locator", plainObject("the redone transaction locator")},
                          {"before_revision", prop("number", "the revision before the redo")},
                          {"after_revision", prop("number", "the revision the redo published")}}),
            kDocumentWrite);

        add("analyze_placement",
            "Pure breadboard placement preview for one document part on one breadboard: where every pin lands, which "
            "hole and bus it contacts, whether a socket is ambiguous, occupied or unseated, and which pins would short "
            "through the board. Nothing is moved; the apply path stays place_on_breadboard. Uses exact document ids and "
            "stable pin ids - no label or alias resolution.",
            objectSchema({{"part", prop("integer", "the part to place (document id)")},
                          {"board", prop("integer", "the breadboard (document id)")},
                          {"pin", prop("string", "the anchor pin id of the part")},
                          {"hole", prop("string", "the target hole id of the board")},
                          {"rotation", prop("number", "0, 90, 180 or 270 in world coordinates")},
                          {"flip", prop("boolean", "mirror before rotating")},
                          {"strict", prop("boolean", "require every required pin to seat")},
                          {"required_pins", uniqueStringArray("pin ids that must seat; omit for all pins")}},
                         {"part", "board", "pin", "hole"}),
            strictOutput({{"ok", prop("boolean", "the analysis has no error")},
                          {"can_apply", prop("boolean", "the placement is applicable")},
                          {"error", prop("string", "stable placement error, \"none\" when clean")},
                          {"transform", objectOutput({{"x", prop("number", "x in mils")},
                                                      {"y", prop("number", "y in mils")},
                                                      {"rotation", prop("number", "0/90/180/270")},
                                                      {"flip", prop("boolean", "mirrored")}},
                                                     {"x", "y", "rotation", "flip"})},
                          {"pins", arrayOf("object", "per-pin seating reports")},
                          {"shorts", arrayOf("object", "pins joined through the target board")},
                          {"summary", objectOutput({{"pins", prop("number", "pins analysed")},
                                                    {"seated", prop("number", "pins in a hole")},
                                                    {"unseated", prop("number", "pins in no hole")},
                                                    {"blocked", prop("number", "ambiguous or occupied pins")},
                                                    {"shorts", prop("number", "short groups")}},
                                                   {"pins", "seated", "unseated", "blocked", "shorts"})}}),
            kNoEffects);

        return t;
    }();
    return specs;
}

// The frozen legacy table followed by the T14B surface, in one order.
inline const std::vector<ToolSpec>& allToolSpecs() {
    static const std::vector<ToolSpec> specs = [] {
        std::vector<ToolSpec> all = toolSpecs();
        for (const ToolSpec& spec : resourceToolSpecs()) all.push_back(spec);
        const auto wireStyle = enumProp("string", "Freehand or conventional routed wire", {"freehand","routed"});
        const auto wireId = prop("integer", "Wire id from get_design");
        const auto wire = strictOutput({
            {"id",wireId}, {"view",prop("string","Wire view")}, {"style",wireStyle},
            {"from",prop("string","Source pin or free")}, {"to",prop("string","Destination pin or free")},
            {"pointCount",prop("integer","Number of vertices including endpoints")},
            {"points",arrayOf("object","Actual vertices in mils, each with x and y")}});
        all.push_back({"get_wire","Read the full wire trajectory including both endpoints.",
                       objectSchema({{"wire",wireId}},{"wire"}),wire,{kNoEffects}});
        all.push_back({"set_wire_style",
                       "Convert freehand and routed wires on breadboard or schematic. Endpoints stay fixed. "
                       "Optional intermediate samples redraw a freehand path. PCB traces cannot be converted.",
                       objectSchema({{"wire",wireId},{"style",wireStyle},{"points",wireSamples()}},{"wire","style"}),
                       wire,{kDocumentWrite}});
        const Json part = stringOrInteger("Part id or label from bench_status or get_design");
        all.push_back({"bench_status",
            "Discover project views, breadboards, probes, instrument settings and connector nets. "
            "Adjust settings with set_part_properties. Optionally inspect one board hole, its bus and its net.",
            objectSchema({{"board", part}, {"hole", prop("string", "Hole id e.g. 1u15, P1_1 or J1R. Supply board too.")}}),
            strictOutput({{"mode", prop("string","breadboard or multi_view")}, {"live", prop("boolean","GUI clock")},
                          {"parts", arrayOf("object","Bench devices, settings, controls and contact nets")},
                          {"hole", prop("object","Hole coordinates in mils, internal group and project connections")}}),
            {kNoEffects}});
        all.push_back({"set_project_mode",
            "Enable shared schematic/PCB logic or switch to physical breadboard simulation. Keeps stored wires in all views.",
            objectSchema({{"mode",enumProp("string","Project view and net mode",{"breadboard","multi_view"})}},{"mode"}),
            strictOutput({{"mode",prop("string","Applied project mode")}}), {kDocumentWrite}});
        all.push_back({"attach_probe",
            "Place a test_probe tip on a physical pin or breadboard hole. Wire the returned probe's lead with connect.",
            objectSchema({{"part",part},{"pin",stringOrInteger("Pin id, hole id or 1-based pin number")},
                          {"color",enumProp("string","Probe sleeve",{"Red","Black","Blue","Yellow"})},
                          {"rotation",prop("integer","0, 90, 180 or 270 degrees around tip")}},{"part","pin"}),
            outputSchema({{"id",prop("integer","Probe id")},{"label",prop("string","Probe label")},
                          {"target",prop("string","Contacted part.pin")},{"lead",prop("string","Probe lead pin id")}}),
            {kDocumentWrite}});
        all.push_back({"control_scope",
            "Control Tektronix TBS1052B or SIGLENT SDS824X HD acquisition. Run or single starts simulation. Stop freezes the trace. "
            "Force triggers an armed scope. In standalone mode, use step to advance without rearming. "
            "In a GUI, poll read_scope instead. No settings are changed.",
            objectSchema({{"part",part},{"action",enumProp("string","Acquisition control",{"run","single","stop","force","step"})},
                          {"noisePercent",prop("number","Standalone run/single only. Sets all scopes in this session. RMS percent of one vertical division, 0 (default, off) to 5.")},
                          {"seconds",prop("number","Standalone advance, >0 to 2 seconds. Omit for GUI and stop.")}},{"part","action"}),
            strictOutput({{"part",prop("integer","Scope id")},{"live",prop("boolean","GUI clock")},
                          {"state",prop("string","Acquisition state")},{"advancedSeconds",prop("number","Actual advance")},
                          {"budgetLimited",prop("boolean","Continue with step to reach requested duration")}}),
            {kBenchControl | kLongCompute}});
        all.push_back({"read_scope",
            "Read TBS1052B (CH1–CH2) or SDS824X HD (CH1–CH4) display samples and pre-decimation measurements. Call control_scope first. "
            "Use stop before paging live records. Duplicate x values are peak pairs. A decrease means scan wrap.",
            objectSchema({{"part",part},{"offset",prop("integer","First display point, zero-based")},
                          {"analysis",enumProp("string","Measure includes a 34-type snapshot, optionally gated by cursor1/2. FFT, math and SDS824X HD serial frames use offset and limit. Serial decoding processes the whole trace before paging.",
                              {"Measure","Time","Amplitude","FFT","CH1-CH2","CH2-CH1","CH1+CH2","CH1*CH2",
                               "CH3-CH4","CH4-CH3","CH3+CH4","CH3*CH4","UART","I2C","SPI","CAN","LIN"})},
                          {"second",enumProp("string","SDS source/second = UART RX/TX, I2C SCL/SDA, SPI CLK/MOSI or CAN H/L. Default CH2. Off disables TX, MOSI or CAN L. LIN uses source alone.",
                              {"CH1","CH2","CH3","CH4","Off"})},
                          {"threshold",prop("number","Serial source threshold in volts, default 1.5 (CAN 3)")},
                          {"threshold2",prop("number","Serial second threshold in volts, default 1.5 (CAN 2)")},
                          {"baud",prop("integer","Bit rate, defaults UART 9600, LIN 19200, CAN 500000. Capture at least two points per bit.")},
                          {"bits",prop("integer","UART 5 to 8 bits or SPI 4 to 32 bits, default 8")},
                          {"stop",prop("number","UART stop bits, 1 (default), 1.5 or 2")},
                          {"parity",enumProp("string","UART parity, default None",{"None","Even","Odd","Mark","Space"})},
                          {"idleHigh",prop("boolean","UART idle polarity, default true")},
                          {"msb",prop("boolean","Most significant bit first, default false for UART, true for SPI")},
                          {"miso",enumProp("string","SPI MISO, default Off",{"CH1","CH2","CH3","CH4","Off"})},
                          {"cs",enumProp("string","SPI chip select, default CH3. Omit for Clock Timeout.",{"CH1","CH2","CH3","CH4"})},
                          {"csType",enumProp("string","SPI framing, default Active Low",{"Active Low","Active High","Clock Timeout"})},
                          {"threshold3",prop("number","SPI MISO threshold in volts, default 1.5")},
                          {"threshold4",prop("number","SPI CS threshold in volts, default 1.5")},
                          {"timeout",prop("number","SPI Clock Timeout gap in seconds, default 4.5e-6")},
                          {"falling",prop("boolean","SPI sample on falling edge, default false")},
                          {"includeRW",prop("boolean","I2C only. Append R/W as the low address bit, default false")},
                          {"source",enumProp("string","Analysis channel. Defaults to CH1, or CH3 for explicit CH3/CH4 math. "
                              "CH3 or CH4 selects the second pair for delay, phase and math, including CH1/CH2 math aliases.",
                              {"CH1","CH2","CH3","CH4"})},
                          {"cursor1",prop("number","Time screen fraction or Amplitude volts")},
                          {"cursor2",prop("number","Time screen fraction or Amplitude volts")},
                          {"window",enumProp("string","FFT window",{"Hanning","Flattop","Rectangular"})},
                          {"limit",prop("integer","0 for readings only, default 256, maximum 4096")}},{"part"}),
            strictOutput({{"part",prop("integer","Scope id")},{"live",prop("boolean","GUI clock")},
                          {"channelCount",prop("integer","Physical input channels, 2 or 4")},
                          {"state",prop("string","idle, run, stop or single")},{"trigger",prop("string","Trigger status")},
                          {"noisePercent",prop("number","Recorded RMS noise in percent of one vertical division, 0 if disabled")},
                          {"delaySeconds",prop("number","Horizontal offset of screen center from trigger")},
                          {"averageCount",prop("integer","Completed acquisitions in the average")},
                          {"averageTarget",prop("integer","Acquisitions per average")},
                          {"acquire",prop("string","Sample, Peak Detect or Average")},{"secondsPerDiv",prop("number","Time base")},
                          {"simulatedSeconds",prop("number","Circuit clock")},{"offset",prop("integer","First display point")},
                          {"total",prop("integer","Point count before paging, zero if no record")},
                          {"x",arrayOf("number","Normalized screen positions, 0 to 1")},
                          {"analysis",prop("object","Selected measurements, cursors, math values or FFT dBV bins and binHz. Serial frames have channel, start/end (screen fractions), startSeconds/endSeconds relative to trigger, data bytes and error. I2C adds address, read and ack (address first). SPI reports unsigned words per data channel. CAN and LIN return address (ID), CAN extended/remote/length/crc/ack and LIN checksum. total counts all decoded frames.")},
                          {"channels",prop("object","CH1 through CH2 or CH4. Each record includes volts, voltsPerDiv, minV, maxV, meanV, vpp and optional frequencyHz. SDS also reports visible and positionDiv.")}}),
            {kNoEffects}});
        const auto portId = prop("integer", "Virtual part id from vep list");
        Json bindings = arrayOfSchema(objectSchema({
            {"part", portId},
            {"mode", enumProp("string", "Terminal or common-return network", {"observe","source","line","twoport"})},
            {"resistance_ohm", prop("number", "Required for source or line, 0.001 to 1e9 ohms")}},
            {"part","mode"}), "One binding per virtual component");
        bindings.set("minItems", 1);
        bindings.set("maxItems", 128);
        Json matrix = arrayOf("number", "Passive row-major [Y11,Y12,Y21,Y22] in S");
        matrix.set("minItems", 4);
        matrix.set("maxItems", 4);
        Json inputs = arrayOfSchema(objectSchema({
            {"part", portId}, {"a_V", prop("number", "Line incident wave")},
            {"e_V", prop("number", "Source open-circuit voltage")}, {"y_S", matrix}}, {"part"}),
            "One input per non-observer");
        inputs.set("maxItems", 128);
        all.push_back({"vep",
            "List virtual ports, start with step_s and bindings, step with epoch, tick and inputs, "
            "inspect status or stop with epoch. Positive current enters the port. Edits end the session.",
            objectSchema({{"action", enumProp("string", "Session operation", {"list","start","status","step","pause","resume","stop"})},
                          {"delay_ticks",prop("integer","Optional line delay for display only, maintained by the client")},
                          {"bindings", bindings}, {"step_s", prop("number", "Window in seconds, 1e-9 to 0.01")},
                          {"epoch", prop("string","Session id returned by start")},
                          {"tick", prop("integer","Next window, starting at 0")}, {"inputs", inputs}}, {"action"}),
            strictOutput({{"paused",prop("boolean","Clock paused")},{"active",prop("boolean","Clock bound")}, {"epoch",prop("string","Session id")},
                          {"tick",prop("integer","Next window")}, {"step_s",prop("number","Window in seconds")},
                          {"time_s",prop("number","Committed simulation time")},
                          {"ports",arrayOfSchema(objectOutput({{"part",portId},{"label",prop("string","Part label")},
                              {"kind",prop("string","vep_terminal or vep_twoport")}},{"part","label","kind"}),"Available parts")},
                          {"samples",arrayOfSchema(objectOutput({{"part",portId},{"v_V",prop("number","Port voltage")},
                              {"i_A",prop("number","Current into port")},{"b_V",prop("number","Outgoing wave")},
                              {"v2_V",prop("number","Second voltage")},{"i2_A",prop("number","Second current")}},
                              {"part","v_V"}),"End-of-window readings")}}),
            {kBenchControl | kLongCompute}});
        return all;
    }();
    return specs;
}

inline const ToolSpec* findToolSpec(const std::string& name) {
    // One lookup for the whole surface: the frozen 23 names plus the T14B ones.
    for (const auto& spec : allToolSpecs())
        if (spec.name == name) return &spec;
    return nullptr;
}

// MCP tool annotations, derived from the traits. These are standard descriptor
// fields; effect traits, handlers and legacy markers never enter the descriptor.
inline Json toolAnnotations(const ToolSpec& spec) {
    Json a = Json::object();
    const ToolTraits& t = spec.traits;
    a.set("readOnlyHint", t.readOnly());
    a.set("destructiveHint", !t.readOnly());
    a.set("idempotentHint", t.readOnly());
    a.set("openWorldHint", false);
    return a;
}

// Pure MCP descriptor list: exactly the fields the protocol defines.
inline Json toolDescriptors(bool includeOutput = true) {
    Json tools = Json::array();
    for (const auto& spec : allToolSpecs()) {
        Json j = Json::object();
        j.set("name", spec.name);
        j.set("description", spec.description);
        j.set("inputSchema", spec.inputSchema);
        if (includeOutput) j.set("outputSchema", spec.outputSchema);
        j.set("annotations", toolAnnotations(spec));
        tools.push(j);
    }
    return tools;
}

// ---------------------------------------------------------------------------
// Runtime argument validation
// ---------------------------------------------------------------------------
namespace detail {

inline bool isFiniteNumber(const Json& value) { return value.isNumber() && std::isfinite(value.num()); }

inline bool isIntegerValue(const Json& value) {
    const double n = value.num();
    return value.isNumber() && std::isfinite(n) && n >= static_cast<double>(std::numeric_limits<int>::min()) &&
           n <= static_cast<double>(std::numeric_limits<int>::max()) && std::trunc(n) == n;
}

inline bool matchesType(const Json& value, const std::string& type) {
    if (type == "object") return value.isObject();
    if (type == "array") return value.isArray();
    if (type == "string") return value.isString();
    if (type == "boolean") return value.type() == Json::Bool;
    if (type == "number") return isFiniteNumber(value);
    if (type == "integer") return isIntegerValue(value);
    if (type == "null") return value.isNull();
    return false;
}

inline bool matchesTypeSpec(const Json& value, const Json& type) {
    if (type.isString()) return matchesType(value, type.str());
    if (type.isArray()) {
        for (const auto& item : type.items())
            if (item.isString() && matchesType(value, item.str())) return true;
        return false;
    }
    return true;  // no type constraint
}

inline std::string expectedType(const Json& schema) {
    const Json& type = schema["type"];
    return type.isNull() ? std::string("any") : type.dump();
}

inline std::string joinPath(const std::string& base, const std::string& key) {
    return base.empty() ? key : base + "." + key;
}

inline std::string joinPointer(const std::string& base, const std::string& token) {
    std::string escaped;
    for (char c : token) {
        if (c == '~') escaped += "~0";
        else if (c == '/') escaped += "~1";
        else escaped += c;
    }
    return base + "/" + escaped;
}

inline bool validateValue(const Json& value, const Json& schema, const std::string& argument, const std::string& pointer,
                          SchemaViolation* violation);

inline bool validateObject(const Json& value, const Json& schema, const std::string& argument, const std::string& pointer,
                           SchemaViolation* violation) {
    if (schema.has("if")) {
        const bool matches = validateValue(value, schema["if"], argument, pointer, nullptr);
        if (!validateValue(value, schema[matches ? "then" : "else"], argument, pointer, violation)) return false;
    }
    const Json& properties = schema["properties"];
    // required
    for (const auto& required : schema["required"].items()) {
        if (!required.isString()) continue;
        const std::string key = required.str();
        if (!value.has(key.c_str())) {
            if (violation) {
                violation->argument = joinPath(argument, key);
                violation->pointer = joinPointer(pointer, key);
                violation->message = "missing required argument '" + joinPath(argument, key) + "'";
            }
            return false;
        }
    }
    for (const auto& member : value.members()) {
        const std::string childArgument = joinPath(argument, member.first);
        const std::string childPointer = joinPointer(pointer, member.first);
        const Json& property = properties.get(member.first.c_str());
        if (property.isNull()) {
            const Json& additional = schema["additionalProperties"];
            if (additional.type() == Json::Bool && !additional.boolean()) {
                if (violation) {
                    violation->argument = childArgument;
                    violation->pointer = childPointer;
                    violation->message = "unknown argument '" + childArgument + "'";
                }
                return false;
            }
            continue;
        }
        if (!validateValue(member.second, property, childArgument, childPointer, violation)) return false;
    }
    return true;
}

inline bool validateArray(const Json& value, const Json& schema, const std::string& argument, const std::string& pointer,
                          SchemaViolation* violation) {
    if ((schema.has("minItems") && value.size() < (size_t)schema["minItems"].i()) ||
        (schema.has("maxItems") && value.size() > (size_t)schema["maxItems"].i())) {
        if (violation) {
            violation->argument = argument;
            violation->pointer = pointer;
            violation->message = "invalid number of items in argument '" + argument + "' (expected " +
                schema["minItems"].dump() + " to " + schema["maxItems"].dump() + ")";
        }
        return false;
    }
    const Json& unique = schema["uniqueItems"];
    if (unique.type() == Json::Bool && unique.boolean()) {
        const auto& values = value.items();
        for (size_t i = 0; i < values.size(); ++i)
            for (size_t j = i + 1; j < values.size(); ++j)
                if (values[i].dump() == values[j].dump()) {
                    if (violation) {
                        violation->argument = argument + "[" + std::to_string(j) + "]";
                        violation->pointer = pointer + "/" + std::to_string(j);
                        violation->message = "duplicate item in argument '" + argument + "'";
                    }
                    return false;
                }
    }
    const Json& items = schema["items"];
    if (items.isNull()) return true;
    const auto& values = value.items();
    for (size_t i = 0; i < values.size(); ++i) {
        const std::string childArgument = argument + "[" + std::to_string(i) + "]";
        const std::string childPointer = pointer + "/" + std::to_string(i);
        if (!validateValue(values[i], items, childArgument, childPointer, violation)) return false;
    }
    return true;
}

inline bool validateValue(const Json& value, const Json& schema, const std::string& argument, const std::string& pointer,
                          SchemaViolation* violation) {
    if (!matchesTypeSpec(value, schema["type"])) {
        if (violation) {
            violation->argument = argument;
            violation->pointer = pointer;
            violation->message = "invalid type for argument '" + argument + "' (expected " + expectedType(schema) + ")";
        }
        return false;
    }
    const Json& allowed = schema["enum"];
    if (allowed.isArray() && allowed.size()) {
        bool found = false;
        for (const auto& candidate : allowed.items())
            if (candidate.dump() == value.dump()) { found = true; break; }
        if (!found) {
            if (violation) {
                violation->argument = argument;
                violation->pointer = pointer;
                violation->message = "invalid value for argument '" + argument + "' (expected one of " + allowed.dump() + ")";
            }
            return false;
        }
    }
    if (value.isObject()) return validateObject(value, schema, argument, pointer, violation);
    if (value.isArray()) return validateArray(value, schema, argument, pointer, violation);
    return true;
}

}  // namespace detail

// Validate `arguments` against a tool input schema. `violation` is only written on
// failure. A free-form object (no `properties`) accepts any members.
inline bool validateArguments(const Json& schema, const Json& arguments, SchemaViolation* violation) {
    if (!arguments.isObject()) {
        if (violation) {
            violation->argument.clear();
            violation->pointer.clear();
            violation->message = "arguments must be an object";
        }
        return false;
    }
    return detail::validateValue(arguments, schema, "", "", violation);
}

// Independent output check (tests and diagnostics): does `value` conform to the
// declared output schema? Only the keywords used by the table are enforced.
inline bool validateOutput(const Json& schema, const Json& value, std::string* error = nullptr) {
    SchemaViolation violation;
    if (detail::validateValue(value, schema, "", "", &violation)) return true;
    if (error) *error = violation.message;
    return false;
}

}  // namespace mcp
}  // namespace pv
