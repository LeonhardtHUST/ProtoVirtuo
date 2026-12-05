#include "catalog_bundle.h"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace pv {
namespace {

bool isBundleKind(ResourceKind kind) {
    return kind == ResourceKind::CatalogBundle || kind == ResourceKind::AssemblyBundle;
}

bool isMemberKind(ResourceKind kind) {
    return kind == ResourceKind::Template || kind == ResourceKind::Component;
}

void addIssue(ValidationReport& report, std::string code, std::string pointer, std::string message = {}) {
    ValidationIssue issue;
    issue.code = std::move(code);
    issue.jsonPointer = std::move(pointer);
    issue.message = std::move(message);
    issue.severity = Severity::Error;
    report.issues.push_back(std::move(issue));
    ++report.errorCount;
    ++report.totalIssues;
}

void copyIssues(const ValidationReport& from, ResourceIssues& into) {
    for (const auto& issue : from.issues) into.add(issue.code, issue.jsonPointer, issue.message, issue.severity);
}

// Which bundles, other than `package`, own this exact dependency ref.
std::vector<DefinitionRef> otherOwners(const LibraryView& view, const DefinitionRef& package,
                                      const DefinitionRef& ref) {
    std::vector<DefinitionRef> owners;
    for (const auto& bundle : view.bundleDependencies) {
        if (bundle.first == package) continue;
        if (std::find(bundle.second.begin(), bundle.second.end(), ref) != bundle.second.end()) owners.push_back(bundle.first);
    }
    return owners;
}

// An exact ref is a live palette selection under some logical ID.
bool selectedIn(const LibraryView& view, const DefinitionRef& ref) {
    for (const auto& selection : view.registry.selections())
        if (selection.second && *selection.second == ref) return true;
    return false;
}

} // namespace

const char* catalogActionName(CatalogAction action) {
    switch (action) {
        case CatalogAction::ReuseExisting: return "reuse";
        case CatalogAction::AddNew: return "add";
        case CatalogAction::CopyAsNew: return "copy_as_new";
        case CatalogAction::ReplaceExisting: return "replace";
        case CatalogAction::Reject: return "reject";
    }
    return "reject";
}

const char* catalogRetainReasonName(CatalogRetainReason reason) {
    switch (reason) {
        case CatalogRetainReason::ReferencedByPackage: return "referenced_by_package";
        case CatalogRetainReason::ReferencedByDocument: return "referenced_by_document";
        case CatalogRetainReason::ActiveSelection: return "active_selection";
        case CatalogRetainReason::ExplicitlyInstalled: return "explicitly_installed";
        case CatalogRetainReason::Builtin: return "builtin";
    }
    return "referenced_by_package";
}

Json catalogOperationLocator(const std::string& dataRootId, const std::string& operationId) {
    Json scope = Json::object();
    scope.set("domain", "library");
    scope.set("data_root_id", dataRootId);
    Json locator = Json::object();
    locator.set("scope", std::move(scope));
    locator.set("operation_id", operationId);
    return locator;
}

// ---------------------------------------------------------------------------
// Manifest
// ---------------------------------------------------------------------------

