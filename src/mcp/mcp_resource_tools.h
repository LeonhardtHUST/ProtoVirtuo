// ProtoVirtuo — MCP adapters for the library, template/component, settings and
// transaction (undo/redo) domains (T14B).
//
// Every handler here is a thin adapter: it parses the tool arguments, calls the
// domain service that already owns the behaviour and renders that result. There
// is no second resource parser, validator, planner or commit path:
//
//   * validation/planning/commit  -> T04 ResourceService + ImportPlan
//   * durable index commit        -> T05 LibraryStore (receipt/locator/replay)
//   * conflict policy and bundles -> T11 catalog planner
//   * document transactions       -> T14A CommandService / T14C session ledger
//   * assembly capture/insertion  -> T12 assembly commands and pure builder
//
// The module is header-only on purpose: CMakeLists.txt is outside this task's
// write lease (lead-owned shared entry), exactly like src/document_session.h.
//
// Result contract: a handler returns a `ResourceToolResult`. On failure the
// caller (src/mcp.cpp) maps `failure` onto the existing MCP domain-issue channel
// (isError + structured issues), so typing and protocol layering stay in one
// place. Effects/declared schemas live in the single ToolSpec table
// (src/mcp/mcp_schemas.h).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "commands/assembly_commands.h"
#include "commands/command_service.h"
#include "commands/operation_registry.h"
#include "doc.h"
#include "document_session.h"
#include "json.h"
#include "mcp/mcp_schemas.h"

#include "geometry/placement.h"

#if defined(PV_NATIVE_STORAGE)
#include <SDL3/SDL.h>

#include "partmodels.h"
#include "resources/assembly_bundle.h"
#include "resources/builtin_templates.h"
#include "resources/catalog_bundle.h"
#include "resources/resource_registry.h"
#include "resources/resource_service.h"
#include "resources/resource_validation.h"
#include "resources/template_model.h"
#include "storage/app_paths.h"
#include "storage/library_store.h"
#endif

namespace pv {
namespace mcp {

// ---------------------------------------------------------------------------
// Result and context
// ---------------------------------------------------------------------------

// A domain failure (never a protocol failure): the caller renders it as an MCP
// tool result with isError=true and one structured issue.
struct ResourceToolFailure {
    std::string code = "RESOURCE_TOOL_REJECTED";
    std::string pointer;
    std::string message;
    std::string severity = "error";
};

struct ResourceToolResult {
    bool ok = true;
    Json value = Json::object();
    ResourceToolFailure failure;

