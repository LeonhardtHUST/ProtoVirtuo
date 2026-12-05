// ProtoVirtuo — the single MCP ToolSpec table (T14A).
//
// One declaration per tool: name, description, input schema, output schema and
// effect traits. Everything the protocol layer needs is derived from this table:
// `tools/list` descriptors, runtime argument validation, write/effect annotations
// and the legacy attach policy. Effect traits never appear in the descriptor.
//
// The input schemas are real JSON Schema documents (a bounded subset: type,
// properties, required, additionalProperties, items, enum). `validateArguments`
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
    kLongCompute = 1u << 4,      // simulation, DRC, routing or export prep
};

struct ToolTraits {
    unsigned effects = kNoEffects;

    constexpr bool has(ToolEffect effect) const { return (effects & effect) != 0; }
    constexpr bool readOnly() const {
        return (effects & (kDocumentWrite | kLibraryWrite | kFilesystemWrite | kTargetReplace)) == 0;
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

// ---------------------------------------------------------------------------
// The tool table (23 frozen names)
// ---------------------------------------------------------------------------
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
            "Returns type ids to use with add_part.",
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

        add("open_design", "Open a .dez file.",
            objectSchema({{"path", prop("string", "Path to a .dez file")}}, {"path"}),
            outputSchema({{"title", prop("string", "Design title")},
                          {"parts", prop("array", "Parts in the design")},
                          {"wires", prop("array", "Wires in the design")},
                          {"nets", prop("array", "Named nets")},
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
                          {"routing", prop("object", "Per-view routing status")}}),
            kDocumentWrite | kTargetReplace);

        add("save_design",
            "Save the design as a .dez file (open it in the designElectronics app on any device). Every save is also kept as a version "
            "in the app's Version History.",
            objectSchema({{"path", prop("string", "Output path ending in .dez; defaults to the last opened/saved path")},
                          {"message", prop("string", "Optional note for this version, e.g. \"Added status LED\"")}}),
            outputSchema({{"saved", prop("string", "Written file")},
                          {"version", prop("integer", "History version number")},
                          {"changes", prop("string", "Summary of what changed")}}),
            kFilesystemWrite);

        add("get_design",
            "The current design: parts with labels, properties and positions, nets, and routing status of each view.",
            objectSchema({}),
            outputSchema({{"title", prop("string", "Design title")},
                          {"notes", prop("string", "Project notes")},
                          {"path", prop("string", "Bound file, when saved")},
                          {"standalone", prop("boolean", "True for this server's own design")},
                          {"note", prop("string", "What the session is attached to")},
                          {"parts", prop("array", "Parts in the design")},
                          {"wires", prop("array", "Wires in the design")},
                          {"nets", prop("array", "Named nets")},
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
            "Plug a part into a breadboard: moves it in the breadboard view so the given pin sits in the given hole. Holes are a1…j30 "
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

        add("connect",
            "Connect two pins with a wire. Connections made in any view count in all views; views without a wire show ratsnest "
            "lines. Default views: schematic and breadboard (use autoroute for PCB traces).",
            objectSchema({{"from_part", partRef}, {"from_pin", pinRef}, {"to_part", partRef}, {"to_pin", pinRef},
                          {"views", uniqueStringArray("Any of breadboard, schematic, pcb")},
                          {"color", prop("string", "Breadboard wire colour, e.g. #dc3232")}},
                         {"from_part", "from_pin", "to_part", "to_pin"}),
            outputSchema({{"connected", prop("string", "The connected pin pair")},
                          {"net", prop("string", "Net name after the connection")}}),
            kDocumentWrite);

        add("remove_wire", "Delete a wire by id (see get_design wires).",
            objectSchema({{"wire", prop("integer", "Wire id")}}, {"wire"}),
            outputSchema({{"removed", prop("integer", "Removed wire id")}}), kDocumentWrite);

        add("simulate",
            "Run the real-time circuit simulator. Returns LED brightness (0–1), multimeter readings, motor/buzzer activity, "
            "damaged parts and warnings, and net voltages. Dev boards drive the pins listed in their 'outputs' property "
            "(e.g. GPIO2=BLINK:500, D9=PWM:30), or run their program: set a board's Arduino sketch with set_part_properties "
            "{\"code\": \"void setup(){…} void loop(){…}\"}; Serial output and program errors are returned.",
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
                          {"netVoltages", prop("object", "Voltage per net")},
                          {"serialOutput", prop("object", "Serial text per board")},
                          {"programs", prop("object", "Program run state per board")}}),
            kLongCompute);

        add("autoroute", "Route all PCB connections (two layers with vias). Fit the PCB board around the parts first.",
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

        return t;
    }();
    return specs;
}

inline const ToolSpec* findToolSpec(const std::string& name) {
    for (const auto& spec : toolSpecs())
        if (spec.name == name) return &spec;
    return nullptr;
}

// MCP tool annotations, derived from the traits. These are standard descriptor
// fields; effect traits, handlers and legacy markers never enter the descriptor.
inline Json toolAnnotations(const ToolSpec& spec) {
    Json a = Json::object();
    const ToolTraits& t = spec.traits;
    a.set("readOnlyHint", t.readOnly());
    a.set("destructiveHint", !t.readOnly() && (t.targetReplace() || t.documentWrite() || t.libraryWrite()));
    a.set("idempotentHint", t.readOnly());
    a.set("openWorldHint", false);
    return a;
}

// Pure MCP descriptor list: exactly the fields the protocol defines.
inline Json toolDescriptors() {
    Json tools = Json::array();
    for (const auto& spec : toolSpecs()) {
        Json j = Json::object();
        j.set("name", spec.name);
        j.set("description", spec.description);
        j.set("inputSchema", spec.inputSchema);
        j.set("outputSchema", spec.outputSchema);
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