CatalogManifest buildCatalogManifest(const CatalogManifestRequest& request, const ResourceRegistry& registry,
                                     ResourceIssues& issues, const ResourceValidationOptions& options) {
    CatalogManifest out;
    const auto errors = issues.report().errorCount;
    if (!logicalId(request.id)) {
        issues.add("RESOURCE_ID", "/meta/id");
        return out;
    }
    Json document = Json::object();
    document.set("format", kBundleFormat);
    document.set("version", kBundleVersion);
    document.set("kind", "catalog");
    Json meta = Json::object();
    meta.set("id", request.id);
    if (!request.name.empty()) meta.set("name", request.name);
    if (!request.version.empty()) meta.set("version", request.version);
    document.set("meta", std::move(meta));

    Json members = Json::array(), resources = Json::array();
    std::set<DefinitionRef> seen;
    for (std::size_t i = 0; i < request.members.size(); ++i) {
        const auto& ref = request.members[i];
        const auto pointer = pointerChild("/members", i);
        // Only templates and components are valid closure rows; a nested bundle
        // would need flattening, which is not this format.
        if (!isMemberKind(ref.kind)) {
            issues.add("NESTED_BUNDLE", pointer);
            continue;
        }
        if (!seen.insert(ref).second) {
            issues.add("DUPLICATE_MEMBER_REF", pointer);
            continue;
        }
        // Exact ref only: an installed-but-inactive or logically equivalent
        // candidate is never substituted for the row the caller named.
        const auto snapshot = registry.exact(ref);
        if (!snapshot) {
            issues.add("UNRESOLVED_DEFINITION_REF", pointer, ref.id);
            continue;
        }
        if (snapshot->documentOnly()) {
            issues.add("PCB_SUBSTRATE_DOCUMENT_ONLY", pointer);
            continue;
        }
        members.push(definitionRefJson(ref));
        Json row = definitionRefJson(ref);
        row.set("document", snapshot->projection());
        resources.push(std::move(row));
    }
    // All-or-nothing: a single unresolved or invalid member produces no bundle.
    if (issues.report().errorCount != errors) return out;

    document.set("members", std::move(members));
    document.set("resources", std::move(resources));
    auto validated = validateResource(document, issues, options);
    if (!validated.root || issues.report().errorCount != errors) return out;

    out.ref = validated.root->ref();
    out.document = validated.root->projection();
    out.bytes = validated.root->canonicalBytes();
    for (const auto& dependency : validated.dependencies) out.closure.push_back(dependency->ref());
    out.validation = issues.report();
    // T04 preserves row order; a mismatch means the projection cannot be
    // trusted as the manifest, so do not emit bytes.
    if (out.closure.size() != request.members.size() ||
        !std::equal(out.closure.begin(), out.closure.end(), request.members.begin())) {
        addIssue(out.validation, "CLOSURE_ORDER_MISMATCH", "/resources");
        out.bytes.clear();
        out.ref = DefinitionRef{};
    }
    return out;
}

// ---------------------------------------------------------------------------
// Export
// ---------------------------------------------------------------------------

CatalogExport exportCatalog(const LibraryView& view, const DefinitionRef& ref, ResourceIssues& issues,
                            const ResourceValidationOptions& options) {
    CatalogExport out;
    if (ref.kind != ResourceKind::CatalogBundle) {
        issues.add("NOT_A_CATALOG_BUNDLE", "/ref");
        return out;
    }
    const auto snapshot = view.registry.exact(ref);
    if (!snapshot) {
        issues.add("UNRESOLVED_DEFINITION_REF", "/ref", ref.id);
        return out;
    }
    Json document;
    StrictJsonError error;
    const std::string& bytes = snapshot->canonicalBytes();
    if (!Json::parseStrict(bytes, document, error)) {
        issues.add(error.code, error.pointer.empty() ? "/ref" : error.pointer, "installed catalog bytes are not strict JSON");
        return out;
    }
    if (!document.isObject() || document["format"].str() != kBundleFormat ||
        document["version"].num() != static_cast<double>(kBundleVersion) || document["kind"].str() != "catalog") {
        issues.add("NOT_A_CATALOG_BUNDLE", "/kind");
        return out;
    }
    const auto ownership = view.bundleDependencies.find(ref);
    if (ownership == view.bundleDependencies.end()) {
        issues.add("CATALOG_OWNERSHIP_MISSING", "/resources");
        return out;
    }
    const auto& rows = document["resources"];
    if (!rows.isArray()) {
        issues.add("CLOSURE_REQUIRED", "/resources");
        return out;
    }
    std::vector<DefinitionRef> closure;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto pointer = pointerChild("/resources", i);
        Json refOnly = rows[i];
        refOnly.erase("document");
        DefinitionRef row;
        if (!rows[i].has("document") || !readDefinitionRef(refOnly, row)) {
            issues.add("CLOSURE_REF", pointer);
            return out;
        }
        if (!isMemberKind(row.kind)) {
            issues.add("NESTED_BUNDLE", pointer);
            return out;
        }
        const auto installed = view.registry.exact(row);
        if (!installed) {
            issues.add("UNRESOLVED_DEFINITION_REF", pointer, row.id);
            return out;
        }
        // Never repair a row from the registry: the row must already be the
        // installed descriptor, otherwise an export would rewrite a resource.
        std::string rowBytes;
        if (!rows[i]["document"].canonicalize(rowBytes) || rowBytes != installed->canonicalBytes()) {
            issues.add("EXPORT_ROW_REWRITE", pointer);
            return out;
        }
        closure.push_back(row);
    }
    if (ownership->second != closure) {
        issues.add("CATALOG_OWNERSHIP_MISMATCH", "/resources");
        return out;
    }
    const auto& members = document["members"];
    if (!members.isArray()) {
        issues.add("MEMBERS_REQUIRED", "/members");
        return out;
    }
    const std::set<DefinitionRef> verified(closure.begin(), closure.end());
    for (std::size_t i = 0; i < members.size(); ++i) {
        DefinitionRef member;
        if (!readDefinitionRef(members[i], member) || !verified.count(member)) {
            issues.add("UNRESOLVED_DEFINITION_REF", pointerChild("/members", i));
            return out;
        }
    }
    // Revalidation proves the emitted bytes are self-contained and still hash to
    // the same exact ref; a different ref would mean the export changed data.
    ResourceIssues reverify;
    auto validated = validateResource(document, reverify, options);
    if (!validated.root || !reverify.report().ok() || !(validated.root->ref() == ref) ||
        validated.root->canonicalBytes() != bytes) {
        copyIssues(reverify.report(), issues);
        if (issues.report().errorCount == 0) issues.add("EXPORT_REVALIDATION_FAILED", "/ref");
        return out;
    }
    out.ref = ref;
    out.bytes = bytes;
    out.closure = std::move(closure);
    out.validation = issues.report();
    return out;
}

