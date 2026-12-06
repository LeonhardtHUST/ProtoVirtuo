// ProtoVirtuo — MCP adapters for the catalog and assembly bundle domains (T14B).
//
// Catalog tools are the MCP face of the T11 planner (self-contained manifest,
// exact-ref conflict policy, T05 index commit, deterministic export, retention-
// safe uninstall plan). Assembly tools are the MCP face of the T12 commands
// (conductive-closure capture with a support preview, validation-only insertion
// preview, and one-transaction insertion with anchor/port bindings).
//
// Nothing here re-implements a domain rule: manifests/conflicts/installs call
// catalog_bundle.h, captures and insertions call assembly_commands.h, and the
// library session comes from mcp_resource_tools.h. See that header for why this
// module is header-only.
#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "commands/assembly_commands.h"
#include "commands/command_service.h"
#include "commands/operation_registry.h"
#include "doc.h"
#include "document_session.h"
#include "json.h"
#include "mcp/mcp_resource_tools.h"

namespace pv {
namespace mcp {

#if defined(PV_NATIVE_STORAGE)

namespace bundle_detail {

inline ResourceToolResult unresolvedFailure(const ValidationReport& report, const char* fallbackCode,
                                           const char* fallbackMessage) {
    ResourceToolResult failure = ResourceToolResult::failureOf(
        report.issues.empty() ? fallbackCode : report.issues.front().code,
        report.issues.empty() ? "" : report.issues.front().jsonPointer,
        report.issues.empty() ? fallbackMessage
                              : (report.issues.front().message.empty() ? report.issues.front().code
                                                                       : report.issues.front().message));
    failure.value.set("issues", issuePage(report));
    return failure;
}

// The catalog conflict/entry rows of a T11 analysis, rendered for a client.
inline Json analysisValue(const LibraryView& view, const CatalogImportAnalysis& analysis) {
    Json value = Json::object();
    value.set("plan_id", analysis.plan.id);
    value.set("ready", analysis.ready);
    value.set("category", "catalog");
    if (analysis.package.kind != ResourceKind::Invalid) value.set("ref", refValue(analysis.package));
    value.set("closure", refsValue(analysis.closure));
    value.set("reused", refsValue(analysis.reused));
    value.set("additions", refsValue(analysis.additions));
    Json conflicts = Json::array();
    for (const CatalogConflict& conflict : analysis.conflicts) {
        Json row = Json::object();
        row.set("ref", refValue(conflict.incoming));
        row.set("installed", refsValue(conflict.installed));
        if (conflict.activeBefore) row.set("active_before", refValue(*conflict.activeBefore));
        row.set("builtin", conflict.builtin);
        row.set("copy_allowed", conflict.copyAllowed);
        row.set("replace_allowed", conflict.replaceAllowed);
        conflicts.push(std::move(row));
    }
    value.set("conflicts", std::move(conflicts));
    Json entries = Json::array();
    for (const CatalogPlanEntry& entry : analysis.entries) {
        Json row = Json::object();
        row.set("ref", refValue(entry.incoming));
        row.set("action", catalogActionName(entry.action));
        row.set("dependency", entry.dependency);
        row.set("activates", entry.activates);
        if (entry.resulting) row.set("resulting", refValue(*entry.resulting));
        entries.push(std::move(row));
    }
    value.set("entries", std::move(entries));
    Json suggestions = Json::array();
    for (const auto& suggestion : suggestCatalogResolutions(analysis)) {
        Json row = Json::object();
        row.set("ref", refValue(suggestion.first));
        row.set("decision", "copy_as_new");
        suggestions.push(std::move(row));
    }
    value.set("suggestions", std::move(suggestions));
    value.set("issues", issuePage(analysis.plan.validation));
    value.set("library", [&] {
        Json stamp = Json::object();
        stamp.set("data_root_id", view.version.dataRootId);
        stamp.set("revision", static_cast<double>(view.version.revision));
        stamp.set("generation", static_cast<double>(view.generation));
        return stamp;
    }());
    return value;
}

}  // namespace bundle_detail

// ---------------------------------------------------------------------------
// Catalog bundle tools
// ---------------------------------------------------------------------------

inline ResourceToolResult catalogBundleBuild(ResourceTools& tools, const Json& args) {
    ResourceTools::LibraryAdapter* library = tools.ensureLibrary();
    ResourceIssues issues;
    LibraryView& view = library->view(issues);
    CatalogManifestRequest request;
    request.id = args["id"].str();
    request.name = args["name"].str();
    request.version = args["version"].str();
    for (const Json& row : args["members"].items()) request.members.push_back(requireRef(row, "/members"));
    CatalogManifest manifest =
        buildCatalogManifest(request, view.registry, issues, ResourceTools::LibraryAdapter::trustedOptions());
    if (!manifest.ok()) {
        const ValidationReport report =
            manifest.validation.errorCount ? manifest.validation : issues.report();
        return bundle_detail::unresolvedFailure(report, "CATALOG_BUILD_REJECTED",
                                                "the catalog manifest was rejected");
    }
    Json value = Json::object();
    value.set("ok", true);
    value.set("ref", refValue(manifest.ref));
    value.set("members", refsValue(request.members));
    value.set("closure", refsValue(manifest.closure));
    value.set("bytes", static_cast<double>(manifest.bytes.size()));
    value.set("sha256", digestOf(manifest.bytes));
    value.set("deterministic", true);
    if (args["include_document"].boolean()) value.set("document", manifest.document);
    if (args["include_content"].boolean()) {
        if (manifest.bytes.size() > 128 * 1024)
            resourceFail("ARTIFACT_REQUIRED", "/include_content",
                         "this manifest is larger than 128 KiB; use catalog_bundle_export with a path");
        value.set("content", manifest.bytes);
    }
    return ResourceToolResult::success(std::move(value));
}

inline ResourceToolResult catalogBundleAnalyze(ResourceTools& tools, const Json& args) {
    ResourceTools::LibraryAdapter* library = tools.ensureLibrary();
    ResourceIssues issues;
    LibraryView& view = library->view(issues);
    const SourceSpec spec = sourceFromArgs(args);
    const std::string bytes = resource_detail::sourceBytes(args);
    const Json& expected = args["expected_library_revision"];
    if (expected.isNumber() && expected.num() != static_cast<double>(view.version.revision))
        resourceFail("STALE_LIBRARY_BINDING", "/expected_library_revision",
                     "the library changed since this request was prepared");
    const RequestedImportChoices choices = choicesFromArgs(args["resolutions"], &view.registry);
    CatalogImportAnalysis analysis = analyzeCatalogImport(library->trustedService, spec.source, view, choices);
    if (analysis.plan.validation.ok() && analysis.package.kind != ResourceKind::CatalogBundle)
        resourceFail("NOT_A_CATALOG_BUNDLE", "/source",
                     "the source is not a protovirtuo-bundle v1 document with kind \"catalog\"");
    library->analyses[analysis.plan.id] = analysis;
    Json pending = Json::object();
    pending.set("category", "catalog");
    pending.set("trusted_closure", true);
    pending.set("plan_id", analysis.plan.id);
    pending.set("expected_library_revision", static_cast<double>(analysis.plan.expected.revision));
    pending.set("data_root_id", analysis.plan.expected.dataRootId);
    pending.set("input_digest", analysis.plan.inputDigest);
    pending.set("normalized_digest", analysis.plan.normalizedDigest);
    if (analysis.package.kind != ResourceKind::Invalid) pending.set("ref", refValue(analysis.package));
    tools.pendingPlans()[analysis.plan.id] = pending;
    if (analysis.plan.validation.errorCount != 0) {
        return bundle_detail::unresolvedFailure(analysis.plan.validation, "CATALOG_ANALYZE_REJECTED",
                                                "the catalog source was rejected");
    }
    Json value = bundle_detail::analysisValue(view, analysis);
    value.set("input_digest", digestOf(bytes));
    return ResourceToolResult::success(std::move(value));
}

inline ResourceToolResult catalogBundleInstall(ResourceTools& tools, const Json& args, ResourceToolContext& context) {
    const std::string planId = args["plan_id"].str();
    const auto pending = tools.pendingPlans().find(planId);
    if (pending == tools.pendingPlans().end())
        resourceFail("PLAN_EXPIRED", "/plan_id",
                     "no prepared catalog plan with that id in this session; run catalog_bundle_analyze again");
    if (pending->second["category"].str() != "catalog")
        resourceFail("NOT_A_CATALOG_PLAN", "/plan_id",
                     "that plan was prepared by library_plan_import for a non-catalog source; use library_commit_import");
    // The durable, replay-safe install is the same canonical library commit the
    // generic tool uses (T11 installs through T05's library_commit_import).
    return tools.call("library_commit_import", args, context);
}

inline ResourceToolResult catalogBundleExport(ResourceTools& tools, const Json& args, ResourceToolContext& context) {
    const DefinitionRef ref = requireRef(args["ref"], "/ref");
    if (ref.kind != ResourceKind::CatalogBundle)
        resourceFail("NOT_A_CATALOG_BUNDLE", "/ref", "catalog_bundle_export needs a catalog_bundle reference");
    return tools.call("library_export", args, context);
}

inline ResourceToolResult catalogBundleUninstallPlan(ResourceTools& tools, const Json& args) {
    ResourceTools::LibraryAdapter* library = tools.ensureLibrary();
    ResourceIssues issues;
    LibraryView& view = library->view(issues);
    const DefinitionRef ref = requireRef(args["ref"], "/ref");
    std::vector<DefinitionRef> documentRefs;
    for (const Json& row : args["document_refs"].items()) documentRefs.push_back(requireRef(row, "/document_refs"));
    CatalogUninstallPlan plan = planCatalogUninstall(view, ref, documentRefs, issues);
    if (!plan.ok()) {
        const ValidationReport report = plan.validation.errorCount ? plan.validation : issues.report();
        return bundle_detail::unresolvedFailure(report, "UNINSTALL_PLAN_REJECTED",
                                                "the uninstall plan was rejected");
    }
    Json value = Json::object();
    value.set("ok", true);
    value.set("ref", refValue(plan.package));
    value.set("dependencies", refsValue(plan.dependencies));
    value.set("removable", refsValue(plan.removable));
    value.set("retained", [&] {
        Json rows = Json::array();
        for (const CatalogRetainedRef& retained : plan.retained) {
            Json row = Json::object();
            row.set("ref", refValue(retained.ref));
            row.set("reason", catalogRetainReasonName(retained.reason));
            if (!retained.owners.empty()) row.set("owners", refsValue(retained.owners));
            rows.push(std::move(row));
        }
        return rows;
    }());
    value.set("expected_library_revision", static_cast<double>(plan.expected.revision));
    value.set("generation", static_cast<double>(plan.generation));
    value.set("durable_commit", false);
    value.set("limitation",
              "the T05 index commit has no removal entry point; the plan is retention-safe but a durable uninstall "
              "needs a store-side removal commit (T11 uninstall limitation)");
    return ResourceToolResult::success(std::move(value));
}

#endif  // PV_NATIVE_STORAGE

// ---------------------------------------------------------------------------
// Assembly bundle tools (pure document domain; no storage required)
// ---------------------------------------------------------------------------

inline ResourceToolResult assemblyBundleCapture(ResourceTools& tools, const Json& args) {
    AssemblyCapture capture;
    AssemblyCommandResult out;
    const bool ok = runAssemblyCaptureSelection(tools.document(), args, capture, out);
    if (!ok) {
        const ValidationReport report = out.validation;
        return ResourceToolResult::failureOf(
            out.code.empty() ? (report.issues.empty() ? "ASSEMBLY_CAPTURE_REJECTED" : report.issues.front().code)
                             : out.code,
            report.issues.empty() ? "" : report.issues.front().jsonPointer,
            report.issues.empty() ? "the capture was rejected" : report.issues.front().message);
    }
    Json value = out.value;
    value.set("manifest_digest", capture.manifestDigest);
    // The JSON object form is the inspection view; the canonical bytes are the
    // exact transport form. A descriptor may contain geometry derived from the
    // float model (e.g. 125.19999694824219), and the product's JSON text writer
    // emits six significant digits, so only the bytes reproduce the exact ref.
    if (args["include_bundle"].boolean()) value.set("bundle_content", capture.canonical);
    if (args["include_manifest"].boolean()) value.set("manifest", capture.manifest);
    return ResourceToolResult::success(std::move(value));
}

inline ResourceToolResult assemblyBundleInsert(ResourceTools& tools, const Json& args, ResourceToolContext& context) {
    Json command = Json::object();
    for (const auto& member : args.members()) command.set(member.first, member.second);
    if (command.has("bundle_content")) {
        if (command.has("bundle"))
            resourceFail("EXCLUSIVE_SOURCE", "/bundle", "give exactly one of bundle or bundle_content");
        Json document;
        StrictJsonError error;
        if (!Json::parseStrict(command["bundle_content"].str(), document, error, kMaxResourceBytes))
            resourceFail(error.code.empty() ? "BUNDLE_DECODE_FAILED" : error.code, "/bundle_content",
                         "the bundle bytes are not a valid JSON document (byte offset " +
                             std::to_string(error.offset) + ")");
        command.set("bundle", std::move(document));
        command.erase("bundle_content");
    }
    if (!command.has("bundle")) {
        const DefinitionRef ref = requireRef(args["bundle_ref"], "/bundle_ref");
        if (ref.kind != ResourceKind::AssemblyBundle)
            resourceFail("INVALID_BUNDLE_REF", "/bundle_ref", "bundle_ref must be an assembly_bundle reference");
#if defined(PV_NATIVE_STORAGE)
        ResourceTools::LibraryAdapter* library = tools.ensureLibrary();
        ResourceIssues issues;
        LibraryView& view = library->view(issues);
        const ResourceSnapshot snapshot = requireInstalled(view, ref);
        command.set("bundle", snapshot->projection());
#else
        resourceFail("LIBRARY_UNAVAILABLE", "/bundle_ref",
                     "this build has no library; pass the assembly bundle document in \"bundle\"");
#endif
    }
    AssemblyBundle bundle;
    AssemblyInsertOptions options;
    bool apply = false;
    ResourceIssues parseIssues;
    if (!parseAssemblyInsertArguments(command, bundle, options, apply, parseIssues)) {
        const ValidationReport report = parseIssues.report();
        std::string message = report.issues.empty() ? "the insertion arguments are invalid"
                                                   : report.issues.front().message;
        if (!report.issues.empty() && report.issues.front().code == "CLOSURE_REF_MISMATCH")
            message += " (the descriptor changed in JSON transport: pass the exact bytes in bundle_content)";
        return ResourceToolResult::failureOf(
            report.issues.empty() ? "ASSEMBLY_ARGUMENT_INVALID" : report.issues.front().code,
            report.issues.empty() ? "" : report.issues.front().jsonPointer, message);
    }
    if (!apply) {
        // Validation-only preview: the same builder a real insertion runs, on a
        // private copy. A rejected preview is still a successful preview result
        // (ok=false plus the reason), so the caller can fix the plan.
        AssemblyInsertResult result;
        ResourceIssues issues;
        previewAssemblyInsert(tools.document(), bundle, options, result, issues);
        Json value = pv::assemblyInsertResultJson(result, issues.report(), true);
        value.set("target", pv::documentTargetJson(context.operations.currentTarget()));
        return ResourceToolResult::success(std::move(value));
    }
    const std::string operationId = args["operation_id"].str();
    DocumentTarget target = context.operations.currentTarget();
    if (context.boundTarget) {
        const std::optional<DocumentTarget> bound = context.boundTarget();
        if (bound) target = *bound;
    }
    if (!target.valid()) resourceFail("INVALID_TARGET", "", "the document target is not bound");
    const std::string beforeSnapshot = tools.document().snapshot();
    struct Captured {
        AssemblyInsertResult result;
        ValidationReport issues;
        bool built = false;
    };
    auto captured = std::make_shared<Captured>();
    std::vector<EditOperation> batch;
    EditOperation operation;
    operation.command = kAssemblyInsertCommand;
    operation.arguments = command;
    batch.push_back(std::move(operation));
    // One outer CommandService transaction: the T12 pure builder stages the
    // candidate, the outer commit is exactly one checkpoint and one revision, so
    // the GUI undo stack and the receipt boundary agree. insertAssembly() cannot
    // be nested here because it commits its own revision inside the candidate.
    pv::EditBatchOutcome outcome = context.operations.applyEditOperations(
        batch, target,
        [&](Document& candidate, const EditOperation& edit) {
            Document inserted;
            AssemblyInsertResult candidateResult;
            ResourceIssues candidateIssues;
            if (!buildAssemblyInsertion(candidate, bundle, options, inserted, candidateResult, candidateIssues)) {
                captured->result = std::move(candidateResult);
                captured->issues = candidateIssues.report();
                captured->built = false;
                // The outer CommandService turns this into a Rejected outcome;
                // the tool reports the assembly domain code captured above.
                throw std::runtime_error("assembly insertion rejected");
            }
            captured->result = std::move(candidateResult);
            captured->built = true;
            candidate = std::move(inserted);
            (void)edit;
        },
        context.hooks, operationId);
    switch (outcome.status) {
        case pv::EditBatchOutcome::Status::Applied:
        case pv::EditBatchOutcome::Status::NoOp:
        case pv::EditBatchOutcome::Status::Replayed:
            break;
        case pv::EditBatchOutcome::Status::Stale:
            resourceFail("STALE_DOCUMENT", "", "the bound document target moved; rebind before inserting");
        case pv::EditBatchOutcome::Status::Reused:
            resourceFail("OPERATION_ID_REUSED", "/operation_id",
                         "that operation id was already used with a different request");
        case pv::EditBatchOutcome::Status::InFlight:
            resourceFail("OPERATION_IN_FLIGHT", "/operation_id",
                         "the same operation is still running; query its locator instead of retrying");
        case pv::EditBatchOutcome::Status::LedgerFull:
            resourceFail("OPERATION_LOCATOR_FULL", "/operation_id", "the operation ledger is full");
        case pv::EditBatchOutcome::Status::Cancelled:
            resourceFail("OPERATION_CANCELLED", "/operation_id", "the operation was cancelled before it could write");
        case pv::EditBatchOutcome::Status::Invalid:
            resourceFail("INVALID_EDIT_OPERATIONS", "/operation_id", "the insertion batch is invalid");
        case pv::EditBatchOutcome::Status::Rejected: {
            const std::string code = captured->built
                                         ? (captured->result.code.empty() ? "ASSEMBLY_INSERT_REJECTED"
                                                                          : captured->result.code)
                                         : (captured->issues.issues.empty() ? "ASSEMBLY_INSERT_REJECTED"
                                                                            : captured->issues.issues.front().code);
            const std::string pointer = captured->issues.issues.empty()
                                            ? ""
                                            : captured->issues.issues.front().jsonPointer;
            const std::string message = captured->issues.issues.empty()
                                            ? "the insertion was rejected"
                                            : (captured->issues.issues.front().message.empty()
                                                   ? captured->issues.issues.front().code
                                                   : captured->issues.issues.front().message);
            resourceFail(code, pointer, message);
        }
    }
    if (outcome.status == pv::EditBatchOutcome::Status::Replayed) {
        Json value = Json::object();
        value.set("replayed", true);
        value.set("receipt", receiptJson(outcome.receipt));
        if (outcome.receipt.succeeded()) value.set("locator", registry_detail::locatorJson(outcome.receipt.key));
        value.set("target", pv::documentTargetJson(outcome.target));
        return ResourceToolResult::success(std::move(value));
    }
    captured->result.before = outcome.report.before;
    captured->result.after = outcome.target.revision;
    captured->result.applied = outcome.status == pv::EditBatchOutcome::Status::Applied;
    captured->result.noOp = outcome.status == pv::EditBatchOutcome::Status::NoOp;
    captured->result.preview = false;
    Json value = pv::assemblyInsertResultJson(captured->result, captured->issues, false);
    value.set("ok", outcome.ok());
    value.set("replayed", false);
    value.set("receipt", receiptJson(outcome.receipt));
    value.set("locator", registry_detail::locatorJson(outcome.receipt.key));
    value.set("target", pv::documentTargetJson(outcome.target));
    tools.recordTransaction(outcome.receipt.key, beforeSnapshot, tools.document().snapshot(),
                            outcome.target.revision, value);
    return ResourceToolResult::success(std::move(value));
}

// ---------------------------------------------------------------------------
// Bundle dispatch
// ---------------------------------------------------------------------------

inline ResourceToolResult callBundleTool(ResourceTools& tools, const std::string& name, const Json& args,
                                        ResourceToolContext& context) {
    if (name == "assembly_bundle_capture") return assemblyBundleCapture(tools, args);
    if (name == "assembly_bundle_insert") return assemblyBundleInsert(tools, args, context);
#if defined(PV_NATIVE_STORAGE)
    if (name == "catalog_bundle_build") return catalogBundleBuild(tools, args);
    if (name == "catalog_bundle_analyze") return catalogBundleAnalyze(tools, args);
    if (name == "catalog_bundle_install") return catalogBundleInstall(tools, args, context);
    if (name == "catalog_bundle_export") return catalogBundleExport(tools, args, context);
    if (name == "catalog_bundle_uninstall_plan") return catalogBundleUninstallPlan(tools, args);
#endif
    resourceFail("UNKNOWN_TOOL", "", "unknown tool '" + name + "'");
}

}  // namespace mcp
}  // namespace pv
