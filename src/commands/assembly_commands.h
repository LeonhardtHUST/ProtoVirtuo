// ProtoVirtuo — assembly commands (T12).
//
// The shared entry points for the GUI and MCP: both hand the semantic arguments
// to the command layer and render the structured result instead of parsing or
// duplicating the closure/insertion logic.
//
//   * `runAssemblyCaptureSelection` is the read-only capture command (checkpoint A).
//   * `insertAssembly` is the typed insertion command (checkpoint B): it stages
//     the pure `buildAssemblyInsertion` builder through the T14A CommandService,
//     so one call is exactly one document transaction, one checkpoint/revision
//     bump and one undo step; a rejected insertion leaves the live document
//     byte-identical.
//   * `previewAssemblyInsert` runs the same builder on a private copy and never
//     modifies the document (the validation-only preview).
//   * `runAssemblyInsert` is the GUI/MCP JSON front door: it parses the typed
//     arguments, chooses preview (default) or apply, and returns one structured
//     result with inserted IDs, port bindings, host contacts and warnings.
#pragma once

#include <string>

#include "json.h"
#include "resources/assembly_bundle.h"
#include "resources/resource_types.h"

namespace pv {

inline constexpr char kAssemblyCaptureSelectionCommand[] = "assembly.capture_selection";
inline constexpr char kAssemblyInsertCommand[] = "assembly.insert";
inline constexpr int kAssemblyCommandVersion = 1;

struct AssemblyCommandResult {
    bool ok = false;
    std::string code;             // stable failure code when !ok
    Json value = Json::object();  // structured result (same shape for GUI and MCP)
    ValidationReport validation;
};

// Parses the semantic arguments of the capture command:
//
// {
//   "selection": {"parts":[ids], "wires":[ids], "notes":[ids], "annotations":[ids]},
//   "bundle": {"id": "<logical id>", "name": "...", "version": "..."},
//   "support": {"policy": "include_required"|"require_explicit"|"include_all",
//               "accepted": [part ids]},
//   "named_nets": {"preserve_global": false},
//   "include_bundle": false
// }
//
// IDs are positive document object IDs (1..2147483646). Unknown fields are
// ignored so a newer caller can add hints, but malformed known fields fail with
// a stable code.
bool parseAssemblyCaptureArguments(const Json& arguments, AssemblySelection& selection,
                                   AssemblyCaptureOptions& options, bool& includeBundle,
                                   ResourceIssues& issues);

// Read-only: parses, captures, and builds the structured result. The source
// document is never modified.
bool runAssemblyCaptureSelection(const Document& document, const Json& arguments,
                                 AssemblyCapture& capture, AssemblyCommandResult& result);

// Typed insertion: one CommandService transaction (one checkpoint/undo). The
// bundle is re-validated; the document is untouched on rejection.
bool insertAssembly(Document& document, const AssemblyBundle& bundle, AssemblyInsertOptions options,
                    AssemblyInsertResult& result, ResourceIssues& issues);

// Parses the semantic arguments of the insertion command:
//
// {
//   "bundle": { ...the complete assembly bundle descriptor... },
//   "views": {"breadboard": {"anchor":[x,y], "rotation":0, "flip":false}, ...},
//   "port_bindings": [
//     {"port": "<bundle port local_id>", "view": "breadboard",
//      "host": {"kind":"pin", "part":<id>, "pin":"<pin id>"}},
//     {"port": "...", "view": "schematic",
//      "host": {"kind":"wire_end", "wire":<id>, "end":0|1}}
//   ],
//   "global_named_nets": "keep" | "isolate",
//   "preview": true,          // validation-only; the default
//   "apply": false            // true commits exactly one checkpoint
// }
bool parseAssemblyInsertArguments(const Json& arguments, AssemblyBundle& bundle,
                                  AssemblyInsertOptions& options, bool& apply, ResourceIssues& issues);

// GUI/MCP front door: preview by default, apply only when the caller asked for
// it explicitly. Fills the same structured result either way.
bool runAssemblyInsert(Document& document, const Json& arguments, AssemblyInsertResult& result,
                       AssemblyCommandResult& out);

// Structured result shared by the GUI and MCP (inserted IDs, port bindings,
// host contacts, warnings, partition evidence and revision outcome).
Json assemblyInsertResultJson(const AssemblyInsertResult& result, const ValidationReport& validation,
                              bool preview);

// Bounded, structured issue page for a command result (default 20 rows, with
// total count and a next cursor when truncated).
Json validationReportJson(const ValidationReport& report, int limit = 20);

}  // namespace pv