// ---------------------------------------------------------------------------
// Import analysis
// ---------------------------------------------------------------------------

CatalogImportAnalysis analyzeCatalogImport(ResourceService& service, ResourceSource source, const LibraryView& view,
                                           const RequestedImportChoices& resolved) {
    CatalogImportAnalysis out;
    out.plan = service.preview(std::move(source), view.version, view.registry, resolved);
    bool sawRoot = false;
    bool keptExistingBundle = false;
    std::set<DefinitionRef> reportedConflicts;
    for (const auto& choice : out.plan.choices) {
        const bool dependency = !isBundleKind(choice.incoming.kind);
        CatalogPlanEntry entry;
        entry.incoming = choice.incoming;
        entry.dependency = dependency;
        entry.resulting = choice.resultingRef;
        switch (choice.decision) {
            case ImportDecision::KeepExisting:
                entry.action = CatalogAction::ReuseExisting;
                break;
            case ImportDecision::SetActive:
                entry.action = view.registry.exact(choice.incoming) ? CatalogAction::ReuseExisting
                                                                    : CatalogAction::ReplaceExisting;
                entry.activates = entry.resulting &&
                                  !(view.registry.active(logicalResource(*entry.resulting)) ==
                                    std::optional<DefinitionRef>(*entry.resulting));
                break;
            case ImportDecision::InstallInactive:
                entry.action = view.registry.exact(choice.incoming) ? CatalogAction::ReuseExisting
                                                                    : CatalogAction::AddNew;
                break;
            case ImportDecision::CopyAsNewId:
                entry.action = CatalogAction::CopyAsNew;
                entry.activates = true;
                break;
            case ImportDecision::Reject:
                entry.action = CatalogAction::Reject;
                break;
        }
        if (entry.resulting) {
            if (entry.action == CatalogAction::ReuseExisting) out.reused.push_back(*entry.resulting);
            else if (entry.action != CatalogAction::Reject) out.additions.push_back(*entry.resulting);
        }
        if (!dependency) {
            sawRoot = true;
            if (choice.decision == ImportDecision::KeepExisting && choice.resultingRef &&
                !(*choice.resultingRef == choice.incoming)) {
                // The caller kept a different installed bundle. Nothing from the
                // incoming unit is installed, so no incoming closure is visible.
                keptExistingBundle = true;
            }
            out.package = entry.resulting ? *entry.resulting : choice.incoming;
        }
        // A rejected choice is a same-id/different-hash conflict only when an
        // exact ref is not already installed and the logical ID has candidates.
        if (choice.decision == ImportDecision::Reject && !view.registry.exact(choice.incoming)) {
            const auto logical = logicalResource(choice.incoming);
            const auto installed = view.registry.candidates(logical);
            const bool builtin = view.registry.hasBuiltin(logical);
            if ((!installed.empty() || builtin) && reportedConflicts.insert(choice.incoming).second) {
                CatalogConflict conflict;
                conflict.incoming = choice.incoming;
                conflict.logical = logical;
                conflict.installed = installed;
                conflict.activeBefore = choice.activeBefore;
                conflict.builtin = builtin;
                conflict.exact = false;
                conflict.copyAllowed = true;
                // An explicit replace can only target a user-owned entry; a
                // builtin logical ID is never retargeted by an import.
                conflict.replaceAllowed = !builtin;
                out.conflicts.push_back(std::move(conflict));
            }
        }
        out.entries.push_back(std::move(entry));
    }
    out.closure = keptExistingBundle ? std::vector<DefinitionRef>{} : out.plan.dependencyClosure;

    if (out.plan.validation.errorCount == 0) {
        if (!sawRoot || out.package.kind != ResourceKind::CatalogBundle) {
            addIssue(out.plan.validation, "NOT_A_CATALOG_BUNDLE", "/kind");
        } else if (out.plan.normalizedDigest.empty()) {
            addIssue(out.plan.validation, "PREPARED_BATCH_MISMATCH", "/plan_id");
        }
    }
    out.ready = out.plan.validation.errorCount == 0 && out.conflicts.empty() && sawRoot &&
                out.package.kind == ResourceKind::CatalogBundle && !out.plan.id.empty();
    return out;
}