    static ResourceToolResult success(Json value) {
        ResourceToolResult result;
        result.value = std::move(value);
        return result;
    }
    static ResourceToolResult failureOf(std::string code, std::string pointer, std::string message,
                                        std::string severity = "error") {
        ResourceToolResult result;
        result.ok = false;
        result.failure = ResourceToolFailure{std::move(code), std::move(pointer), std::move(message), std::move(severity)};
        return result;
    }
};

// What the adapter may use of the hosting server. The server owns the document,
// the command service and the T14C ledger; this adapter only routes into them.
struct ResourceToolContext {
    Document& document;
    CommandService& commands;
    CommandHooks hooks;  // before/after/replaced presentation hooks (GUI redraw, checkpoint)
    DocumentOperationSession& operations;
    // The explicit transport target of this tools/call (T14C), when the caller
    // bound one. Absent for legacy callers: the adapter then binds to the live
    // document, exactly like the document-command ledger does.
    std::function<std::optional<DocumentTarget>()> boundTarget;
};

[[noreturn]] inline void resourceFail(std::string code, std::string pointer, std::string message,
                                      std::string severity = "error") {
    throw ResourceToolFailure{std::move(code), std::move(pointer), std::move(message), std::move(severity)};
}

// ---------------------------------------------------------------------------
// Small JSON helpers (argument reading is already type-checked by the ToolSpec)
// ---------------------------------------------------------------------------

inline std::string wireKind(ResourceKind kind) {
    // The contract's wire names; definitionRefJson uses the same table.
    switch (kind) {
        case ResourceKind::Template: return "template";
        case ResourceKind::Component: return "component";
        case ResourceKind::CatalogBundle: return "catalog_bundle";
        case ResourceKind::AssemblyBundle: return "assembly_bundle";
        default: return "";
    }
}

inline std::string wireOrigin(ResourceOrigin origin) {
    switch (origin) {
        case ResourceOrigin::Builtin: return "builtin";
        case ResourceOrigin::User: return "user";
        case ResourceOrigin::Bundle: return "bundle";
        case ResourceOrigin::Document: return "document";
    }
    return "user";
}

inline Json refValue(const DefinitionRef& ref) { return definitionRefJson(ref); }

inline DefinitionRef requireRef(const Json& value, const std::string& pointer) {
    DefinitionRef ref;
    if (!readDefinitionRef(value, ref))
        resourceFail("INVALID_DEFINITION_REF", pointer.empty() ? "/ref" : pointer,
                     "a reference is exactly {kind,id,content_hash,variant}");
    return ref;
}

inline std::optional<DefinitionRef> optionalRef(const Json& value, const std::string& pointer) {
    if (!value.isObject()) return std::nullopt;
    return requireRef(value, pointer);
}

// The shared bounded issue page (T12 renderer: 20 rows by default, with the
// total count and a next cursor when truncated).
inline Json issuePage(const ValidationReport& report, int limit = 20) {
    return pv::validationReportJson(report, limit);
}

inline void appendIssues(const ValidationReport& from, ResourceIssues& into) {
    for (const ValidationIssue& issue : from.issues)
        into.add(issue.code, issue.jsonPointer, issue.message, issue.severity);
}

inline std::string lowerText(std::string value) {
    for (char& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return value;
}

inline std::size_t clampLimit(const Json& value, std::size_t fallback = 50, std::size_t maximum = 200) {
    if (!value.isNumber()) return fallback;
    const double n = value.num();
    if (n <= 0) return fallback;
    return std::min(static_cast<std::size_t>(n), maximum);
}

inline std::string digestOf(std::string_view bytes) { return pv::sha256(bytes); }

// A library receipt in the contract's shared receipt shape (receipt_version 1).
inline Json libraryReceiptJson(const OperationReceipt& receipt) {
    Json value = Json::object();
    value.set("receipt_version", kOperationReceiptVersion);
    value.set("locator", registry_detail::locatorJson(receipt.key));
    value.set("request_digest", receipt.requestDigest ? Json(*receipt.requestDigest) : Json());
    value.set("state", commitStateName(receipt.state));
    value.set("changed", receipt.changed);
    value.set("before_revision", registry_detail::optionalNumber(receipt.before));
    value.set("after_revision", registry_detail::optionalNumber(receipt.after));
    value.set("result", receipt.result);
    return value;
}

// ---------------------------------------------------------------------------
// Stable pagination cursors
// ---------------------------------------------------------------------------
//
// A cursor is the canonical JSON of its bounds plus a truncated digest of those
// bytes, so a caller can never hand back a cursor that was not produced here. It
// binds the tool, the normalized filters, the exact library revision/generation
// and the total count it was computed from: when the library changes between two
// pages the next page fails with STALE_CURSOR instead of silently skipping or
// repeating rows. Walking all pages therefore visits every row exactly once.
struct CursorBounds {
    std::string tool;
    std::string filter;
    Revision revision = 0;
    Revision generation = 0;
    std::size_t offset = 0;
    std::size_t total = 0;
};

inline std::string encodeCursor(const CursorBounds& bounds) {
    Json payload = Json::object();
    payload.set("v", 1);
    payload.set("tool", bounds.tool);
    payload.set("filter", bounds.filter);
    payload.set("revision", static_cast<double>(bounds.revision));
    payload.set("generation", static_cast<double>(bounds.generation));
    payload.set("offset", static_cast<double>(bounds.offset));
    payload.set("total", static_cast<double>(bounds.total));
    std::string bytes;
    if (!payload.canonicalize(bytes)) resourceFail("CURSOR_UNAVAILABLE", "/cursor", "the cursor could not be encoded");
    const std::string check = digestOf(bytes).substr(0, 16);
    return bytes + "." + check;
}

inline CursorBounds decodeCursor(const std::string& cursor, const std::string& tool, const std::string& filter) {
    const auto dot = cursor.rfind('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 >= cursor.size())
        resourceFail("INVALID_CURSOR", "/cursor", "the pagination cursor is malformed");
    const std::string bytes = cursor.substr(0, dot);
    const std::string check = cursor.substr(dot + 1);
    if (digestOf(bytes).substr(0, 16) != check)
        resourceFail("INVALID_CURSOR", "/cursor", "the pagination cursor was not produced by this server");
    Json payload;
    StrictJsonError error;
    if (!Json::parseStrict(bytes, payload, error))
        resourceFail("INVALID_CURSOR", "/cursor", "the pagination cursor is malformed");
    CursorBounds bounds;
    bounds.tool = payload["tool"].str();
    bounds.filter = payload["filter"].str();
    for (const auto& key : {"revision", "generation", "offset", "total"}) {
        if (!payload[key].exactSafeInteger() || payload[key].num() < 0)
            resourceFail("INVALID_CURSOR", "/cursor", "the pagination cursor is malformed");
    }
    bounds.revision = static_cast<Revision>(payload["revision"].num());
    bounds.generation = static_cast<Revision>(payload["generation"].num());
    bounds.offset = static_cast<std::size_t>(payload["offset"].num());
    bounds.total = static_cast<std::size_t>(payload["total"].num());
    if (bounds.tool != tool)
        resourceFail("STALE_CURSOR", "/cursor", "the cursor belongs to another tool");
    if (bounds.filter != filter)
        resourceFail("STALE_CURSOR", "/cursor", "the cursor belongs to a different query");
    return bounds;
}

// One bounded page of a stable, fully ordered row set. `rows` must already be in
// the deterministic order the cursor offsets refer to.
struct StablePage {
    Json items = Json::array();
    std::size_t total = 0;
    std::size_t offset = 0;
    std::size_t returned = 0;
    std::optional<std::string> nextCursor;
};

inline StablePage paginate(const std::vector<Json>& rows, const Json& args, const std::string& tool,
                           const std::string& filter, Revision revision, Revision generation) {
    StablePage page;
    page.total = rows.size();
    std::size_t limit = clampLimit(args["limit"]);
    if (args.has("cursor") && args["cursor"].isString() && !args["cursor"].str().empty()) {
        const CursorBounds bounds = decodeCursor(args["cursor"].str(), tool, filter);
        if (bounds.revision != revision || bounds.generation != generation || bounds.total != page.total)
            resourceFail("STALE_CURSOR", "/cursor", "the library changed since that cursor was issued; restart the listing");
        page.offset = bounds.offset;
    }
    if (page.offset > page.total)
        resourceFail("INVALID_CURSOR", "/cursor", "the cursor points past the end of the listing");
    const std::size_t end = std::min(page.offset + limit, page.total);
    Json items = Json::array();
    for (std::size_t i = page.offset; i < end; ++i) items.push(rows[i]);
    page.items = std::move(items);
    page.returned = end - page.offset;
    if (end < page.total) {
        CursorBounds next;
        next.tool = tool;
        next.filter = filter;
        next.revision = revision;
        next.generation = generation;
        next.offset = end;
        next.total = page.total;
        page.nextCursor = encodeCursor(next);
    }
    return page;
}

// ---------------------------------------------------------------------------
// Transaction journal (undo/redo of adapter transaction batches)
// ---------------------------------------------------------------------------
//
// The GUI owns its undo stack (app.h) and the live bridge forwards receipt-
// targeted undo there (T13). A standalone MCP server has no GUI stack at all, so
// this session keeps the exact before/after snapshots of the transactions it
// executed itself. `undo_transaction` then restores through the domain entry
// points: T14C `DocumentOperationSession::undoTargeted` selects the receipt at
// the current boundary (a moved target is refused, never overwritten) and
// `Document::restoreSnapshot` commits the restore as a normal transaction, so a
// redo/undo pair keeps a monotonic revision.
struct JournalEntry {
    OperationKey key;
    std::string before;   // snapshot before the transaction
    std::string after;    // snapshot after the transaction
    Revision afterRevision = 0;    // the receipt's own after revision
    Revision appliedRevision = 0;  // where the applied snapshot currently sits
    Revision undoRevision = 0;     // where the undone snapshot currently sits (0: applied)
    Json result = Json::object();
    long long recordedAtMs = 0;
};

inline constexpr std::size_t kMaxJournalEntries = 32;

// ---------------------------------------------------------------------------
// The adapter
// ---------------------------------------------------------------------------

// The T14B library/settings/undo adapter. One instance per hosting server: the
// journal must belong to the document it edited, and the library session must
// keep the same T04 ResourceService its plans are pinned in.
class ResourceTools {
public:
    struct LibraryAdapter;  // native storage only; defined below

    explicit ResourceTools(Document& document) : document_(document) {}

    // Which tool names this module (with mcp_bundle_tools.h) serves.
    static bool handles(const std::string& name);
    static bool handlesLibrary(const std::string& name);
    static bool handlesBundle(const std::string& name);

    // Dispatch for the library/template/component/settings/transaction surface.
    ResourceToolResult call(const std::string& name, const Json& args, ResourceToolContext& context);

    // Accessors for the catalog/assembly adapter (mcp_bundle_tools.h).
    Document& document() { return document_; }
    LibraryAdapter* library() { return library_.get(); }
    LibraryAdapter* ensureLibrary();
    std::map<std::string, Json>& pendingPlans() { return pendingPlans_; }
    std::deque<JournalEntry>& journal() { return journal_; }

    // Records the exact before/after snapshots of a transaction the adapter
    // executed, so `undo_transaction` can restore it.
    void recordTransaction(const OperationKey& key, std::string before, std::string after,
                           Revision afterRevision, Json result);
    JournalEntry* findTransaction(const OperationKey& key);
    // The receipt of a transaction this adapter committed, if the ledger still
    // holds it (used to replay the original payload).
    static std::optional<DocumentOperationRecord> receiptOf(DocumentOperationSession& operations,
                                                            const OperationKey& key);

private:
    ResourceToolResult listLibrary(const Json& args, ResourceToolContext& context);
    ResourceToolResult getLibrary(const Json& args, ResourceToolContext& context);
    ResourceToolResult validateResourceTool(const Json& args, ResourceToolContext& context);
    ResourceToolResult planImport(const Json& args, ResourceToolContext& context);
    ResourceToolResult commitImport(const Json& args, ResourceToolContext& context);
    ResourceToolResult exportResource(const Json& args, ResourceToolContext& context);
    ResourceToolResult removeResource(const Json& args, ResourceToolContext& context);
    ResourceToolResult getSettings(const Json& args, ResourceToolContext& context);
    ResourceToolResult setSettings(const Json& args, ResourceToolContext& context);
    ResourceToolResult undoTransaction(const Json& args, ResourceToolContext& context);
    ResourceToolResult redoTransaction(const Json& args, ResourceToolContext& context);
    ResourceToolResult analyzePlacementTool(const Json& args, ResourceToolContext& context);

    Document& document_;
    std::shared_ptr<LibraryAdapter> library_;
    std::map<std::string, Json> pendingPlans_;  // plan_id -> the exact preview payload (metadata)
    std::deque<JournalEntry> journal_;
    std::map<std::string, Json> transactionReplays_;  // undo/redo operation id -> result
};

#if defined(PV_NATIVE_STORAGE)

// ---------------------------------------------------------------------------
// Library session: the exact T05 store under the T05-resolved data root
// ---------------------------------------------------------------------------
//
// The root is resolved through the storage domain, never guessed here: an
// explicit PV_DATA_DIR override is used as-is (and its failure is reported, it
// never falls through to production data), otherwise T05's app-root settings
// (effective and pending data root) are honoured exactly like a GUI start, minus
// the cutover callback: a pending root stays pending until a reviewed cutover.
struct ResourceTools::LibraryAdapter {
    bool available = false;
    bool opened = false;
    std::string unavailableCode;
    std::string unavailableMessage;
    std::optional<AppStorage> storage;
    // A pending data root written by this process: the on-disk setting is read at
    // startup only, so a later read in the same session reports it from here.
    std::optional<std::filesystem::path> pendingWritten;
    ResourceService service;
    // Bundle closure rows are document projections, so a bundle source is validated
    // with the same resolved-legacy switch trusted storage uses on reopen. An
    // author-supplied component/template stays on the strict service: it may never
    // claim the reserved legacy namespace.
    ResourceService trustedService;
    std::optional<LibraryView> lastView;
    std::map<std::string, CatalogImportAnalysis> analyses;  // catalog previews T11 needs at install

    LibraryAdapter() : service(defaultOptions()), trustedService(trustedOptions()) {}

    static ResourceValidationOptions defaultOptions() {
        ResourceValidationOptions options = classicPartResourceOptions();
        options.normalizeTemplate = pv::normalizeTemplate;
        const ResourceValidationOptions assembly = assemblyBundleValidationOptions();
        options.validateDomain = assembly.validateDomain;
        return options;
    }

    // Trusted closure rows: previously validated document projections, never a
    // route for author-supplied alias registration. Shared by bundle sources,
    // installed-bundle exports and manifest builds.
    static ResourceValidationOptions trustedOptions() {
        ResourceValidationOptions options = defaultOptions();
        options.allowResolvedLegacy = true;
        return options;
    }

    // Opens the store once; every later call reuses the same resource service so
    // a plan pinned at preview time is still resolvable at commit time.
    bool ensure(ResourceIssues& issues) {
        if (opened) return available;
        opened = true;
        char* prefs = SDL_GetPrefPath("designElectronics", "designElectronics");
        if (!prefs) {
            unavailableCode = "APP_ROOT_UNAVAILABLE";
            unavailableMessage = "the platform did not provide an application preferences directory";
            return false;
        }
        const std::unique_ptr<char, decltype(&SDL_free)> prefsPath(prefs, &SDL_free);
        LibraryStoreOptions storeOptions;
        storeOptions.recoveryValidation = defaultOptions();
        auto templates = loadBuiltinTemplates(issues);
        if (!templates) {
            unavailableCode = issues.report().issues.empty() ? "BUILTIN_TEMPLATES_INVALID"
                                                             : issues.report().issues.front().code;
            unavailableMessage = "the compiled-in board templates did not validate";
            return false;
        }
        storeOptions.builtins = std::move(*templates);
        ResourceIssues openIssues;
        storage = openAppStorage(std::filesystem::u8path(std::string(prefsPath.get())),
                                 AppEnvironment::capture(), storeOptions, {}, openIssues);
        if (!storage) {
            const ValidationReport report = openIssues.report();
            unavailableCode = report.issues.empty() ? "LIBRARY_UNAVAILABLE" : report.issues.front().code;
            unavailableMessage = report.issues.empty() ? "the transactional library did not open"
                                                       : report.issues.front().message;
            appendIssues(report, issues);
            return false;
        }
        appendIssues(storage->pendingValidation.issues.empty() ? ValidationReport{} : storage->pendingValidation, issues);
        available = true;
        return true;
    }

    LibraryStore& store() { return *storage->library; }

    LibraryView& view(ResourceIssues& issues) {
        auto next = store().read(issues);
        if (!next) resourceFail(issues.report().issues.empty() ? "LIBRARY_READ_FAILED"
                                                              : issues.report().issues.front().code,
                                "", issues.report().issues.empty() ? "the library index could not be read"
                                                                    : issues.report().issues.front().message);
        lastView = std::move(*next);
        return *lastView;
    }

    Json info(const LibraryView& view) {
        Json value = Json::object();
        value.set("data_root_id", view.version.dataRootId);
        value.set("revision", static_cast<double>(view.version.revision));
        value.set("generation", static_cast<double>(view.generation));
        return value;
    }

    Json info() {  // for a plan/receipt whose store state is the current one
        ResourceIssues issues;
        return info(view(issues));
    }
};

inline Json planInfo(const ImportPlan& plan) {
    Json value = Json::object();
    value.set("expected", [&] {
        Json expected = Json::object();
        expected.set("data_root_id", plan.expected.dataRootId);
        expected.set("revision", static_cast<double>(plan.expected.revision));
        return expected;
    }());
    value.set("input_digest", plan.inputDigest);
    value.set("normalized_digest", plan.normalizedDigest);
    return value;
}

inline Json refsValue(const std::vector<DefinitionRef>& refs) {
    Json value = Json::array();
    for (const DefinitionRef& ref : refs) value.push(refValue(ref));
    return value;
}

// A caller-supplied `{ref, decision, active_before?, copy_id?}` row turned into the
// T04 choice. Omitting active_before binds the *currently inspected* active ref of
// that logical id: T04 still refuses the plan when that value changed between the
// inspection and this request, so the decision can never silently replace a newer
// selection. A caller that inspected an older view passes active_before explicitly.
inline RequestedImportChoices choicesFromArgs(const Json& resolutions,
                                              const ResourceRegistry* registry = nullptr) {
    RequestedImportChoices choices;
    if (!resolutions.isArray()) return choices;
    for (std::size_t i = 0; i < resolutions.size(); ++i) {
        const Json& row = resolutions[i];
        const DefinitionRef ref = requireRef(row["ref"], pointerChild("/resolutions", i) + "/ref");
        const std::string decision = row["decision"].str();
        RequestedImportChoice choice;
        if (decision == "keep_existing") choice.decision = ImportDecision::KeepExisting;
        else if (decision == "install_inactive") choice.decision = ImportDecision::InstallInactive;
        else if (decision == "set_active") choice.decision = ImportDecision::SetActive;
        else if (decision == "copy_as_new") choice.decision = ImportDecision::CopyAsNewId;
        else if (decision == "reject") choice.decision = ImportDecision::Reject;
        else resourceFail("INVALID_IMPORT_DECISION", pointerChild(pointerChild("/resolutions", i), "decision"),
                          "decision must be keep_existing, install_inactive, set_active, copy_as_new or reject");
        if (row.has("active_before"))
            choice.activeBefore = requireRef(row["active_before"], pointerChild(pointerChild("/resolutions", i), "active_before"));
        else if (registry)
            choice.activeBefore = registry->active(logicalResource(ref));
        choice.copyId = row["copy_id"].str();
        choices.emplace(ref, std::move(choice));
    }
    return choices;
}

// Exact source: exactly one bounded source (inline bytes or a path).
struct SourceSpec {
    ResourceSource source;
    std::string bytes;
};

inline SourceSpec sourceFromArgs(const Json& args, bool required = true) {
    SourceSpec spec;
    const Json& source = args["source"];
    const bool hasInline = source.has("inline");
    const bool hasPath = source.has("path");
    if (!hasInline && !hasPath) {
        if (required) resourceFail("EXCLUSIVE_SOURCE", "/source", "give exactly one of source.inline or source.path");
        return spec;
    }
    if (hasInline && hasPath)
        resourceFail("EXCLUSIVE_SOURCE", "/source", "give exactly one of source.inline or source.path");
    if (hasInline) {
        spec.bytes = source["inline"].str();
        spec.source = InlineResource{source["inline"].str()};
        return spec;
    }
    const std::string path = source["path"].str();
    if (path.empty()) resourceFail("INVALID_SOURCE", "/source/path", "source.path cannot be empty");
    spec.source = PathResource{std::filesystem::u8path(path)};
    return spec;
}

inline ResourceSnapshot requireInstalled(const LibraryView& view, const DefinitionRef& ref) {
    const auto snapshot = view.registry.exact(ref);
    if (!snapshot)
        resourceFail("UNRESOLVED_DEFINITION_REF", "/ref",
                     "no installed definition matches that exact reference (kind, id, content_hash, variant)");
    return snapshot;
}

inline std::string projectionText(const Json& projection, const char* key) {
    const Json& meta = projection["meta"];
    return meta[key].str();
}

// The list/get row of one installed definition. `summary` is derived from the
// same descriptor the `descriptor` section returns, so `full` and `summary` can
// never disagree.
inline Json resourceSummary(const LibraryView& view, const DefinitionRef& ref, const ResourceSnapshot& snapshot,
                            ResourceOrigin origin) {
    Json value = Json::object();
    value.set("ref", refValue(ref));
    value.set("origin", wireOrigin(origin));
    value.set("active", view.registry.active(logicalResource(ref)) == std::optional<DefinitionRef>(ref));
    const Json& projection = snapshot->projection();
    const std::string name = projectionText(projection, "name");
    const std::string version = projectionText(projection, "version");
    const std::string description = projectionText(projection, "description");
    if (!name.empty()) value.set("name", name);
    if (!version.empty()) value.set("version", version);
    if (!description.empty()) value.set("description", description);
    value.set("bytes", static_cast<double>(snapshot->canonicalBytes().size()));
    if (ref.kind == ResourceKind::CatalogBundle && projection["members"].isArray())
        value.set("members", static_cast<double>(projection["members"].size()));
    if (ref.kind == ResourceKind::CatalogBundle || ref.kind == ResourceKind::AssemblyBundle) {
        const auto owned = view.bundleDependencies.find(ref);
        value.set("dependencies",
                  static_cast<double>(owned == view.bundleDependencies.end() ? 0 : owned->second.size()));
    }
    return value;
}

// The durable commit of one prepared T04 plan through T05: durable-replay lookup
// first (a retry after a lost response never re-installs), then the pinned batch
// and the single authoritative index commit.
inline std::optional<OperationReceipt> commitPreparedPlan(LibraryStore& store, ResourceService& service,
                                                          const ImportPlan& plan, const std::string& operationId,
                                                          ResourceIssues& issues) {
    if (operationId.empty()) {
        issues.add("INVALID_OPERATION_ID", "/operation_id", "a durable library write needs an explicit operation id");
        return std::nullopt;
    }
    OperationRequest request;
    request.key = OperationKey{LibraryIdentity{store.rootId()}, operationId};
    request.command = kLibraryCommitImportCommand;
    request.expectedRevision = plan.expected.revision;
    request.planId = plan.id;
    request.arguments = Json::object();
    ResourceIssues admission;
    if (auto replay = store.lookup(request.key, admission)) {
        const auto digest = libraryRequestDigest(request, admission);
        if (digest && replay->requestDigest && *digest == *replay->requestDigest) return *replay;
    }
    auto batch = service.pin(plan.id, issues);
    if (!batch) return std::nullopt;
    auto receipt = store.commitImport(request, batch, admission);
    if (receipt && (receipt->state == CommitState::Committed || receipt->state == CommitState::Unchanged))
        service.forget(plan.id);
    if (!receipt) {
        appendIssues(admission.report(), issues);
        return std::nullopt;
    }
    appendIssues(receipt->validation, issues);
    return receipt;
}

#endif  // PV_NATIVE_STORAGE

// ---------------------------------------------------------------------------
// Tool name table (kept with the adapter so names and handlers cannot drift)
// ---------------------------------------------------------------------------

inline bool ResourceTools::handlesLibrary(const std::string& name) {
#if !defined(PV_NATIVE_STORAGE)
    (void)name;
    return false;  // no transactional library in this build: the specs are not advertised either
#else
    static const std::set<std::string> names = {
        "library_list", "library_get", "library_validate", "library_plan_import",
        "library_commit_import", "library_export", "library_remove",
        "get_library_settings", "set_library_settings",
        "catalog_bundle_build", "catalog_bundle_analyze", "catalog_bundle_install",
        "catalog_bundle_export", "catalog_bundle_uninstall_plan",
    };
    return names.count(name) != 0;
#endif
}

inline bool ResourceTools::handlesBundle(const std::string& name) {
#if !defined(PV_NATIVE_STORAGE)
    // No transactional library in this build: only the document-domain bundle
    // tools (capture/insertion) are advertised.
    return name == "assembly_bundle_capture" || name == "assembly_bundle_insert";
#else
    static const std::set<std::string> names = {
        "catalog_bundle_build", "catalog_bundle_analyze", "catalog_bundle_install",
        "catalog_bundle_export", "catalog_bundle_uninstall_plan",
        "assembly_bundle_capture", "assembly_bundle_insert",
    };
    return names.count(name) != 0;
#endif
}

inline bool ResourceTools::handles(const std::string& name) {
#if !defined(PV_NATIVE_STORAGE)
    return name == "assembly_bundle_capture" || name == "assembly_bundle_insert" ||
           name == "undo_transaction" || name == "redo_transaction" || name == "analyze_placement";
#else
    static const std::set<std::string> names = {
        "library_list", "library_get", "library_validate", "library_plan_import",
        "library_commit_import", "library_export", "library_remove",
        "get_library_settings", "set_library_settings",
        "catalog_bundle_build", "catalog_bundle_analyze", "catalog_bundle_install",
        "catalog_bundle_export", "catalog_bundle_uninstall_plan",
        "assembly_bundle_capture", "assembly_bundle_insert",
        "undo_transaction", "redo_transaction", "analyze_placement",
    };
    return names.count(name) != 0;
#endif
}

// ---------------------------------------------------------------------------
// Adapter state
// ---------------------------------------------------------------------------

inline ResourceTools::LibraryAdapter* ResourceTools::ensureLibrary() {
#if defined(PV_NATIVE_STORAGE)
    if (!library_) library_ = std::make_shared<LibraryAdapter>();
    ResourceIssues issues;
    if (!library_->ensure(issues)) {
        std::string message = library_->unavailableMessage;
        if (message.empty()) message = "the transactional library is unavailable";
        std::string code = library_->unavailableCode;
        if (code.empty()) code = "LIBRARY_UNAVAILABLE";
        resourceFail(code, "", message);
    }
    return library_.get();
#else
    resourceFail("LIBRARY_UNAVAILABLE", "", "this build has no transactional library (web/mobile target)");
#endif
}

inline void ResourceTools::recordTransaction(const OperationKey& key, std::string before, std::string after,
                                             Revision afterRevision, Json result) {
    if (!std::holds_alternative<DocumentIdentity>(key.scope)) return;
    for (JournalEntry& entry : journal_)
        if (entry.key == key) {
            entry.before = std::move(before);
            entry.after = std::move(after);
            entry.afterRevision = afterRevision;
            entry.appliedRevision = afterRevision;
            entry.undoRevision = 0;
            entry.result = std::move(result);
            return;
        }
    JournalEntry entry;
    entry.key = key;
    entry.before = std::move(before);
    entry.after = std::move(after);
    entry.afterRevision = afterRevision;
    entry.appliedRevision = afterRevision;
    entry.result = std::move(result);
    entry.recordedAtMs = registry_detail::nowMs();
    journal_.push_back(std::move(entry));
    while (journal_.size() > kMaxJournalEntries) journal_.pop_front();
}

inline JournalEntry* ResourceTools::findTransaction(const OperationKey& key) {
    for (JournalEntry& entry : journal_)
        if (entry.key == key) return &entry;
    return nullptr;
}

inline std::optional<DocumentOperationRecord> ResourceTools::receiptOf(DocumentOperationSession& operations,
                                                                      const OperationKey& key) {
    return operations.query(key);
}

// ---------------------------------------------------------------------------
// Library tools
// ---------------------------------------------------------------------------

namespace resource_detail {

#if defined(PV_NATIVE_STORAGE)
// The exact bytes of the request source, read once for dispatch/digest. A path
// is still handed to T04 as a path so the plan keeps the external-source recheck.
inline std::string sourceBytes(const Json& args) {
    const Json& source = args["source"];
    if (source.has("inline")) return source["inline"].str();
    bool ok = false;
    std::string bytes = readTextFile(source["path"].str(), &ok);
    if (!ok) resourceFail("SOURCE_UNAVAILABLE", "/source/path", "cannot read the source file");
    return bytes;
}

// Dispatch on marker and version together (contract v1: a bundle is a bundle
// only for the exact `protovirtuo-bundle` v1 marker). Never guesses a kind.
inline std::string bundleKindOf(const std::string& bytes) {
    Json document;
    StrictJsonError error;
    if (!Json::parseStrict(bytes, document, error, kMaxResourceBytes)) return "";
    if (document["format"].str() != kBundleFormat) return "";
    if (!document["version"].exactSafeInteger() || document["version"].num() != kBundleVersion) return "";
    const std::string kind = document["kind"].str();
    return (kind == "catalog" || kind == "assembly") ? kind : "";
}

inline std::string filterDigest(const std::string& text) { return digestOf(text); }

// The exact library locator pair of a durable library operation (T11 helper: the
// contract's library scope plus the caller-owned operation id).
inline Json libraryLocator(const std::string& dataRootId, const std::string& operationId) {
    return catalogOperationLocator(dataRootId, operationId);
}

inline Json viewStamp(const LibraryView& view) {
    Json value = Json::object();
    value.set("data_root_id", view.version.dataRootId);
    value.set("revision", static_cast<double>(view.version.revision));
    value.set("generation", static_cast<double>(view.generation));
    return value;
}

inline Json planValue(const ImportPlan& plan) {
    Json value = Json::object();
    value.set("plan_id", plan.id);
    value.set("expected_library_revision", static_cast<double>(plan.expected.revision));
    value.set("data_root_id", plan.expected.dataRootId);
    value.set("input_digest", plan.inputDigest);
    value.set("normalized_digest", plan.normalizedDigest);
    return value;
}

// The service that pinned a plan must be the one that commits it: a PinnedBatch
// is only resolvable in the ResourceService that prepared it.
inline ResourceService& planService(ResourceTools::LibraryAdapter& library, const Json& pending) {
    return pending["trusted_closure"].boolean() ? library.trustedService : library.service;
}

// Presentation of T04's plan choices plus the registry's inspected candidates.
// This is not a second conflict policy: `choice.decision` and `resultingRef` come
// from T04's plan, the installed/active/builtin flags from the ready registry.
inline Json planChoicesValue(const LibraryView& view, const ImportPlan& plan) {
    Json rows = Json::array();
    for (const ImportChoice& choice : plan.choices) {
        const auto logical = logicalResource(choice.incoming);
        const auto candidates = view.registry.candidates(logical);
        Json row = Json::object();
        row.set("ref", refValue(choice.incoming));
        row.set("dependency", choice.incoming.kind != ResourceKind::CatalogBundle &&
                                  choice.incoming.kind != ResourceKind::AssemblyBundle);
        row.set("decision", [&] {
            switch (choice.decision) {
                case ImportDecision::KeepExisting: return std::string("keep_existing");
                case ImportDecision::InstallInactive: return std::string("install_inactive");
                case ImportDecision::SetActive: return std::string("set_active");
                case ImportDecision::CopyAsNewId: return std::string("copy_as_new");
                case ImportDecision::Reject: return std::string("reject");
            }
            return std::string("reject");
        }());
        if (choice.activeBefore) row.set("active_before", refValue(*choice.activeBefore));
        if (choice.resultingRef) row.set("resulting", refValue(*choice.resultingRef));
        if (!candidates.empty()) row.set("installed", refsValue(candidates));
        row.set("builtin", view.registry.hasBuiltin(logical));
        rows.push(std::move(row));
    }
    return rows;
}

inline Json planConflictsValue(const LibraryView& view, const ImportPlan& plan) {
    Json rows = Json::array();
    for (const ImportChoice& choice : plan.choices) {
        if (choice.decision != ImportDecision::Reject) continue;
        if (view.registry.exact(choice.incoming)) continue;
        const auto logical = logicalResource(choice.incoming);
        const auto candidates = view.registry.candidates(logical);
        const bool builtin = view.registry.hasBuiltin(logical);
        if (candidates.empty() && !builtin) continue;
        Json row = Json::object();
        row.set("ref", refValue(choice.incoming));
        row.set("installed", refsValue(candidates));
        if (choice.activeBefore) row.set("active_before", refValue(*choice.activeBefore));
        row.set("builtin", builtin);
        row.set("copy_allowed", true);
        row.set("replace_allowed", !builtin);
        rows.push(std::move(row));
    }
    return rows;
}

// Does the durable index already hold a receipt for this exact request? A retry
// after a lost response must report a replay instead of installing again.
inline std::optional<OperationReceipt> durableReplay(LibraryStore& store, const ImportPlan& plan,
                                                     const std::string& operationId) {
    OperationRequest request;
    request.key = OperationKey{LibraryIdentity{store.rootId()}, operationId};
    request.command = kLibraryCommitImportCommand;
    request.expectedRevision = plan.expected.revision;
    request.planId = plan.id;
    request.arguments = Json::object();
    ResourceIssues admission;
    auto replay = store.lookup(request.key, admission);
    if (!replay) return std::nullopt;
    const auto digest = libraryRequestDigest(request, admission);
    if (!digest || !replay->requestDigest || *digest != *replay->requestDigest) return std::nullopt;
    return *replay;
}

inline bool durableReplayPresent(LibraryStore& store, const ImportPlan& plan, const std::string& operationId) {
    return durableReplay(store, plan, operationId).has_value();
}

// The receipt of a previously committed plan operation, rendered like a fresh
// commit. Used when a retry arrives in a process that no longer holds the plan.
inline Json replayedCommitValue(LibraryStore& store, const OperationReceipt& receipt, const std::string& planId,
                                const std::string& operationId) {
    Json value = Json::object();
    value.set("plan_id", planId);
    value.set("operation_id", operationId);
    value.set("receipt", libraryReceiptJson(receipt));
    value.set("state", commitStateName(receipt.state));
    value.set("changed", receipt.changed);
    value.set("replayed", true);
    value.set("locator", libraryLocator(store.rootId(), operationId));
    DefinitionRef installed;
    if (receipt.result.isObject() && readDefinitionRef(receipt.result["ref"], installed))
        value.set("ref", refValue(installed));
    value.set("closure", Json::array());
    value.set("issues", issuePage(receipt.validation));
    return value;
}

inline Json retainedValue(const CatalogUninstallPlan& plan) {
    Json rows = Json::array();
    for (const CatalogRetainedRef& retained : plan.retained) {
        Json row = Json::object();
        row.set("ref", refValue(retained.ref));
        row.set("reason", catalogRetainReasonName(retained.reason));
        if (!retained.owners.empty()) row.set("owners", refsValue(retained.owners));
        rows.push(std::move(row));
    }
    return rows;
}
#endif  // PV_NATIVE_STORAGE

}  // namespace resource_detail

#if defined(PV_NATIVE_STORAGE)

inline ResourceToolResult ResourceTools::listLibrary(const Json& args, ResourceToolContext&) {
    LibraryAdapter* library = ensureLibrary();
    ResourceIssues issues;
    LibraryView& view = library->view(issues);
    const std::string kind = args["kind"].str();
    const std::string source = args["source"].str("all");
    const std::string query = lowerText(args["query"].str());
    Json filterJson = Json::object();
    filterJson.set("kind", kind);
    filterJson.set("source", source);
    filterJson.set("query", query);
    std::string filterBytes;
    if (!filterJson.canonicalize(filterBytes))
        resourceFail("CURSOR_UNAVAILABLE", "/query", "the query filter could not be normalized");
    const std::string filter = resource_detail::filterDigest(filterBytes);
    std::vector<Json> rows;
    for (const auto& item : view.registry.entries()) {
        const DefinitionRef& ref = item.first;
        const ResourceOrigin origin = item.second.origin;
        if (!kind.empty() && wireKind(ref.kind) != kind) continue;
        if (source != "all" && wireOrigin(origin) != source) continue;
        Json row = resourceSummary(view, ref, item.second.snapshot, origin);
        if (!query.empty()) {
            std::string haystack = lowerText(ref.id);
            for (const char* key : {"name", "version"}) haystack += " " + lowerText(row[key].str());
            if (haystack.find(query) == std::string::npos) continue;
        }
        rows.push_back(std::move(row));
    }
    const StablePage page = paginate(rows, args, "library_list", filter, view.version.revision, view.generation);
    Json value = Json::object();
    value.set("items", page.items);
    value.set("total", static_cast<double>(page.total));
    value.set("returned", static_cast<double>(page.returned));
    value.set("offset", static_cast<double>(page.offset));
    value.set("next_cursor", page.nextCursor ? Json(*page.nextCursor) : Json());
    value.set("library", resource_detail::viewStamp(view));
    return ResourceToolResult::success(std::move(value));
}

inline ResourceToolResult ResourceTools::getLibrary(const Json& args, ResourceToolContext&) {
    LibraryAdapter* library = ensureLibrary();
    ResourceIssues issues;
    LibraryView& view = library->view(issues);
    const DefinitionRef ref = requireRef(args["ref"], "/ref");
    const ResourceSnapshot snapshot = requireInstalled(view, ref);
    const auto entry = view.registry.entries().find(ref);
    const ResourceOrigin origin = entry == view.registry.entries().end() ? ResourceOrigin::User : entry->second.origin;
    std::set<std::string> sections;
    if (args["full"].boolean()) sections.insert("descriptor");
    for (const auto& section : args["sections"].items())
        if (section.isString()) sections.insert(section.str());
    if (sections.empty()) sections.insert("summary");
    const Json& projection = snapshot->projection();
    Json value = Json::object();
    value.set("ref", refValue(ref));
    value.set("summary", resourceSummary(view, ref, snapshot, origin));
    if (sections.count("metadata")) value.set("metadata", projection["meta"].isObject() ? projection["meta"] : Json::object());
    if (sections.count("variant")) value.set("variant", projection["variant"].isObject() ? projection["variant"] : Json::object());
    if (sections.count("electrical"))
        value.set("electrical", projection["electrical"].isObject() ? projection["electrical"] : Json::object());
    if (sections.count("assembly"))
        value.set("assembly", projection["assembly"].isObject() ? projection["assembly"] : Json::object());
    if (sections.count("descriptor")) value.set("descriptor", projection);
    if (sections.count("resources")) {
        const Json reference = refValue(ref);
        Json filterJson = Json::object();
        for (const auto& member : reference.members()) filterJson.set(member.first, member.second);
        std::string filterBytes;
        if (!filterJson.canonicalize(filterBytes))
            resourceFail("CURSOR_UNAVAILABLE", "/ref", "the reference could not be normalized");
        std::vector<Json> rows;
        for (const Json& row : projection["resources"].items()) {
            Json summary = Json::object();
            for (const char* key : {"kind", "id", "content_hash", "variant"})
                if (row.has(key)) summary.set(key, row[key]);
            const Json& document = row["document"];
            if (document["meta"].isObject()) {
                if (document["meta"].has("name")) summary.set("name", document["meta"]["name"]);
                if (document["meta"].has("version")) summary.set("version", document["meta"]["version"]);
            }
            rows.push_back(std::move(summary));
        }
        const StablePage page = paginate(rows, args, "library_get",
                                         resource_detail::filterDigest(filterBytes), view.version.revision,
                                         view.generation);
        Json closure = Json::object();
        closure.set("items", page.items);
        closure.set("total", static_cast<double>(page.total));
        closure.set("returned", static_cast<double>(page.returned));
        closure.set("offset", static_cast<double>(page.offset));
        closure.set("next_cursor", page.nextCursor ? Json(*page.nextCursor) : Json());
        value.set("resources", std::move(closure));
    }
    return ResourceToolResult::success(std::move(value));
}

inline ResourceToolResult ResourceTools::validateResourceTool(const Json& args, ResourceToolContext&) {
    ensureLibrary();
    (void)sourceFromArgs(args);  // exactly one bounded source
    const std::string bytes = resource_detail::sourceBytes(args);
    Json document;
    StrictJsonError error;
    if (!Json::parseStrict(bytes, document, error, kMaxResourceBytes))
        resourceFail(error.code.empty() ? "RESOURCE_DECODE_FAILED" : error.code, error.pointer,
                     "the source is not a valid resource (byte offset " + std::to_string(error.offset) + ")");
    ResourceIssues issues;
    const bool bundle = !resource_detail::bundleKindOf(bytes).empty();
    const ValidatedInput validated =
        validateResource(document, issues, bundle ? LibraryAdapter::trustedOptions() : LibraryAdapter::defaultOptions());
    Json value = Json::object();
    value.set("ok", issues.report().ok() && validated.root != nullptr);
    value.set("input_digest", digestOf(bytes));
    if (validated.root) {
        value.set("ref", refValue(validated.root->ref()));
        value.set("normalized_digest", validated.root->ref().contentHash);
        value.set("kind", wireKind(validated.root->ref().kind));
    }
    value.set("closure", [&] {
        Json rows = Json::array();
        for (const ResourceSnapshot& dependency : validated.dependencies) rows.push(refValue(dependency->ref()));
        return rows;
    }());
    value.set("issues", issuePage(issues.report()));
    return ResourceToolResult::success(std::move(value));
}

inline ResourceToolResult ResourceTools::planImport(const Json& args, ResourceToolContext&) {
    LibraryAdapter* library = ensureLibrary();
    ResourceIssues issues;
    LibraryView& view = library->view(issues);
    const SourceSpec spec = sourceFromArgs(args);
    const std::string bytes = resource_detail::sourceBytes(args);
    const Json& expected = args["expected_library_revision"];
    if (expected.isNumber() && expected.num() != static_cast<double>(view.version.revision))
        resourceFail("STALE_LIBRARY_BINDING", "/expected_library_revision",
                     "the library changed since this request was prepared");
    const RequestedImportChoices choices = choicesFromArgs(args["resolutions"], &view.registry);
    const std::string bundleKind = resource_detail::bundleKindOf(bytes);
    // A bundle's closure rows are validated document projections (the same switch
    // trusted storage uses on reopen); a plain component/template stays strict.
    ResourceService& service = bundleKind.empty() ? library->service : library->trustedService;
    Json value = Json::object();
    value.set("input_digest", digestOf(bytes));
    value.set("library", resource_detail::viewStamp(view));
    if (bundleKind == "catalog" && args["category"].str("auto") != "plain") {
        // Catalog/assembly bundles go through the T11 planner, which is T04's
        // plan plus the exact-ref conflict policy for a self-contained closure.
        CatalogImportAnalysis analysis = analyzeCatalogImport(library->trustedService, spec.source, view, choices);
        library->analyses[analysis.plan.id] = analysis;
        Json pending = resource_detail::planValue(analysis.plan);
        pending.set("category", "catalog");
        pending.set("trusted_closure", true);
        pending.set("bundle_kind", bundleKind);
        if (analysis.package.kind != ResourceKind::Invalid) pending.set("ref", refValue(analysis.package));
        pendingPlans_[analysis.plan.id] = pending;
        bool sawConflicts = !analysis.conflicts.empty();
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
        (void)sawConflicts;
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
        Json suggestions = Json::array();
        for (const auto& suggestion : suggestCatalogResolutions(analysis)) {
            Json row = Json::object();
            row.set("ref", refValue(suggestion.first));
            row.set("decision", "copy_as_new");
            suggestions.push(std::move(row));
        }
        value.set("plan_id", analysis.plan.id);
        value.set("ready", analysis.ready);
        value.set("category", "catalog");
        if (analysis.package.kind != ResourceKind::Invalid) value.set("ref", refValue(analysis.package));
        value.set("closure", refsValue(analysis.closure));
        value.set("reused", refsValue(analysis.reused));
        value.set("additions", refsValue(analysis.additions));
        value.set("conflicts", std::move(conflicts));
        value.set("entries", std::move(entries));
        value.set("suggestions", std::move(suggestions));
        value.set("issues", issuePage(analysis.plan.validation));
        return ResourceToolResult::success(std::move(value));
    }
    ImportPlan plan = service.preview(spec.source, view.version, view.registry, choices);
    if (!plan.id.empty()) {
        Json pending = resource_detail::planValue(plan);
        pending.set("category", "plain");
        pending.set("trusted_closure", bundleKind != "");
        if (!plan.choices.empty() && plan.choices.back().incoming.kind != ResourceKind::Invalid)
            pending.set("ref", refValue(plan.choices.back().incoming));
        pendingPlans_[plan.id] = pending;
        // Bounded retention: a prepared plan stays replayable for the session, but
        // a client that previews without committing cannot grow it without limit.
        while (pendingPlans_.size() > 64) pendingPlans_.erase(pendingPlans_.begin());
    }
    const Json conflicts = resource_detail::planConflictsValue(view, plan);
    value.set("plan_id", plan.id);
    value.set("ready", plan.validation.ok() && conflicts.size() == 0);
    value.set("category", "plain");
    if (!plan.choices.empty()) value.set("ref", refValue(plan.choices.back().incoming));
    value.set("closure", refsValue(plan.dependencyClosure));
    value.set("choices", resource_detail::planChoicesValue(view, plan));
    value.set("conflicts", conflicts);
    value.set("issues", issuePage(plan.validation));
    if (plan.id.empty()) {
        // T04 rejected the request before creating a plan: report the issues.
        value.set("ready", false);
    }
    return ResourceToolResult::success(std::move(value));
}

inline ResourceToolResult ResourceTools::commitImport(const Json& args, ResourceToolContext& context) {
    LibraryAdapter* library = ensureLibrary();
    ResourceIssues issues;
    LibraryView& view = library->view(issues);  // fresh store state; the commit re-checks it under the lock
    const std::string planId = args["plan_id"].str();
    const std::string operationId = args["operation_id"].str();
    const auto pending = pendingPlans_.find(planId);
    if (pending == pendingPlans_.end()) {
        // A retry after a lost response may arrive in another process: the durable
        // receipt is the authority, so look it up before reporting plan expiry.
        const Json& expectedRevision = args["expected_library_revision"];
        if (!operationId.empty() && expectedRevision.isNumber()) {
            ImportPlan retried;
            retried.id = planId;
            retried.expected.dataRootId = view.version.dataRootId;
            retried.expected.revision = static_cast<Revision>(expectedRevision.num());
            if (const auto replay = resource_detail::durableReplay(library->store(), retried, operationId))
                return ResourceToolResult::success(
                    resource_detail::replayedCommitValue(library->store(), *replay, planId, operationId));
        }
        resourceFail("PLAN_EXPIRED", "/plan_id",
                     "no prepared plan with that id in this session; run library_plan_import again");
    }
    const Json plan = pending->second;
    const Json& expected = args["expected_library_revision"];
    if (expected.isNumber() && expected.num() != plan["expected_library_revision"].num())
        resourceFail("STALE_LIBRARY_BINDING", "/expected_library_revision",
                     "the plan was prepared for another library revision");
    if (operationId.empty())
        resourceFail("INVALID_OPERATION_ID", "/operation_id", "a durable library write needs an explicit operation id");
    Json value = Json::object();
    value.set("plan_id", planId);
    value.set("operation_id", operationId);
    if (plan["category"].str() == "catalog") {
        const auto analysis = library->analyses.find(planId);
        if (analysis == library->analyses.end())
            resourceFail("PLAN_EXPIRED", "/plan_id", "the prepared catalog analysis is gone; re-run the preview");
        ImportPlan planValue;
        planValue.id = analysis->second.plan.id;
        planValue.expected = analysis->second.plan.expected;
        const bool replayed = resource_detail::durableReplayPresent(library->store(), planValue, operationId);
        CatalogInstallOutcome outcome = installCatalog(library->store(),
                                                       resource_detail::planService(*library, plan),
                                                       analysis->second, operationId);
        if (!outcome.ok()) {
            const ValidationReport report = outcome.validation;
            std::string code = "LIBRARY_COMMIT_REJECTED";
            std::string pointer;
            std::string message = "the catalog install was refused";
            if (!report.issues.empty()) {
                code = report.issues.front().code;
                pointer = report.issues.front().jsonPointer;
                message = report.issues.front().message.empty() ? code : report.issues.front().message;
            }
            ResourceToolResult failure = ResourceToolResult::failureOf(code, pointer, message);
            failure.value.set("issues", issuePage(report));
            return failure;
        }
        if (outcome.receipt) {
            value.set("receipt", libraryReceiptJson(*outcome.receipt));
            value.set("state", commitStateName(outcome.receipt->state));
            value.set("changed", outcome.receipt->changed);
        }
        value.set("replayed", replayed);
        value.set("locator", outcome.locator);
        value.set("ref", refValue(outcome.package));
        value.set("closure", refsValue(outcome.closure));
        value.set("issues", issuePage(outcome.receipt ? outcome.receipt->validation : outcome.validation));
        return ResourceToolResult::success(std::move(value));
    }
    ImportPlan prepared;
    prepared.id = planId;
    prepared.expected.dataRootId = plan["data_root_id"].str();
    prepared.expected.revision = static_cast<Revision>(plan["expected_library_revision"].num());
    prepared.normalizedDigest = plan["normalized_digest"].str();
    const bool replayed = resource_detail::durableReplayPresent(library->store(), prepared, operationId);
    ResourceIssues commitIssues;
    const auto receipt = commitPreparedPlan(library->store(), resource_detail::planService(*library, plan),
                                            prepared, operationId, commitIssues);
    if (!receipt) {
        const ValidationReport report = commitIssues.report();
        std::string code = "LIBRARY_COMMIT_REJECTED";
        std::string pointer;
        std::string message = "the library commit was refused";
        if (!report.issues.empty()) {
            code = report.issues.front().code;
            pointer = report.issues.front().jsonPointer;
            message = report.issues.front().message.empty() ? code : report.issues.front().message;
        }
        ResourceToolResult failure = ResourceToolResult::failureOf(code, pointer, message);
        failure.value.set("issues", issuePage(report));
        return failure;
    }
    value.set("receipt", libraryReceiptJson(*receipt));
    value.set("state", commitStateName(receipt->state));
    value.set("changed", receipt->changed);
    value.set("replayed", replayed);
    value.set("locator", resource_detail::libraryLocator(library->store().rootId(), operationId));
    DefinitionRef installed;
    if (receipt->result.isObject() && readDefinitionRef(receipt->result["ref"], installed))
        value.set("ref", refValue(installed));
    else if (plan.has("ref"))
        value.set("ref", plan["ref"]);
    value.set("issues", issuePage(receipt->validation));
    (void)context;
    return ResourceToolResult::success(std::move(value));
}

inline ResourceToolResult ResourceTools::exportResource(const Json& args, ResourceToolContext&) {
    LibraryAdapter* library = ensureLibrary();
    ResourceIssues issues;
    LibraryView& view = library->view(issues);
    std::string bytes;
    DefinitionRef ref;
    const bool fromSource = args["source"].isObject() && (args["source"].has("inline") || args["source"].has("path"));
    if (fromSource) {
        const std::string sourceBytes = resource_detail::sourceBytes(args);
        Json document;
        StrictJsonError error;
        if (!Json::parseStrict(sourceBytes, document, error, kMaxResourceBytes))
            resourceFail(error.code.empty() ? "RESOURCE_DECODE_FAILED" : error.code, error.pointer,
                         "the source is not a valid resource");
        ResourceIssues validation;
        const bool bundleSource = !resource_detail::bundleKindOf(sourceBytes).empty();
        const ValidatedInput validated = validateResource(
            document, validation, bundleSource ? LibraryAdapter::trustedOptions() : LibraryAdapter::defaultOptions());
        if (!validated.root || !validation.report().ok()) {
            ResourceToolResult failure = ResourceToolResult::failureOf(
                validation.report().issues.empty() ? "RESOURCE_INVALID" : validation.report().issues.front().code,
                validation.report().issues.empty() ? "" : validation.report().issues.front().jsonPointer,
                validation.report().issues.empty() ? "the source is not a valid resource"
                                                   : validation.report().issues.front().message);
            failure.value.set("issues", issuePage(validation.report()));
            return failure;
        }
        bytes = validated.root->canonicalBytes();
        ref = validated.root->ref();
    } else {
        ref = requireRef(args["ref"], "/ref");
        if (ref.kind == ResourceKind::CatalogBundle) {
            // T11 proves every closure row still resolves and that the emitted
            // bytes revalidate to the same ref before returning them.
            CatalogExport exported = exportCatalog(view, ref, issues, LibraryAdapter::trustedOptions());
            if (!exported.ok()) {
                const ValidationReport report = issues.report();
                ResourceToolResult failure = ResourceToolResult::failureOf(
                    report.issues.empty() ? "CATALOG_EXPORT_REJECTED" : report.issues.front().code,
                    report.issues.empty() ? "" : report.issues.front().jsonPointer,
                    report.issues.empty() ? "the catalog could not be exported" : report.issues.front().message);
                failure.value.set("issues", issuePage(report));
                return failure;
            }
            bytes = exported.bytes;
        } else {
            bytes = requireInstalled(view, ref)->canonicalBytes();
        }
    }
    Json value = Json::object();
    value.set("ref", refValue(ref));
    value.set("bytes", static_cast<double>(bytes.size()));
    value.set("sha256", digestOf(bytes));
    value.set("deterministic", true);
    const std::string path = args["path"].str();
    if (!path.empty()) {
        if (!writeTextFile(path, bytes))
            resourceFail("ARTIFACT_WRITE_FAILED", "/path", "cannot write the export artifact");
        Json artifact = Json::object();
        artifact.set("path", path);
        artifact.set("bytes", static_cast<double>(bytes.size()));
        artifact.set("sha256", digestOf(bytes));
        value.set("artifact", std::move(artifact));
    } else if (bytes.size() <= 128 * 1024) {
        value.set("content", bytes);
    } else {
        resourceFail("ARTIFACT_REQUIRED", "/path",
                     "this export is " + std::to_string(bytes.size()) +
                         " bytes; give an output path instead of an inline payload");
    }
    return ResourceToolResult::success(std::move(value));
}

inline ResourceToolResult ResourceTools::removeResource(const Json& args, ResourceToolContext&) {
    LibraryAdapter* library = ensureLibrary();
    ResourceIssues issues;
    LibraryView& view = library->view(issues);
    const DefinitionRef ref = requireRef(args["ref"], "/ref");
    const std::string operationId = args["operation_id"].str();
    const Json& expected = args["expected_library_revision"];
    if (expected.isNumber() && expected.num() != static_cast<double>(view.version.revision))
        resourceFail("STALE_LIBRARY_BINDING", "/expected_library_revision", "the library changed since this request");
    std::vector<DefinitionRef> documentRefs;
    for (const Json& row : args["document_refs"].items()) documentRefs.push_back(requireRef(row, "/document_refs"));
    const auto entry = view.registry.entries().find(ref);
    if (entry == view.registry.entries().end() || !view.registry.exact(ref))
        resourceFail("UNRESOLVED_DEFINITION_REF", "/ref", "no installed definition matches that exact reference");
    Json value = Json::object();
    value.set("ref", refValue(ref));
    value.set("operation_id", operationId);
    value.set("durable_commit", false);
    value.set("library", resource_detail::viewStamp(view));
    // Retention reasons that never depend on the store's removal capability.
    if (entry->second.origin == ResourceOrigin::Builtin)
        resourceFail("LIBRARY_RESOURCE_PROTECTED", "/ref",
                     "built-in resources can be exported but never removed");
    std::vector<DefinitionRef> owners;
    for (const auto& bundle : view.bundleDependencies)
        for (const DefinitionRef& dependency : bundle.second)
            if (dependency == ref) owners.push_back(bundle.first);
    if (!owners.empty()) {
        std::string texts;
        for (const DefinitionRef& owner : owners) texts += (texts.empty() ? "" : ", ") + owner.id;
        ResourceToolResult failure = ResourceToolResult::failureOf(
            "LIBRARY_RESOURCE_SHARED", "/ref",
            "an installed bundle owns that exact definition (" + texts + "); uninstall the bundle instead");
        failure.value.set("owners", refsValue(owners));
        return failure;
    }
    for (const DefinitionRef& documentRef : documentRefs)
        if (documentRef == ref) {
            ResourceToolResult failure = ResourceToolResult::failureOf(
                "LIBRARY_RESOURCE_IN_USE_BY_DOCUMENT", "/ref",
                "a live document snapshot holds that exact definition; it cannot be removed");
            return failure;
        }
    if (ref.kind == ResourceKind::CatalogBundle) {
        CatalogUninstallPlan plan = planCatalogUninstall(view, ref, documentRefs, issues);
        if (!plan.ok()) {
            const ValidationReport report = plan.validation.errorCount ? plan.validation : issues.report();
            ResourceToolResult failure = ResourceToolResult::failureOf(
                report.issues.empty() ? "UNINSTALL_PLAN_INVALID" : report.issues.front().code,
                report.issues.empty() ? "" : report.issues.front().jsonPointer,
                report.issues.empty() ? "the uninstall plan is invalid" : report.issues.front().message);
            failure.value.set("issues", issuePage(report));
            return failure;
        }
        CatalogUninstallOutcome outcome = commitCatalogUninstall(library->store(), plan, operationId);
        value.set("removable", refsValue(plan.removable));
        value.set("retained", resource_detail::retainedValue(plan));
        value.set("performed", outcome.performed);
        value.set("limitation",
                  "the T05 index commit publishes additions and selection changes only; a durable package removal "
                  "needs a store-side removal commit, so this planner refuses to edit the index or delete blobs");
        value.set("issues", issuePage(outcome.validation.errorCount ? outcome.validation : plan.validation));
        ResourceToolResult failure = ResourceToolResult::failureOf(
            outcome.validation.issues.empty() ? "UNINSTALL_REQUIRES_STORE_REMOVAL"
                                              : outcome.validation.issues.front().code,
            outcome.validation.issues.empty() ? "/operation_id"
                                              : outcome.validation.issues.front().jsonPointer,
            outcome.validation.issues.empty()
                ? "the T05 index commit cannot remove a package registration"
                : outcome.validation.issues.front().message);
        failure.value = value;
        return failure;
    }
    if (view.registry.active(logicalResource(ref)) == std::optional<DefinitionRef>(ref)) {
        ResourceToolResult failure = ResourceToolResult::failureOf(
            "LIBRARY_RESOURCE_ACTIVE", "/ref",
            "the active (palette default) reference cannot be removed; select another variant first");
        return failure;
    }
    // A standalone template/component would need the same store removal commit.
    value.set("removable", [&] {
        Json rows = Json::array();
        rows.push(refValue(ref));
        return rows;
    }());
    value.set("retained", Json::array());
    value.set("performed", false);
    value.set("limitation",
              "the T05 index commit has no removal entry point; removing a standalone definition needs a durable "
              "store-side removal commit (tracked as the T11 uninstall limitation)");
    ResourceToolResult failure = ResourceToolResult::failureOf(
        "UNINSTALL_REQUIRES_STORE_REMOVAL", "/operation_id",
        "the T05 index commit cannot remove a registration: no removal was performed");
    failure.value = value;
    return failure;
}

inline ResourceToolResult ResourceTools::getSettings(const Json&, ResourceToolContext&) {
    LibraryAdapter* library = ensureLibrary();
    ResourceIssues issues;
    LibraryView& view = library->view(issues);
    Json value = Json::object();
    value.set("library", resource_detail::viewStamp(view));
    value.set("override_active", library->storage->overrideActive);
    value.set("settings_available", !library->storage->overrideActive);
    const bool pendingPresent =
        library->storage->paths.pendingDataRoot.has_value() || library->pendingWritten.has_value();
    value.set("pending_data_root", [&] {
        Json pending = Json::object();
        pending.set("present", pendingPresent);
        pending.set("restart_required", pendingPresent);
        return pending;
    }());
    Json capabilities = Json::object();
    capabilities.set("library_write", true);
    capabilities.set("default_template_selection", true);
    capabilities.set("pending_data_root", !library->storage->overrideActive);
    value.set("capabilities", std::move(capabilities));
    Json templates = Json::array();
    for (const auto& item : view.registry.entries()) {
        if (item.first.kind != ResourceKind::Template) continue;
        Json row = Json::object();
        row.set("ref", refValue(item.first));
        const std::string name = item.second.snapshot->projection()["meta"]["name"].str();
        if (!name.empty()) row.set("name", name);
        row.set("active", view.registry.active(logicalResource(item.first)) == std::optional<DefinitionRef>(item.first));
        row.set("builtin", item.second.origin == ResourceOrigin::Builtin);
        templates.push(std::move(row));
    }
    value.set("templates", std::move(templates));
    // The palette default per logical id: the active ref the library persists.
    Json defaults = Json::array();
    for (const auto& selection : view.registry.selections()) {
        if (!selection.second) continue;
        Json row = Json::object();
        row.set("kind", wireKind(selection.first.first));
        row.set("id", selection.first.second);
        row.set("ref", refValue(*selection.second));
        defaults.push(std::move(row));
    }
    value.set("palette_defaults", std::move(defaults));
    if (!library->storage->pendingValidation.issues.empty())
        value.set("issues", issuePage(library->storage->pendingValidation));
    return ResourceToolResult::success(std::move(value));
}

inline ResourceToolResult ResourceTools::setSettings(const Json& args, ResourceToolContext& context) {
    LibraryAdapter* library = ensureLibrary();
    const bool hasTemplate = args["default_template_ref"].isObject();
    const bool hasPending = args.has("pending_data_root");
    if (!hasTemplate && !hasPending)
        resourceFail("INVALID_ARGUMENTS", "/", "give default_template_ref and/or pending_data_root");
    Json value = Json::object();
    bool changed = false;
    if (hasTemplate) {
        ResourceIssues issues;
        LibraryView& view = library->view(issues);
        const DefinitionRef ref = requireRef(args["default_template_ref"], "/default_template_ref");
        if (ref.kind != ResourceKind::Template)
            resourceFail("INVALID_TEMPLATE_REF", "/default_template_ref", "the default template must be a template ref");
        requireInstalled(view, ref);
        const std::optional<DefinitionRef> activeBefore = view.registry.active(logicalResource(ref));
        // Selecting the palette default is a normal library transaction: T04
        // plans the explicit SetActive choice over the exact installed bytes and
        // T05 publishes one index generation with a durable receipt.
        RequestedImportChoices choices;
        RequestedImportChoice choice;
        choice.decision = ImportDecision::SetActive;
        choice.activeBefore = activeBefore;
        choices.emplace(ref, choice);
        ResourceIssues planIssues;
        const ResourceSnapshot snapshot = requireInstalled(view, ref);
        ImportPlan plan = library->service.preview(InlineResource{snapshot->canonicalBytes()}, view.version,
                                                   view.registry, choices);
        if (!plan.validation.ok() || plan.id.empty()) {
            const ValidationReport report = plan.validation;
            ResourceToolResult failure = ResourceToolResult::failureOf(
                report.issues.empty() ? "DEFAULT_TEMPLATE_REJECTED" : report.issues.front().code,
                report.issues.empty() ? "" : report.issues.front().jsonPointer,
                report.issues.empty() ? "the default template selection was refused" : report.issues.front().message);
            failure.value.set("issues", issuePage(report));
            return failure;
        }
        const std::string operationId = args["operation_id"].str().empty() ? newOperationId()
                                                                          : args["operation_id"].str();
        ResourceIssues commitIssues;
        const auto receipt =
            commitPreparedPlan(library->store(), library->service, plan, operationId, commitIssues);
        if (!receipt) {
            const ValidationReport report = commitIssues.report();
            ResourceToolResult failure = ResourceToolResult::failureOf(
                report.issues.empty() ? "DEFAULT_TEMPLATE_REJECTED" : report.issues.front().code,
                report.issues.empty() ? "" : report.issues.front().jsonPointer,
                report.issues.empty() ? "the default template selection was refused" : report.issues.front().message);
            failure.value.set("issues", issuePage(report));
            return failure;
        }
        value.set("receipt", libraryReceiptJson(*receipt));
        value.set("state", commitStateName(receipt->state));
        value.set("locator", resource_detail::libraryLocator(library->store().rootId(), operationId));
        value.set("default_template", refValue(ref));
        changed = receipt->changed;
    }
    if (hasPending) {
        const Json& pending = args["pending_data_root"];
        std::optional<std::filesystem::path> target;
        if (pending.isString() && !pending.str().empty()) target = std::filesystem::u8path(pending.str());
        ResourceIssues issues;
        if (!setPendingDataRoot(*library->storage, target, issues)) {
            const ValidationReport report = issues.report();
            ResourceToolResult failure = ResourceToolResult::failureOf(
                report.issues.empty() ? "DATA_ROOT_SETTINGS_UNAVAILABLE" : report.issues.front().code,
                "/pending_data_root",
                report.issues.empty() ? "the data-root setting could not be persisted"
                                      : report.issues.front().message);
            failure.value.set("issues", issuePage(report));
            return failure;
        }
        library->pendingWritten = target;
        Json state = Json::object();
        state.set("present", target.has_value());
        state.set("restart_required", true);
        value.set("pending_data_root", std::move(state));
        changed = true;
    }
    value.set("ok", true);
    value.set("changed", changed);
    (void)context;
    return ResourceToolResult::success(std::move(value));
}

#else  // PV_NATIVE_STORAGE

// Web/mobile builds have no transactional library store; the library ToolSpec
// entries are compiled out there as well (mcp_schemas.h), so these definitions
// only keep the dispatcher total.
#define PV_LIBRARY_TOOL_UNAVAILABLE(member)                                                       \
    inline ResourceToolResult ResourceTools::member(const Json&, ResourceToolContext&) {           \
        resourceFail("LIBRARY_UNAVAILABLE", "", "this build has no transactional library");        \
    }
PV_LIBRARY_TOOL_UNAVAILABLE(listLibrary)
PV_LIBRARY_TOOL_UNAVAILABLE(getLibrary)
PV_LIBRARY_TOOL_UNAVAILABLE(validateResourceTool)
PV_LIBRARY_TOOL_UNAVAILABLE(planImport)
PV_LIBRARY_TOOL_UNAVAILABLE(commitImport)
PV_LIBRARY_TOOL_UNAVAILABLE(exportResource)
PV_LIBRARY_TOOL_UNAVAILABLE(removeResource)
PV_LIBRARY_TOOL_UNAVAILABLE(getSettings)
PV_LIBRARY_TOOL_UNAVAILABLE(setSettings)
#undef PV_LIBRARY_TOOL_UNAVAILABLE

#endif  // PV_NATIVE_STORAGE

// ---------------------------------------------------------------------------
// undo / redo: receipt-targeted transactions
// ---------------------------------------------------------------------------

inline OperationKey documentKeyFromLocator(const Json& locator) {
    OperationKey key;
    std::string error;
    if (!registry_detail::keyFromJson(locator, key, &error))
        resourceFail("INVALID_OPERATION_LOCATOR", "/locator",
                     "give the exact locator {scope:{domain:\"document\",instance_id,document_uid,epoch},operation_id}");
    if (!std::holds_alternative<DocumentIdentity>(key.scope))
        resourceFail("INVALID_OPERATION_LOCATOR", "/locator", "undo/redo target a document transaction locator");
    return key;
}

// Replays are per exact locator, not per request id: the same id reused on
// another document/epoch must not return someone else's result.
inline std::string transactionReplayKey(const char* prefix, const std::string& requestId, const OperationKey& key) {
    std::string out(prefix);
    out += requestId;
    out += '|';
    if (const auto* identity = std::get_if<DocumentIdentity>(&key.scope)) {
        out += identity->instanceId; out += '|'; out += identity->uid; out += '|'; out += identity->epoch;
    } else {
        out += "library";
    }
    out += '|'; out += key.id;
    return out;
}

inline ResourceToolResult ResourceTools::undoTransaction(const Json& args, ResourceToolContext& context) {
    const OperationKey key = documentKeyFromLocator(args["locator"]);
    const std::string requestId = args["operation_id"].str();
    if (!requestId.empty()) {
        const auto replay = transactionReplays_.find(transactionReplayKey("undo:", requestId, key));
        if (replay != transactionReplays_.end()) {
            Json value = replay->second;
            value.set("replayed", true);
            return ResourceToolResult::success(std::move(value));
        }
    }
    JournalEntry* entry = findTransaction(key);
    if (!entry)
        resourceFail("UNDO_UNAVAILABLE", "/locator",
                     "this session has no restore snapshot for that transaction; only transactions executed through "
                     "this MCP session are snapshotted here (the GUI undo stack belongs to the app, T13)");
    const Revision before = context.operations.currentTarget().revision;
    if (entry->undoRevision != 0)
        resourceFail("UNDO_CONFLICT", "/locator", "that transaction is already undone");
    if (before != entry->appliedRevision)
        resourceFail("UNDO_CONFLICT", "/locator",
                     "the document changed after that transaction; undo would overwrite newer work");
    const auto record = receiptOf(context.operations, key);
    bool restored = false;
    if (record && record->after && *record->after == before) {
        // The receipt is still the current boundary: use the T14C receipt-targeted
        // undo entry point, which re-checks the same binding.
        const auto outcome = context.operations.undoTargeted(
            key, [&](const DocumentOperationRecord&, std::string* error) {
                if (document_.snapshot() == entry->before) return true;
                if (context.hooks.before) context.hooks.before();
                if (!document_.restoreSnapshot(entry->before, error)) return false;
                if (context.hooks.after) context.hooks.after();
                return true;
            });
        switch (outcome.status) {
            case DocumentOperationSession::UndoOutcome::Status::Restored:
                restored = true;
                break;
            case DocumentOperationSession::UndoOutcome::Status::Refused:
                resourceFail("UNDO_CONFLICT", "/locator",
                             "the document changed after that transaction; undo would overwrite newer work");
            case DocumentOperationSession::UndoOutcome::Status::NotFound:
                resourceFail("UNDO_NOT_FOUND", "/locator", "no recorded receipt matches that locator");
            case DocumentOperationSession::UndoOutcome::Status::RestoreFailed:
                resourceFail(outcome.error.empty() ? "UNDO_RESTORE_FAILED" : outcome.error, "/locator",
                             "the restore transaction was rejected");
        }
    } else {
        // A redo moved the applied snapshot: the receipt no longer sits at the
        // stack boundary, so the journal boundary is the one that must match.
        const DocumentTarget current = context.operations.currentTarget();
        const auto* identity = std::get_if<DocumentIdentity>(&key.scope);
        const bool sameTarget = identity && identity->instanceId == current.instanceId &&
                                identity->uid == current.documentUid && identity->epoch == current.epoch;
        if (!sameTarget || current.revision != entry->appliedRevision)
            resourceFail("UNDO_CONFLICT", "/locator",
                         "the document moved after that transaction; undo would overwrite newer work");
        if (context.hooks.before) context.hooks.before();
        std::string error;
        if (!document_.restoreSnapshot(entry->before, &error))
            resourceFail(error.empty() ? "UNDO_RESTORE_FAILED" : error, "/locator",
                         "the restore transaction was rejected");
        if (context.hooks.after) context.hooks.after();
        restored = true;
    }
    if (!restored) resourceFail("UNDO_RESTORE_FAILED", "/locator", "the restore transaction was rejected");
    entry->undoRevision = document_.liveRevision();
    Json value = Json::object();
    value.set("undone", true);
    value.set("locator", registry_detail::locatorJson(key));
    value.set("before_revision", static_cast<double>(before));
    value.set("after_revision", static_cast<double>(document_.liveRevision()));
    if (record) value.set("receipt", receiptJson(*record));
    if (!requestId.empty()) transactionReplays_[transactionReplayKey("undo:", requestId, key)] = value;
    while (transactionReplays_.size() > 64) transactionReplays_.erase(transactionReplays_.begin());
    return ResourceToolResult::success(std::move(value));
}

inline ResourceToolResult ResourceTools::redoTransaction(const Json& args, ResourceToolContext& context) {
    const OperationKey key = documentKeyFromLocator(args["locator"]);
    const std::string requestId = args["operation_id"].str();
    if (!requestId.empty()) {
        const auto replay = transactionReplays_.find(transactionReplayKey("redo:", requestId, key));
        if (replay != transactionReplays_.end()) {
            Json value = replay->second;
            value.set("replayed", true);
            return ResourceToolResult::success(std::move(value));
        }
    }
    JournalEntry* entry = findTransaction(key);
    if (!entry)
        resourceFail("REDO_UNAVAILABLE", "/locator",
                     "this session has no restore snapshot for that transaction (the GUI redo stack belongs to the "
                     "app, T13)");
    if (entry->undoRevision == 0)
        resourceFail("REDO_CONFLICT", "/locator", "that transaction is still applied; undo it first");
    const DocumentTarget current = context.operations.currentTarget();
    const auto* identity = std::get_if<DocumentIdentity>(&key.scope);
    const bool sameTarget = identity && identity->instanceId == current.instanceId &&
                            identity->uid == current.documentUid && identity->epoch == current.epoch;
    if (!sameTarget || current.revision != entry->undoRevision)
        resourceFail("REDO_CONFLICT", "/locator", "the document moved after that undo; redo would overwrite newer work");
    const Revision before = current.revision;
    if (context.hooks.before) context.hooks.before();
    std::string error;
    if (!document_.restoreSnapshot(entry->after, &error))
        resourceFail(error.empty() ? "REDO_RESTORE_FAILED" : error, "/locator",
                     "the redo transaction was rejected");
    if (context.hooks.after) context.hooks.after();
    entry->appliedRevision = document_.liveRevision();
    entry->undoRevision = 0;
    Json value = Json::object();
    value.set("redone", true);
    value.set("locator", registry_detail::locatorJson(key));
    value.set("before_revision", static_cast<double>(before));
    value.set("after_revision", static_cast<double>(document_.liveRevision()));
    if (!requestId.empty()) transactionReplays_[transactionReplayKey("redo:", requestId, key)] = value;
    while (transactionReplays_.size() > 64) transactionReplays_.erase(transactionReplays_.begin());
    return ResourceToolResult::success(std::move(value));
}

// ---------------------------------------------------------------------------
// Placement analysis (pure preview; the apply path stays place_on_breadboard)
// ---------------------------------------------------------------------------

inline const char* placementErrorName(PlacementError error) {
    switch (error) {
        case PlacementError::None: return "none";
        case PlacementError::BoardUnavailable: return "board_unavailable";
        case PlacementError::ComponentUnavailable: return "component_unavailable";
        case PlacementError::UnsupportedTransform: return "unsupported_transform";
        case PlacementError::UnknownAnchorPin: return "unknown_anchor_pin";
        case PlacementError::UnknownTargetHole: return "unknown_target_hole";
        case PlacementError::InvalidRequiredPins: return "invalid_required_pins";
        case PlacementError::InvalidBoardTopology: return "invalid_board_topology";
        case PlacementError::GeometryOutOfRange: return "geometry_out_of_range";
    }
    return "unknown";
}

inline const char* seatingName(Seating seating) {
    switch (seating) {
        case Seating::Seated: return "seated";
        case Seating::Unseated: return "unseated";
        case Seating::Ambiguous: return "ambiguous";
        case Seating::Occupied: return "occupied";
    }
    return "unseated";
}

inline ResourceToolResult ResourceTools::analyzePlacementTool(const Json& args, ResourceToolContext&) {
    const int partId = args["part"].i();
    const int boardId = args["board"].i();
    const PartInst* part = document_.part(partId);
    if (!part) resourceFail("PART_NOT_FOUND", "/part", "no part with that id in the design");
    const PartInst* board = document_.part(boardId);
    if (!board) resourceFail("PART_NOT_FOUND", "/board", "no board with that id in the design");
    if (!part->def) resourceFail("PART_NOT_FOUND", "/part", "that part has no definition");
    if (!board->def || !board->def->isBreadboard) resourceFail("NOT_A_BREADBOARD", "/board", "the board is not a breadboard");
    PlacementRequest request;
    request.anchorPin = args["pin"].str();
    request.targetHole = args["hole"].str();
    request.rotationDegrees = static_cast<int>(args["rotation"].num(0));
    request.mirror = args["flip"].boolean();
    request.strict = args["strict"].boolean(true);
    if ((request.rotationDegrees != 0 && request.rotationDegrees != 90 && request.rotationDegrees != 180 &&
         request.rotationDegrees != 270))
        resourceFail("INVALID_ROTATION", "/rotation", "rotation must be 0, 90, 180 or 270");
    if (args["required_pins"].isArray()) {
        std::vector<std::string> required;
        for (const Json& pin : args["required_pins"].items()) required.push_back(pin.str());
        request.requiredPins = std::move(required);
    }
    // Occupants: other physical parts already in the breadboard view (never the
    // moved part, the board's own sockets or wire ends).
    std::vector<Vec2> occupants;
    for (const PartInst& other : document_.parts) {
        if (other.id == partId || other.id == boardId) continue;
        if (!other.def || !other.inView(BB)) continue;
        if (other.def->isBreadboard || other.def->isBoard) continue;
        for (std::size_t i = 0; i < other.def->pins.size(); ++i) occupants.push_back(other.pinPos(static_cast<int>(i), BB));
    }
    const PlacementAnalysis analysis =
        analyzePlacement(*board->def, board->place[BB], *part->def, request, occupants);
    Json value = Json::object();
    value.set("ok", analysis.error == PlacementError::None);
    value.set("can_apply", analysis.canApply);
    value.set("error", placementErrorName(analysis.error));
    if (analysis.transform) {
        Json transform = Json::object();
        transform.set("x", analysis.transform->pos.x);
        transform.set("y", analysis.transform->pos.y);
        transform.set("rotation", analysis.transform->rot * 90);
        transform.set("flip", analysis.transform->flip);
        value.set("transform", std::move(transform));
    }
    Json pins = Json::array();
    std::size_t seated = 0, unseated = 0, blocked = 0;
    for (const PinSeating& pin : analysis.pins) {
        Json row = Json::object();
        row.set("pin", pin.pinId);
        row.set("x", pin.world.x);
        row.set("y", pin.world.y);
        row.set("required", pin.required);
        row.set("seating", seatingName(pin.seating));
        if (pin.contact) {
            row.set("hole", pin.contact->holeId);
            row.set("bus_index", pin.contact->busIndex ? Json(static_cast<double>(*pin.contact->busIndex)) : Json());
        }
        if (pin.seating == Seating::Seated) ++seated;
        else if (pin.seating == Seating::Unseated) ++unseated;
        else ++blocked;
        pins.push(std::move(row));
    }
    value.set("pins", std::move(pins));
    Json shorts = Json::array();
    for (const PlacementShort& shorted : analysis.shorts) {
        Json row = Json::object();
        row.set("hole", shorted.conductor.holeId);
        row.set("bus_index", shorted.conductor.busIndex ? Json(static_cast<double>(*shorted.conductor.busIndex)) : Json());
        Json names = Json::array();
        for (const std::string& pin : shorted.pins) names.push(pin);
        row.set("pins", std::move(names));
        shorts.push(std::move(row));
    }
    value.set("shorts", std::move(shorts));
    Json summary = Json::object();
    summary.set("pins", static_cast<double>(analysis.pins.size()));
    summary.set("seated", static_cast<double>(seated));
    summary.set("unseated", static_cast<double>(unseated));
    summary.set("blocked", static_cast<double>(blocked));
    summary.set("shorts", static_cast<double>(analysis.shorts.size()));
    value.set("summary", std::move(summary));
    return ResourceToolResult::success(std::move(value));
}

// ---------------------------------------------------------------------------
// Dispatch
// ---------------------------------------------------------------------------

// Catalog and assembly tools live in mcp_bundle_tools.h (they need the same
// adapter state); mcp.cpp includes both headers, so this forward declaration and
// its inline definition stay in one translation unit.
inline ResourceToolResult callBundleTool(ResourceTools& tools, const std::string& name, const Json& args,
                                         ResourceToolContext& context);

inline ResourceToolResult ResourceTools::call(const std::string& name, const Json& args,
                                              ResourceToolContext& context) {
    try {
        if (handlesBundle(name)) return pv::mcp::callBundleTool(*this, name, args, context);
        if (name == "library_list") return listLibrary(args, context);
        if (name == "library_get") return getLibrary(args, context);
        if (name == "library_validate") return validateResourceTool(args, context);
        if (name == "library_plan_import") return planImport(args, context);
        if (name == "library_commit_import") return commitImport(args, context);
        if (name == "library_export") return exportResource(args, context);
        if (name == "library_remove") return removeResource(args, context);
        if (name == "get_library_settings") return getSettings(args, context);
        if (name == "set_library_settings") return setSettings(args, context);
        if (name == "undo_transaction") return undoTransaction(args, context);
        if (name == "redo_transaction") return redoTransaction(args, context);
        if (name == "analyze_placement") return analyzePlacementTool(args, context);
        resourceFail("UNKNOWN_TOOL", "", "unknown tool '" + name + "'");
    } catch (const ResourceToolFailure& failure) {
        ResourceToolResult result;
        result.ok = false;
        result.failure = failure;
        return result;
    }
}

}  // namespace mcp
}  // namespace pv
