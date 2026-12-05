#include "commands/assembly_commands.h"

#include <algorithm>
#include <cstdint>
#include <string>

#include "doc.h"
#include "resources/resource_validation.h"

namespace pv {
namespace {

// Reads an array of positive document object IDs. Returns false (and reports a
// code) for a wrong type, a non-integer, or an out-of-range value.
bool readIdArray(const Json& arguments, const char* field, std::vector<int>& out, ResourceIssues& issues) {
    if (!arguments.has(field)) return true;
    const Json& list = arguments[field];
    if (!list.isArray()) {
        issues.add("ASSEMBLY_ARGUMENT_TYPE", pointerChild("", field), std::string(field) + " must be an array");
        return false;
    }
    for (std::size_t i = 0; i < list.size(); ++i) {
        const Json& value = list[i];
        const auto pointer = pointerChild(pointerChild("", field), i);
        if (!value.exactSafeInteger() || value.num() < 1 || value.num() > Document::kMaxObjectId) {
            issues.add("ASSEMBLY_ARGUMENT_ID", pointer, std::string(field) + " entries must be object IDs");
            return false;
        }
        out.push_back(static_cast<int>(value.num()));
    }
    return true;
}

bool readOptionalString(const Json& object, const char* field, std::string& out, const std::string& pointer,
                        ResourceIssues& issues) {
    if (!object.has(field)) return true;
    if (!object[field].isString()) {
        issues.add("ASSEMBLY_ARGUMENT_TYPE", pointerChild(pointer, field), std::string(field) + " must be a string");
        return false;
    }
    out = object[field].str();
    return true;
}

}  // namespace

Json validationReportJson(const ValidationReport& report, int limit) {
    if (limit < 0) limit = 0;
    Json issues = Json::array();
    std::size_t emitted = 0;
    for (const ValidationIssue& issue : report.issues) {
        if (static_cast<int>(emitted) >= limit) break;
        Json row = Json::object();
        row.set("code", issue.code);
        row.set("severity", issue.severity == Severity::Error ? "error"
                                 : issue.severity == Severity::Warning ? "warning" : "info");
        row.set("pointer", issue.jsonPointer);
        if (!issue.message.empty()) row.set("message", issue.message);
        if (!issue.resourceId.empty()) row.set("resource_id", issue.resourceId);
        if (!issue.pinId.empty()) row.set("pin_id", issue.pinId);
        issues.push(std::move(row));
        ++emitted;
    }
    Json out = Json::object();
    out.set("ok", report.ok());
    out.set("error_count", static_cast<double>(report.errorCount));
    out.set("total_issues", static_cast<double>(report.totalIssues));
    out.set("issues", std::move(issues));
    if (report.nextCursor) out.set("next_cursor", *report.nextCursor);
    return out;
}

bool parseAssemblyCaptureArguments(const Json& arguments, AssemblySelection& selection,
                                   AssemblyCaptureOptions& options, bool& includeBundle,
                                   ResourceIssues& issues) {
    selection = AssemblySelection{};
    options = AssemblyCaptureOptions{};
    includeBundle = false;
    if (!arguments.isObject()) {
        issues.add("ASSEMBLY_ARGUMENT_TYPE", "", "the capture arguments must be an object");
        return false;
    }
    if (arguments.has("selection")) {
        const Json& sel = arguments["selection"];
        if (!sel.isObject()) {
            issues.add("ASSEMBLY_ARGUMENT_TYPE", "/selection", "selection must be an object");
            return false;
        }
        const std::size_t before = issues.report().errorCount;
        const bool parts = readIdArray(sel, "parts", selection.parts, issues);
        const bool wires = readIdArray(sel, "wires", selection.wires, issues);
        const bool notes = readIdArray(sel, "notes", selection.notes, issues);
        const bool annotations = readIdArray(sel, "annotations", selection.annotations, issues);
        if (!parts || !wires || !notes || !annotations) return false;
        if (issues.report().errorCount != before) return false;
    }
    if (arguments.has("bundle")) {
        const Json& bundle = arguments["bundle"];
        if (!bundle.isObject()) {
            issues.add("ASSEMBLY_ARGUMENT_TYPE", "/bundle", "bundle must be an object");
            return false;
        }
        if (!readOptionalString(bundle, "id", options.bundleId, "/bundle", issues)) return false;
        if (!readOptionalString(bundle, "name", options.bundleName, "/bundle", issues)) return false;
        if (!readOptionalString(bundle, "version", options.bundleVersion, "/bundle", issues)) return false;
    }
    if (arguments.has("support")) {
        const Json& support = arguments["support"];
        if (!support.isObject()) {
            issues.add("ASSEMBLY_ARGUMENT_TYPE", "/support", "support must be an object");
            return false;
        }
        if (support.has("policy")) {
            const std::string policy = support["policy"].str();
            if (policy == "include_required")
                options.supportPolicy = AssemblySupportPolicy::IncludeRequired;
            else if (policy == "require_explicit")
                options.supportPolicy = AssemblySupportPolicy::RequireExplicit;
            else if (policy == "include_all")
                options.supportPolicy = AssemblySupportPolicy::IncludeAll;
            else {
                issues.add("ASSEMBLY_ARGUMENT_VALUE", "/support/policy",
                           "policy must be include_required, require_explicit or include_all");
                return false;
            }
        }
        if (!readIdArray(support, "accepted", options.acceptedSupportParts, issues)) return false;
    }
    if (arguments.has("named_nets")) {
        const Json& named = arguments["named_nets"];
        if (!named.isObject()) {
            issues.add("ASSEMBLY_ARGUMENT_TYPE", "/named_nets", "named_nets must be an object");
            return false;
        }
        if (named.has("preserve_global")) {
            if (named["preserve_global"].type() != Json::Bool) {
                issues.add("ASSEMBLY_ARGUMENT_TYPE", "/named_nets/preserve_global", "must be a boolean");
                return false;
            }
            options.preserveGlobalNamedNets = named["preserve_global"].boolean();
        }
    }
    if (arguments.has("include_bundle")) {
        if (arguments["include_bundle"].type() != Json::Bool) {
            issues.add("ASSEMBLY_ARGUMENT_TYPE", "/include_bundle", "must be a boolean");
            return false;
        }
        includeBundle = arguments["include_bundle"].boolean();
    }
    return true;
}

bool runAssemblyCaptureSelection(const Document& document, const Json& arguments,
                                 AssemblyCapture& capture, AssemblyCommandResult& result) {
    result = AssemblyCommandResult{};
    AssemblySelection selection;
    AssemblyCaptureOptions options;
    bool includeBundle = false;
    ResourceIssues parseIssues;
    if (!parseAssemblyCaptureArguments(arguments, selection, options, includeBundle, parseIssues)) {
        result.validation = parseIssues.report();
        result.code = result.validation.issues.empty() ? "ASSEMBLY_ARGUMENT_INVALID"
                                                       : result.validation.issues.front().code;
        result.value = Json::object();
        result.value.set("command", kAssemblyCaptureSelectionCommand);
        result.value.set("ok", false);
        result.value.set("code", result.code);
        result.value.set("issues", validationReportJson(result.validation));
        return false;
    }

    ResourceIssues issues;
    const bool ok = captureAssemblySelection(document, selection, options, capture, issues);
    result.validation = issues.report();
    result.ok = ok;
    if (!ok)
        result.code = result.validation.issues.empty() ? "ASSEMBLY_CAPTURE_REJECTED"
                                                       : result.validation.issues.front().code;

    Json value = Json::object();
    value.set("command", kAssemblyCaptureSelectionCommand);
    value.set("version", kAssemblyCommandVersion);
    value.set("ok", ok);
    if (!ok) value.set("code", result.code);
    if (capture.summary.parts > 0 || capture.summary.wires > 0 || capture.ok) {
        Json summary = Json::object();
        summary.set("parts", capture.summary.parts);
        summary.set("wires", capture.summary.wires);
        summary.set("junctions", capture.summary.junctions);
        summary.set("ports", capture.summary.ports);
        summary.set("notes", capture.summary.notes);
        summary.set("annotations", capture.summary.annotations);
        summary.set("images", capture.summary.images);
        summary.set("scopes", capture.summary.scopes);
        summary.set("conductors", capture.summary.conductors);
        summary.set("support_required", capture.summary.supportRequired);
        summary.set("support_included", capture.summary.supportIncluded);
        summary.set("support_optional", capture.summary.supportOptional);
        summary.set("boundary_ports", capture.summary.boundaryPorts);
        summary.set("named_net_boundaries", capture.summary.namedNetBoundaries);
        value.set("summary", std::move(summary));
    }
    // The support preview is part of a rejection too: the caller must be able to
    // show what would be required instead of silently failing.
    Json support = Json::array();
    for (const AssemblyCaptureSupport& item : capture.support) {
        Json row = Json::object();
        row.set("part_id", item.partId);
        row.set("local_id", item.localId);
        row.set("label", item.label);
        row.set("type", item.type);
        row.set("required", item.required);
        row.set("accepted", item.accepted);
        row.set("reason", item.reason);
        Json contacts = Json::array();
        for (const auto& contact : item.contacts) contacts.push(contact);
        row.set("contacts", std::move(contacts));
        support.push(std::move(row));
    }
    value.set("support", std::move(support));
    Json boundary = Json::array();
    for (const AssemblyCaptureBoundary& item : capture.boundary) {
        Json row = Json::object();
        row.set("kind", item.kind);
        if (!item.portId.empty()) row.set("port", item.portId);
        row.set("name", item.name);
        row.set("anchor", item.anchor);
        row.set("external", item.external);
        boundary.push(std::move(row));
    }
    value.set("boundary", std::move(boundary));
    if (ok) {
        Json ref = definitionRefJson(capture.ref);
        value.set("bundle", std::move(ref));
        value.set("bundle_bytes", static_cast<double>(capture.canonical.size()));
        value.set("capture_digest", capture.manifestDigest);
        if (includeBundle) value.set("document", capture.bundle);
    }
    value.set("issues", validationReportJson(result.validation));
    result.value = std::move(value);
    return ok;
}

}  // namespace pv