RequestedImportChoices resolveCatalogConflict(const CatalogConflict& conflict, ImportDecision decision,
                                              std::string copyId) {
    RequestedImportChoices choices;
    RequestedImportChoice choice;
    choice.decision = decision;
    choice.activeBefore = conflict.activeBefore;
    choice.copyId = std::move(copyId);
    choices.emplace(conflict.incoming, std::move(choice));
    return choices;
}

RequestedImportChoices suggestCatalogResolutions(const CatalogImportAnalysis& analysis) {
    RequestedImportChoices suggestions;
    for (const auto& conflict : analysis.conflicts) {
        // Contract default for a builtin collision: derive a copy. User-owned
        // logical IDs still require an explicit choice from the caller.
        if (!conflict.builtin || !conflict.copyAllowed) continue;
        RequestedImportChoice choice;
        choice.decision = ImportDecision::CopyAsNewId;
        choice.activeBefore = conflict.activeBefore;
        suggestions.emplace(conflict.incoming, std::move(choice));
    }
    return suggestions;
}

// ---------------------------------------------------------------------------
// Install
// ---------------------------------------------------------------------------

#if defined(PV_NATIVE_STORAGE)
CatalogInstallOutcome installCatalog(LibraryStore& store, ResourceService& service,
                                     const CatalogImportAnalysis& analysis, std::string operationId) {
    CatalogInstallOutcome out;
    out.package = analysis.package;
    out.closure = analysis.closure;
    ResourceIssues issues;
    if (!analysis.ready || !analysis.plan.validation.ok() || analysis.plan.id.empty()) {
        out.validation = analysis.plan.validation;
        if (out.validation.errorCount == 0) {
            addIssue(out.validation, "CATALOG_PLAN_NOT_READY", "/plan_id",
                     "the analysis has unresolved conflicts or is not a valid catalog");
        }
        return out;
    }
    if (operationId.empty()) {
        issues.add("INVALID_OPERATION_ID", "/operation_id");
        out.validation = issues.report();
        return out;
    }
    if (analysis.plan.expected.dataRootId != store.rootId()) {
        issues.add("STALE_LIBRARY_BINDING", "/expected/data_root_id");
        out.validation = issues.report();
        return out;
    }
    OperationRequest request;
    request.key = OperationKey{LibraryIdentity{store.rootId()}, operationId};
    request.command = kLibraryCommitImportCommand;
    // The catalog commit is the canonical plan-only library commit: source and
    // conflict choices were bound at preview time, so the digest covers the
    // original scope/revision/plan id with empty arguments.
    request.expectedRevision = analysis.plan.expected.revision;
    request.planId = analysis.plan.id;
    request.arguments = Json::object();
    ResourceIssues admission;
    // A lost response or a retry after plan expiry must find the durable receipt
    // first: the pinned batch may be gone even though the commit already happened.
    if (auto replay = store.lookup(request.key, admission)) {
        const auto digest = libraryRequestDigest(request, admission);
        if (digest && replay->requestDigest && *digest == *replay->requestDigest) {
            out.receipt = *replay;
            out.validation = replay->validation;
            out.locator = catalogOperationLocator(store.rootId(), operationId);
            DefinitionRef installed;
            if (replay->result.isObject() && readDefinitionRef(replay->result["ref"], installed))
                out.package = installed;
            return out;
        }
    }
    // The pinned batch is the exact bytes/closure that T04 validated during the
    // preview; the commit never re-parses the request through a second parser.
    auto batch = service.pin(analysis.plan.id, issues);
    if (!batch) {
        out.validation = issues.report();
        return out;
    }
    auto receipt = store.commitImport(request, batch, admission);
    // Release the pinned plan only after a completed commit; a refused admission
    // (stale/reused id/source change) keeps it so the caller may retry, and the
    // plan's own expiry still bounds memory.
    if (receipt && (receipt->state == CommitState::Committed || receipt->state == CommitState::Unchanged))
        service.forget(analysis.plan.id);
    if (!receipt) {
        out.validation = admission.report();
        return out;
    }
    out.receipt = std::move(*receipt);
    out.validation = out.receipt->validation;
    out.locator = catalogOperationLocator(store.rootId(), operationId);
    DefinitionRef installed;
    if (out.receipt->result.isObject() && readDefinitionRef(out.receipt->result["ref"], installed))
        out.package = installed;
    return out;
}
#endif

