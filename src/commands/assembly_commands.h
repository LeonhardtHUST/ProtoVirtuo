// ProtoVirtuo — assembly commands (T12, checkpoint A).
//
// The read-only capture command. It is deliberately the only entry point the
// GUI and MCP share: both hand the semantic arguments to
// runAssemblyCaptureSelection() and render the structured result instead of
// parsing or duplicating the closure logic. Checkpoint B adds insertion as a
// separate document transaction; it is not implemented here.
#pragma once

#include <string>

#include "json.h"
#include "resources/assembly_bundle.h"
#include "resources/resource_types.h"

namespace pv {

inline constexpr char kAssemblyCaptureSelectionCommand[] = "assembly.capture_selection";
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

// Bounded, structured issue page for a command result (default 20 rows, with
// total count and a next cursor when truncated).
Json validationReportJson(const ValidationReport& report, int limit = 20);

}  // namespace pv
