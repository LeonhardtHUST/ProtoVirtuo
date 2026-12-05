#include "commands/assembly_commands.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <exception>
#include <string>

#include "commands/command_service.h"
#include "doc.h"
#include "resources/resource_validation.h"

namespace pv {
namespace {

// A domain rejection raised from the staging callback. The CommandService
// exception translator turns it back into the stable insertion code instead of
// flattening it into COMMAND_EXCEPTION.
struct AssemblyInsertReject {
    std::string code;
    std::string pointer;
    std::string message;
};

void copyIssues(const ValidationReport& report, ResourceIssues& issues) {
    for (const ValidationIssue& issue : report.issues) issues.add(issue.code, issue.jsonPointer, issue.message);
}

bool readPositiveInt(const Json& object, const char* field, int& out, const std::string& pointer,
                     ResourceIssues& issues) {
    if (!object.has(field)) return true;
    const Json& value = object[field];
    if (!value.exactSafeInteger() || value.num() < 1 || value.num() > Document::kMaxObjectId) {
        issues.add("ASSEMBLY_ARGUMENT_ID", pointerChild(pointer, field), std::string(field) + " must be an object ID");
        return false;
    }
    out = static_cast<int>(value.num());
    return true;
}

bool readBool(const Json& object, const char* field, bool& out, const std::string& pointer, ResourceIssues& issues) {
    if (!object.has(field)) return true;
    if (object[field].type() != Json::Bool) {
        issues.add("ASSEMBLY_ARGUMENT_TYPE", pointerChild(pointer, field), std::string(field) + " must be a boolean");
        return false;
    }
    out = object[field].boolean();
    return true;
}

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

// ---------------------------------------------------------------------------
// Insertion command (checkpoint B)
// ---------------------------------------------------------------------------

bool insertAssembly(Document& document, const AssemblyBundle& bundle, AssemblyInsertOptions options,
                    AssemblyInsertResult& result, ResourceIssues& issues) {
    result = AssemblyInsertResult{};
    result.bundle = bundle.ref;
    result.before = document.liveRevision();

    CommandService service(document);
    service.setExceptionTranslator([](std::exception_ptr error) -> std::optional<CommandService::DomainRejection> {
        try {
            std::rethrow_exception(error);
        } catch (const AssemblyInsertReject& reject) {
            return CommandService::DomainRejection{reject.code, reject.message, reject.pointer};
        } catch (...) {
            return std::nullopt;
        }
    });

    CommandStamp stamp;
    stamp.instanceId = "assembly.insert";
    stamp.documentUid = document.uid;
    stamp.epoch = document.epoch();
    stamp.revision = document.liveRevision();

    AssemblyInsertResult built;
    CommandReport report = service.apply(
        CommandKind::AddPart, stamp, [&](Document& candidate) {
            Document inserted;
            AssemblyInsertResult candidateResult;
            ResourceIssues candidateIssues;
            if (!buildAssemblyInsertion(candidate, bundle, options, inserted, candidateResult, candidateIssues)) {
                copyIssues(candidateIssues.report(), issues);
                built = std::move(candidateResult);
                const auto reportIssues = candidateIssues.report();
                std::string code = built.code;
                if (code.empty()) code = "ASSEMBLY_INSERT_REJECTED";
                const std::string pointer = reportIssues.issues.empty() ? std::string() : reportIssues.issues.front().jsonPointer;
                const std::string message = reportIssues.issues.empty() ? std::string() : reportIssues.issues.front().message;
                throw AssemblyInsertReject{code, pointer, message};
            }
            built = std::move(candidateResult);
            candidate = std::move(inserted);
        });

    report.command = kAssemblyInsertCommand;
    result = std::move(built);
    result.bundle = bundle.ref;
    result.before = report.before;
    result.after = report.after;
    result.applied = report.applied();
    result.noOp = report.outcome == CommandOutcome::NoOp;
    result.preview = false;
    if (report.ok()) {
        result.ok = true;
        return true;
    }
    result.ok = false;
    if (result.code.empty()) result.code = report.code().empty() ? "ASSEMBLY_INSERT_REJECTED" : report.code();
    bool alreadyReported = false;
    for (const ValidationIssue& issue : issues.report().issues)
        if (issue.code == result.code) alreadyReported = true;
    if (!alreadyReported && !report.issues.empty())
        issues.add(report.issues.front().code, report.issues.front().pointer, report.issues.front().message);
    return false;
}

bool parseAssemblyInsertArguments(const Json& arguments, AssemblyBundle& bundle,
                                  AssemblyInsertOptions& options, bool& apply, ResourceIssues& issues) {
    bundle = AssemblyBundle{};
    options = AssemblyInsertOptions{};
    apply = false;
    if (!arguments.isObject()) {
        issues.add("ASSEMBLY_ARGUMENT_TYPE", "", "the insert arguments must be an object");
        return false;
    }
    if (!arguments.has("bundle")) {
        issues.add("ASSEMBLY_ARGUMENT_TYPE", "/bundle", "the assembly bundle is required");
        return false;
    }
    {
        ResourceIssues bundleIssues;
        if (!readAssemblyBundle(arguments["bundle"], bundle, bundleIssues)) {
            copyIssues(bundleIssues.report(), issues);
            if (issues.report().issues.empty()) issues.add("ASSEMBLY_BUNDLE_INVALID", "/bundle");
            return false;
        }
    }

    if (arguments.has("views")) {
        const Json& views = arguments["views"];
        if (!views.isObject()) {
            issues.add("ASSEMBLY_ARGUMENT_TYPE", "/views", "views must be an object");
            return false;
        }
        for (const auto& entry : views.members()) {
            int view = -1;
            for (int candidate = 0; candidate < NUM_VIEWS; ++candidate)
                if (entry.first == viewKey(candidate)) view = candidate;
            const auto pointer = pointerChild("/views", entry.first);
            if (view < 0) {
                issues.add("ASSEMBLY_ARGUMENT_VALUE", pointer, "unknown view");
                return false;
            }
            if (!entry.second.isObject()) {
                issues.add("ASSEMBLY_ARGUMENT_TYPE", pointer, "a view transform must be an object");
                return false;
            }
            AssemblyViewTransform& transform = options.view[view];
            const Json& pose = entry.second;
            if (pose.has("anchor")) {
                const Json& anchor = pose["anchor"];
                if (!anchor.isArray() || anchor.size() != 2 || !anchor[std::size_t{0}].isNumber() ||
                    !anchor[std::size_t{1}].isNumber()) {
                    issues.add("ASSEMBLY_ARGUMENT_VALUE", pointerChild(pointer, "anchor"),
                               "anchor must be [x, y]");
                    return false;
                }
                transform.anchor = Vec2(anchor[std::size_t{0}].f(), anchor[std::size_t{1}].f());
                transform.explicitAnchor = true;
            }
            if (pose.has("rotation")) {
                const Json& rotation = pose["rotation"];
                if (!rotation.exactSafeInteger() || rotation.num() < 0 || rotation.num() > 270 ||
                    std::fmod(rotation.num(), 90) != 0) {
                    issues.add("ASSEMBLY_ARGUMENT_VALUE", pointerChild(pointer, "rotation"),
                               "rotation must be 0, 90, 180 or 270");
                    return false;
                }
                transform.rotation = static_cast<int>(rotation.num());
            }
            if (!readBool(pose, "flip", transform.flip, pointer, issues)) return false;
        }
    }

    if (arguments.has("port_bindings")) {
        const Json& bindings = arguments["port_bindings"];
        if (!bindings.isArray()) {
            issues.add("ASSEMBLY_ARGUMENT_TYPE", "/port_bindings", "port_bindings must be an array");
            return false;
        }
        for (std::size_t i = 0; i < bindings.size(); ++i) {
            const auto pointer = pointerChild("/port_bindings", i);
            const Json& row = bindings[i];
            if (!row.isObject() || !row["port"].isString() || row["port"].str().empty()) {
                issues.add("ASSEMBLY_ARGUMENT_VALUE", pointerChild(pointer, "port"),
                           "a port binding needs a bundle port local_id");
                return false;
            }
            AssemblyPortTarget target;
            target.port = row["port"].str();
            if (row.has("view")) {
                if (!row["view"].isString()) {
                    issues.add("ASSEMBLY_ARGUMENT_TYPE", pointerChild(pointer, "view"), "view must be a string");
                    return false;
                }
                target.view = -1;
                for (int candidate = 0; candidate < NUM_VIEWS; ++candidate)
                    if (row["view"].str() == viewKey(candidate)) target.view = candidate;
                if (target.view < 0) {
                    issues.add("ASSEMBLY_ARGUMENT_VALUE", pointerChild(pointer, "view"), "unknown view");
                    return false;
                }
            }
            const Json& host = row["host"];
            if (!host.isObject()) {
                issues.add("ASSEMBLY_ARGUMENT_TYPE", pointerChild(pointer, "host"), "host must be an object");
                return false;
            }
            const std::string kind = host["kind"].str();
            if (kind == "pin") {
                if (!readPositiveInt(host, "part", target.hostPart, pointerChild(pointer, "host"), issues))
                    return false;
                if (!readOptionalString(host, "pin", target.hostPin, pointerChild(pointer, "host"), issues))
                    return false;
                if (target.hostPart <= 0 || target.hostPin.empty()) {
                    issues.add("ASSEMBLY_ARGUMENT_VALUE", pointerChild(pointer, "host"),
                               "a pin target needs part and pin");
                    return false;
                }
            } else if (kind == "wire_end") {
                if (!readPositiveInt(host, "wire", target.hostWire, pointerChild(pointer, "host"), issues))
                    return false;
                const Json& end = host["end"];
                if (!end.exactSafeInteger() || (end.num() != 0 && end.num() != 1)) {
                    issues.add("ASSEMBLY_ARGUMENT_VALUE", pointerChild(pointerChild(pointer, "host"), "end"),
                               "end must be 0 or 1");
                    return false;
                }
                target.hostEnd = static_cast<int>(end.num());
                if (target.hostWire <= 0) {
                    issues.add("ASSEMBLY_ARGUMENT_VALUE", pointerChild(pointer, "host"), "a wire_end target needs wire");
                    return false;
                }
            } else {
                issues.add("ASSEMBLY_ARGUMENT_VALUE", pointerChild(pointer, "host"),
                           "host kind must be pin or wire_end");
                return false;
            }
            options.portBindings.push_back(std::move(target));
        }
    }

    if (arguments.has("global_named_nets")) {
        const std::string mode = arguments["global_named_nets"].str();
        if (mode == "keep") options.globalNamedNets = AssemblyGlobalNamedNets::KeepGlobal;
        else if (mode == "isolate") options.globalNamedNets = AssemblyGlobalNamedNets::Isolate;
        else {
            issues.add("ASSEMBLY_ARGUMENT_VALUE", "/global_named_nets", "must be keep or isolate");
            return false;
        }
    }

    bool preview = false, applyRequested = false;
    if (!readBool(arguments, "preview", preview, "", issues)) return false;
    if (!readBool(arguments, "apply", applyRequested, "", issues)) return false;
    if (preview && applyRequested) {
        issues.add("ASSEMBLY_ARGUMENT_VALUE", "/apply", "preview and apply cannot both be true");
        return false;
    }
    apply = applyRequested && !preview;
    return true;
}

Json assemblyInsertResultJson(const AssemblyInsertResult& result, const ValidationReport& validation,
                              bool preview) {
    Json value = Json::object();
    value.set("command", kAssemblyInsertCommand);
    value.set("version", kAssemblyCommandVersion);
    value.set("ok", result.ok && validation.ok());
    value.set("preview", preview);
    if (!result.ok && !result.code.empty()) value.set("code", result.code);
    if (result.bundle.kind == ResourceKind::AssemblyBundle) value.set("bundle", definitionRefJson(result.bundle));
    if (result.assemblyInstanceId > 0) value.set("assembly_instance", result.assemblyInstanceId);

    Json inserted = Json::object();
    const char* kinds[] = {"part", "wire", "junction", "note", "annotation", "group", "port"};
    const char* fields[] = {"parts", "wires", "junctions", "notes", "annotations", "groups", "ports"};
    for (int k = 0; k < 7; ++k) {
        Json rows = Json::array();
        for (const AssemblyInsertedObject& object : result.objects) {
            if (object.kind != kinds[k]) continue;
            Json row = Json::object();
            row.set("local_id", object.localId);
            row.set("id", object.id);
            if (!object.label.empty()) row.set("label", object.label);
            if (!object.view.empty()) row.set("view", object.view);
            rows.push(std::move(row));
        }
        inserted.set(fields[k], std::move(rows));
    }
    value.set("inserted", std::move(inserted));
    Json objects = Json::array();
    for (const AssemblyInsertedObject& object : result.objects) {
        Json row = Json::object();
        row.set("kind", object.kind);
        row.set("local_id", object.localId);
        row.set("id", object.id);
        if (!object.label.empty()) row.set("label", object.label);
        if (!object.view.empty()) row.set("view", object.view);
        objects.push(std::move(row));
    }
    value.set("objects", std::move(objects));

    Json ports = Json::array();
    for (const AssemblyPortBindingResult& binding : result.portBindings) {
        Json row = Json::object();
        row.set("port", binding.portId);
        row.set("local_id", binding.localId);
        row.set("name", binding.name);
        row.set("kind", binding.kind);
        if (binding.kind == "pin") {
            row.set("part", binding.partId);
            row.set("pin", binding.pinId);
        } else {
            row.set("wire", binding.wireId);
            row.set("end", binding.end);
        }
        Json host = Json::object();
        if (binding.hostKind == "pin") {
            host.set("kind", "pin");
            host.set("part", binding.hostPartId);
            host.set("pin", binding.hostPinId);
        } else if (binding.hostKind == "wire_end") {
            host.set("kind", "wire_end");
            host.set("wire", binding.hostWireId);
            host.set("end", binding.hostEnd);
        }
        if (binding.hostBound) {
            row.set("host", std::move(host));
            row.set("host_bound", true);
            row.set("connected", binding.connected);
            if (!binding.contact.empty()) row.set("contact", binding.contact);
        }
        if (!binding.view.empty()) row.set("view", binding.view);
        ports.push(std::move(row));
    }
    value.set("port_bindings", std::move(ports));

    Json contacts = Json::array();
    for (const AssemblyHostContact& contact : result.hostContacts) {
        Json row = Json::object();
        row.set("kind", contact.kind);
        row.set("inserted", contact.inserted);
        row.set("host", contact.host);
        if (!contact.view.empty()) row.set("view", contact.view);
        row.set("at", [&] {
            Json point = Json::array();
            point.push(static_cast<double>(contact.at.x));
            point.push(static_cast<double>(contact.at.y));
            return point;
        }());
        row.set("support", contact.support);
        row.set("planned", contact.planned);
        contacts.push(std::move(row));
    }
    value.set("host_contacts", std::move(contacts));
    Json support = Json::array();
    for (const std::string& contact : result.requiredSupportContacts) support.push(contact);
    value.set("required_support_contacts", std::move(support));
    Json warnings = Json::array();
    for (const std::string& warning : result.warnings) warnings.push(warning);
    value.set("warnings", std::move(warnings));

    Json partition = Json::object();
    partition.set("matched", result.partitionMatched);
    partition.set("conductors", result.conductors);
    value.set("partition", std::move(partition));
    Json changes = Json::object();
    changes.set("host_nets_merged", result.hostNetsMerged);
    value.set("connection_changes", std::move(changes));
    Json revision = Json::object();
    revision.set("before", static_cast<double>(result.before));
    revision.set("after", static_cast<double>(result.after));
    revision.set("applied", result.applied);
    revision.set("no_op", result.noOp);
    value.set("revision", std::move(revision));
    value.set("issues", validationReportJson(validation));
    return value;
}

bool runAssemblyInsert(Document& document, const Json& arguments, AssemblyInsertResult& result,
                       AssemblyCommandResult& out) {
    out = AssemblyCommandResult{};
    result = AssemblyInsertResult{};
    AssemblyBundle bundle;
    AssemblyInsertOptions options;
    bool apply = false;
    ResourceIssues parseIssues;
    if (!parseAssemblyInsertArguments(arguments, bundle, options, apply, parseIssues)) {
        out.validation = parseIssues.report();
        out.code = out.validation.issues.empty() ? "ASSEMBLY_ARGUMENT_INVALID" : out.validation.issues.front().code;
        result.code = out.code;
        result.preview = !apply;
        out.value = assemblyInsertResultJson(result, out.validation, !apply);
        return false;
    }

    ResourceIssues issues;
    const bool ok = apply ? insertAssembly(document, bundle, options, result, issues)
                          : previewAssemblyInsert(document, bundle, options, result, issues);
    result.preview = !apply;
    out.validation = issues.report();
    out.ok = ok;
    if (!ok)
        out.code = result.code.empty()
                       ? (out.validation.issues.empty() ? "ASSEMBLY_INSERT_REJECTED" : out.validation.issues.front().code)
                       : result.code;
    out.value = assemblyInsertResultJson(result, out.validation, !apply);
    return ok;
}

}  // namespace pv
