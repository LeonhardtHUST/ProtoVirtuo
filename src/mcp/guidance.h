#pragma once

#include <cstdlib>
#include <set>
#include <string>
#include <string_view>

#include "json.h"

namespace pv::mcp {

// Also used by the desktop providers, including clients that ignore initialize.
inline constexpr char workflow[] =
    "Identify target with get_design (summary:true for orientation). list_parts finds types. get_part_info lists pins. "
    "Before placement use analyze_placement. Use simulate for snapshots, measure for timing/PWM, check_specs for requirements, look for live views. "
    "Use vep to bind virtual ports and step external signals. Use bench_status detail=summary, then part + detail=controls for instrument settings. After autoroute verify run_drc and unrouted nets. Preview imports via library_plan_import or catalog_bundle_analyze. Preview subcircuits with assembly_bundle_insert. "
    "Save/export only on request. Report evidence and uncertainty.";

// Select one concrete suggestion from the actual result, including negative
// results that still have isError=false. Never concatenate project text here.
inline std::string_view suggestion(const std::string& name, const Json& result, bool error, bool live) {
    if (error) {
        const auto& code = result["issues"][size_t(0)]["code"].str();
        if (code == "PART_NOT_FOUND" || code == "STALE_DOCUMENT")
            return "Refresh get_design and confirm the target and current part IDs before retrying.";
        if (code == "NOT_A_SCOPE")
            return "Use bench_status to identify the oscilloscope and its settings before acquisition.";
        if (code == "PIN_NOT_FOUND" || code == "PIN_INVALID")
            return "Use get_part_info for the exact part type and properties to resolve pin IDs.";
        if (name == "measure" && code == "DOMAIN_REJECTED")
            return "Check get_design for part labels and get_part_info for pin IDs. A signal can be a label or label.pin.";
        return {};
    }
    if (name == "get_design" || name == "open_design" || (name == "load_example" && result.has("parts"))) {
        if (result["specs"].size() || result["summary"]["specs"].i() > 0)
            return "check_specs measures stored requirements and reports pass/fail.";
        if (!result["parts"].size())
            return "For a new circuit, list_parts finds type IDs and get_part_info shows pins before add_part.";
        if (result.has("summary")) return "Use full get_design for wiring, properties and routing.";
        bool pcb = false, programmed = false;
        for (const auto& part : result["parts"].items()) {
            pcb |= part["type"].str() == "pcb_board";
            programmed |= !part["code"].str().empty() || !part["properties"]["outputs"].str().empty();
        }
        if (programmed)
            return "Use simulate for board outputs/Serial, measure for timing, blink or duty.";
        if (pcb && result["routing"]["pcb"]["unrouted"].size())
            return "For PCB work, inspect routing.pcb.unrouted separately from run_drc. A clean DRC alone cannot prove connectivity.";
        if (live) return "Use look with view breadboard, schematic or pcb to inspect the open design visually.";
        return "Use simulate for circuit behavior or measure with signals such as label.pin for a voltage trace.";
    }
    if (name == "list_parts") {
        if (!result["parts"].size()) return "Try a shorter type or title in list_parts. library_list searches installed resources.";
        return "get_part_info accepts a returned type ID and optional properties to resolve its exact pinout.";
    }
    if (name == "add_part" && (result["type"].str() == "vep_terminal" || result["type"].str() == "vep_twoport"))
        return "Wire the signal and return pins first. Use vep action list, start, step and stop. Ordinary simulation leaves virtual ports open.";
    if (name == "control_scope") {
        if (result["budgetLimited"].boolean() && !live)
            return "Check advancedSeconds. Continue acquisition with control_scope action step before read_scope if needed.";
        return "Use read_scope limit=0 for readings, payload=analysis for analysis only, or page samples with offset and limit.";
    }
    if (name == "add_part" && result["type"].str() == "sds824xhd")
        return "Wire ch1 through ch4 and gnd. Set trigger to CH1 through CH4 and use scaleN, coupleN, invertN, bwN, "
               "showN and positionN (divisions) for each input N. Use control_scope, then read_scope with source CH1 through CH4.";
    if (name == "add_part" && result["type"].str() == "tbs1052b")
        return "Inspect connections with bench_status. Use control_scope for acquisition and read_scope for channel measurements.";
    if (name == "add_part" && result["type"].str() == "pcb_board")
        return "For PCB layout, move_part positions components in mils. Check the board outline before autoroute, then run_drc.";
    if (name == "add_part" && result.has("id") && result.has("pins"))
        return "For breadboard placement, analyze_placement previews seating and shorts with numeric part and board IDs before place_on_breadboard.";
    if (name == "analyze_placement") {
        if (!result["can_apply"].boolean() || result["shorts"].size() || result["summary"]["unseated"].i())
            return "Inspect pins, shorts and summary. Recheck the intended hole and rotation with analyze_placement before moving anything.";
        return "Preview only. To place, use place_on_breadboard with breadboard set to the board ID and verify the returned pins.";
    }
    if (name == "place_on_breadboard" && result["warnings"].size())
        return "Inspect the reported pins. analyze_placement can test alternative holes without moving the part.";
    if (name == "connect" && result["connected"].isArray())
        return "The batch is one edit. Inspect get_design for connectivity. For layout cleanup, tidy_wires operates on one view at a time.";
    if (name == "connect" || name == "place_on_breadboard" || name == "set_part_properties")
        return "Verify behavior with simulate, timing with measure, or existing requirements with check_specs.";
    if (name == "simulate" || name == "measure") {
        if (result["damaged"].size() || result["warnings"].size())
            return "Review warnings and damaged parts first. Compare get_design wiring with get_part_info pin definitions.";
        if (name == "simulate" && (result.has("ledBrightness") || result.has("activity") || result.has("programs")))
            return "A snapshot cannot establish timing. For blink rate or PWM use measure with signals set to an array of part labels or label.pin references over several cycles.";
        if (name == "simulate" && result["netVoltages"].size())
            return "For time-dependent voltage use measure with a label.pin signal, especially when logical and physical net names differ.";
    }
    if (name == "measure") {
        for (const auto& signal : result["signals"].members())
            if (signal.second.has("oscillating") && !signal.second["oscillating"].boolean())
                return "For a missing frequency, inspect the waveform. If a slow signal is expected, increase measure seconds to cover several cycles (max 30).";
    }
    if (name == "check_specs" && result["specs"].size() && !result["specs"][size_t(0)].has("tolerance"))
        return "If supported, check_specs with tolerances:true scans grouped tolerances. Compare tolerance.holds with nominal pass.";
    if (name == "autoroute")
        return "Use run_drc for clearances and get_design for routing.pcb.unrouted before considering the PCB complete.";
    if (name == "library_validate" && result["ok"].boolean())
        return "Validation did not install anything. library_plan_import checks conflicts and prepares an import plan.";
    if (name == "library_plan_import" || name == "catalog_bundle_analyze") {
        if (!result["ready"].boolean())
            return "Review the plan's issues and candidate references. Resolve conflicts and regenerate the plan before any commit.";
        if (name == "library_plan_import")
            return "Plan only. For a requested install, library_commit_import takes this plan_id and a stable operation_id.";
        return "Analysis only. For a requested install, catalog_bundle_install takes the plan_id and a stable operation_id.";
    }
    if (name == "assembly_bundle_capture" && result["ok"].boolean()) {
        if (!result.has("bundle_content"))
            return "For insertion, repeat assembly_bundle_capture with the same selection and include_bundle:true to obtain bundle_content.";
        return "Use assembly_bundle_insert with bundle_content and apply:false to preview port bindings and contacts.";
    }
    if (name == "assembly_bundle_insert") {
        if (!result["ok"].boolean())
            return "Discard speculative IDs. Review port bindings and contacts, then retry assembly_bundle_insert in preview mode.";
        if (result["preview"].boolean())
            return "Preview IDs are provisional. Only a requested apply:true insertion returns committed objects and a transaction receipt.";
    }
    return {};
}

class ContextHints {
    // Keys are views into the fixed string literals above. Bounded by the rule count.
    std::set<std::string_view> shown;
public:
    void append(Json& content, const std::string& name, const Json& response, bool live) {
        const char* enabled = std::getenv("PV_MCP_HINTS");
        if (enabled && std::string_view(enabled) == "0") return;
        const Json& result = response["structuredContent"];
        bool error = response["isError"].boolean();
        if (!error && (name == "open_design" || name == "new_design" || (name == "load_example" && result.has("parts"))))
            shown.clear();
        if (!result.isObject()) return;
        auto hint = suggestion(name, result, error, live);
        if (hint.empty() || !shown.insert(hint).second) return;
        Json block = Json::object();
        block.set("type", "text");
        block.set("text", "ProtoVirtuo tip: " + std::string(hint));
        content.push(std::move(block));
    }
};

}  // namespace pv::mcp