// ---------------------------------------------------------------------------
// Uninstall
// ---------------------------------------------------------------------------

CatalogUninstallPlan planCatalogUninstall(const LibraryView& view, const DefinitionRef& package,
                                          const std::vector<DefinitionRef>& documentRefs,
                                          ResourceIssues& issues) {
    CatalogUninstallPlan out;
    out.package = package;
    out.expected = view.version;
    out.generation = view.generation;
    if (package.kind != ResourceKind::CatalogBundle) {
        issues.add("NOT_A_CATALOG_BUNDLE", "/package");
        out.validation = issues.report();
        return out;
    }
    if (!view.registry.exact(package)) {
        issues.add("CATALOG_NOT_INSTALLED", "/package", package.id);
        out.validation = issues.report();
        return out;
    }
    const auto ownership = view.bundleDependencies.find(package);
    if (ownership == view.bundleDependencies.end()) {
        issues.add("CATALOG_OWNERSHIP_MISSING", "/package", package.id);
        out.validation = issues.report();
        return out;
    }
    const std::set<DefinitionRef> documents(documentRefs.begin(), documentRefs.end());
    // A document that lists the catalog itself cannot lose it: the snapshot would
    // stop resolving even though its own member closures stay readable.
    if (documents.count(package)) {
        issues.add("CATALOG_IN_USE_BY_DOCUMENT", "/package", package.id);
        out.validation = issues.report();
        return out;
    }
    out.dependencies = ownership->second;
    for (const auto& ref : ownership->second) {
        CatalogRetainedRef retain;
        retain.ref = ref;
        const auto entry = view.registry.entries().find(ref);
        const auto owners = otherOwners(view, package, ref);
        if (entry != view.registry.entries().end() && entry->second.origin == ResourceOrigin::Builtin) {
            retain.reason = CatalogRetainReason::Builtin;
            out.retained.push_back(std::move(retain));
            continue;
        }
        // A standalone user registration is not package-owned, even when this
        // package also lists it: removing it would delete an explicit resource.
        if (entry != view.registry.entries().end() && entry->second.origin == ResourceOrigin::User) {
            retain.reason = CatalogRetainReason::ExplicitlyInstalled;
            out.retained.push_back(std::move(retain));
            continue;
        }
        if (!owners.empty()) {
            retain.reason = CatalogRetainReason::ReferencedByPackage;
            retain.owners = owners;
            out.retained.push_back(std::move(retain));
            continue;
        }
        if (documents.count(ref)) {
            retain.reason = CatalogRetainReason::ReferencedByDocument;
            out.retained.push_back(std::move(retain));
            continue;
        }
        if (selectedIn(view, ref)) {
            // Clearing a selection is a separate durable change; until the store
            // can publish it in the same generation the ref is kept.
            retain.reason = CatalogRetainReason::ActiveSelection;
            out.retained.push_back(std::move(retain));
            continue;
        }
        out.removable.push_back(ref);
    }
    out.validation = issues.report();
    return out;
}

#if defined(PV_NATIVE_STORAGE)
CatalogUninstallOutcome commitCatalogUninstall(LibraryStore& store, const CatalogUninstallPlan& plan,
                                               std::string operationId) {
    CatalogUninstallOutcome out;
    ResourceIssues issues;
    if (!plan.ok()) {
        out.validation = plan.validation;
        if (out.validation.errorCount == 0) issues.add("CATALOG_UNINSTALL_PLAN_INVALID", "/package");
        out.validation = issues.report();
        return out;
    }
    if (operationId.empty()) {
        issues.add("INVALID_OPERATION_ID", "/operation_id");
        out.validation = issues.report();
        return out;
    }
    auto view = store.read(issues);
    if (!view) {
        out.validation = issues.report();
        return out;
    }
    // The plan binds the exact library revision/generation it was computed from.
    if (view->version.dataRootId != plan.expected.dataRootId || view->version.revision != plan.expected.revision ||
        view->generation != plan.generation) {
        issues.add("STALE_LIBRARY_BINDING", "/expected");
        out.validation = issues.report();
        return out;
    }
    if (!view->registry.exact(plan.package)) {
        issues.add("CATALOG_NOT_INSTALLED", "/package", plan.package.id);
        out.validation = issues.report();
        return out;
    }
    const auto ownership = view->bundleDependencies.find(plan.package);
    if (ownership == view->bundleDependencies.end() || ownership->second != plan.dependencies) {
        issues.add("CATALOG_OWNERSHIP_MISMATCH", "/package");
        out.validation = issues.report();
        return out;
    }
    // Recheck the retention rule against the live view so a concurrent install
    // that started sharing a dependency is not removed.
    for (const auto& ref : plan.removable) {
        const auto entry = view->registry.entries().find(ref);
        const bool shared = !otherOwners(*view, plan.package, ref).empty();
        const bool active = selectedIn(*view, ref);
        const bool standalone = entry != view->registry.entries().end() &&
                                (entry->second.origin == ResourceOrigin::User ||
                                 entry->second.origin == ResourceOrigin::Builtin);
        if (shared || active || standalone) {
            issues.add("CATALOG_UNINSTALL_UNSAFE", "/removable", ref.id);
            out.validation = issues.report();
            return out;
        }
    }
    // T05's public store API publishes additions and selection changes only; it
    // has no commit that drops a package registration and its unshared closure.
    // Refuse instead of editing the index or deleting blobs behind the store.
    issues.add("UNINSTALL_REQUIRES_STORE_REMOVAL", "/operation_id",
               "the T05 index commit cannot remove a package registration; a durable uninstall needs a "
               "store-side removal commit that publishes the index generation atomically",
               Severity::Error);
    out.validation = issues.report();
    out.performed = false;
    return out;
}
#endif

} // namespace pv
