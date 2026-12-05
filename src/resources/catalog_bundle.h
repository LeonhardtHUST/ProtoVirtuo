// ProtoVirtuo — catalog bundle planner (T11).
//
// A catalog is a distribution unit: one `protovirtuo-bundle` v1 document with
// `kind: "catalog"` whose `resources` array carries the exact dependency closure
// (template/component descriptors with their own content hashes) and whose
// `members` array names the selected members by exact ref. This module is the
// catalog-specific layer on top of T04's validator/ImportPlan and T05's index
// commit; it never decodes a resource itself and never publishes a store
// generation itself.
//
// Guarantees:
//   * A manifest is built only from exact refs that already resolve; every
//     member is independently validated through T04, so a bad member rejects the
//     whole bundle before anything is staged.
//   * Import planning is T04's ImportPlan: the same plan the GUI and MCP show.
//     Same-id/different-hash collisions are reported with the exact inspected
//     refs and require an explicit choice; there is no automatic overwrite and
//     no last-writer-wins selection.
//   * Installation pins that plan and hands it to T05's `LibraryStore`
//     `library_commit_import` commit, so the durable receipt/locator and the
//     index generation are the storage domain's, not a second write path.
//   * Export emits exactly the installed immutable bytes after proving every
//     closure row still resolves to the same descriptor; it never rewrites an
//     installed resource, so a re-export has the same bytes and ref.
//
// Uninstall is a planner plus a verified durable blocker: T05's public store API
// has no removal commit (only additions and selection changes), so this module
// computes the exact retention-safe removal set and refuses to delete blobs or
// rewrite the index behind the store's back.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "resources/resource_registry.h"
#include "resources/resource_service.h"
#include "resources/resource_types.h"
#include "resources/resource_validation.h"
#include "storage/library_store.h"

namespace pv {

// ---------------------------------------------------------------------------
// Self-contained manifest
// ---------------------------------------------------------------------------

struct CatalogManifestRequest {
    std::string id;       // catalog logical ID
    std::string name;     // display name only, never a selector
    std::string version;  // human metadata, never a selector
    // Exact member refs. The array order becomes the manifest's member order
    // and the closure row order, so the same request is byte-deterministic.
    std::vector<DefinitionRef> members;
};

struct CatalogManifest {
    DefinitionRef ref;                  // exact catalog_bundle ref (from T04)
    Json document;                      // validated descriptor projection
    std::string bytes;                  // canonical RFC 8785 bytes
    std::vector<DefinitionRef> closure; // exact rows, row order == members
    ValidationReport validation;

    bool ok() const { return validation.errorCount == 0 && !bytes.empty() && ref.kind == ResourceKind::CatalogBundle; }
};

// Resolve each member by exact ref (never by active_ref or logical ID alone),
// emit the self-contained manifest and prove it through T04's validator. A
// missing member, a nested bundle or an invalid descriptor fails the whole
// build and leaves `bytes` empty. `options` must be the production validation
// options (template normalizer, trusted legacy table) when members are templates.
CatalogManifest buildCatalogManifest(const CatalogManifestRequest&, const ResourceRegistry&,
                                     ResourceIssues&, const ResourceValidationOptions& options = {});

// ---------------------------------------------------------------------------
// Deterministic export
// ---------------------------------------------------------------------------

struct CatalogExport {
    DefinitionRef ref;
    std::string bytes;
    std::vector<DefinitionRef> closure;
    ValidationReport validation;

    bool ok() const { return validation.errorCount == 0 && !bytes.empty(); }
};

// Export exactly the installed immutable bytes. Every closure row must still
// resolve to the same installed descriptor and the emitted bytes must revalidate
// to the same ref; otherwise the export is refused instead of rewriting data.
CatalogExport exportCatalog(const LibraryView&, const DefinitionRef&, ResourceIssues&,
                            const ResourceValidationOptions& options = {});

// ---------------------------------------------------------------------------
// Import planning: T04 ImportPlan plus catalog conflict policy
// ---------------------------------------------------------------------------

// What the install would do to one exact ref of the incoming bundle.
enum class CatalogAction {
    ReuseExisting,    // exact ref already installed; no write
    AddNew,           // install this exact ref (active or inactive)
    CopyAsNew,        // install a derived logical copy of an incoming ref
    ReplaceExisting,  // explicit request to activate a different hash under an
                      // existing user-owned logical ID; never a default
    Reject            // unresolved conflict / validation failure
};

const char* catalogActionName(CatalogAction);

struct CatalogConflict {
    DefinitionRef incoming;                    // exact incoming ref
    LogicalResource logical;                   // same kind/id, different hash
    std::vector<DefinitionRef> installed;      // exact installed candidates
    std::optional<DefinitionRef> activeBefore; // exact inspected active ref
    bool builtin = false;                      // builtin logical ID is protected
    bool exact = false;                        // this exact ref is already installed
    bool copyAllowed = true;                   // derive a new logical ID is safe
    bool replaceAllowed = false;                // explicit SetActive; user-owned only
};

struct CatalogPlanEntry {
    DefinitionRef incoming;                  // exact incoming ref (pre-rewrite)
    CatalogAction action = CatalogAction::Reject;
    std::optional<DefinitionRef> resulting;  // exact ref that would be visible
    bool dependency = false;                 // closure row vs. catalog root
    bool activates = false;                  // selection would point at resulting
};

struct CatalogImportAnalysis {
    ImportPlan plan;                        // T04 plan (same id the commit pins)
    bool ready = false;                     // plan valid, root is a catalog, no conflict
    DefinitionRef package;                  // incoming catalog ref if reachable
    std::vector<CatalogConflict> conflicts; // unresolved, exact-ref keyed
    std::vector<CatalogPlanEntry> entries;  // final decisions in plan order
    std::vector<DefinitionRef> closure;     // exact closure rows (T04 order)
    std::vector<DefinitionRef> reused;      // exact already-installed refs
    std::vector<DefinitionRef> additions;   // exact refs this plan would install
};

// Analyze a catalog source through T04's ResourceService preview. With no
// resolutions a bundle whose refs are all either new or exactly installed is
// ready; every same-id/different-hash row makes it not ready and is reported
// with the exact inspected refs. Never overwrites an existing hash and never
// infers a winner from scan, filename or arrival order.
CatalogImportAnalysis analyzeCatalogImport(ResourceService&, ResourceSource, const LibraryView&,
                                           const RequestedImportChoices& resolved = {});

// Build the exact-ref keyed choice for one conflict. `desired` must be one of
// the allowed decisions; T04 rejects the plan otherwise. Merge entries into one
// map to resolve several conflicts at once.
RequestedImportChoices resolveCatalogConflict(const CatalogConflict&, ImportDecision, std::string copyId = {});

// Non-destructive proposal for conflicts that default to a derived copy (a
// builtin logical ID with different content). User-owned collisions stay
// unresolved: the caller must state the decision explicitly.
RequestedImportChoices suggestCatalogResolutions(const CatalogImportAnalysis&);

// ---------------------------------------------------------------------------
// Installation (T05 index commit)
// ---------------------------------------------------------------------------

// The exact locator pair the store publishes for a catalog operation.
Json catalogOperationLocator(const std::string& dataRootId, const std::string& operationId);

#if defined(PV_NATIVE_STORAGE)
struct CatalogInstallOutcome {
    std::optional<OperationReceipt> receipt; // durable receipt from T05
    Json locator = Json::object();
    DefinitionRef package;                   // installed catalog ref
    std::vector<DefinitionRef> closure;
    ValidationReport validation;

    bool attempted() const { return receipt.has_value(); }
    bool changed() const { return receipt && receipt->state == CommitState::Committed; }
    bool noop() const { return receipt && receipt->state == CommitState::Unchanged; }
    bool ok() const { return receipt && (changed() || noop()) && receipt->validation.errorCount == 0; }
};

// Pin the analysis' prepared batch and commit it once through T05's
// `library_commit_import` (the same locator/digest/replay rules as any library
// write). `operationId` is the caller-owned durable retry key: replaying the
// same id and plan returns the recorded receipt instead of installing again.
// A stale store revision, an expired plan or an invalid plan rejects without a
// write.
CatalogInstallOutcome installCatalog(LibraryStore&, ResourceService&, const CatalogImportAnalysis&,
                                     std::string operationId);
#endif

// ---------------------------------------------------------------------------
// Uninstall: retention rules and the exact removal set
// ---------------------------------------------------------------------------

enum class CatalogRetainReason {
    ReferencedByPackage, // another installed catalog/assembly bundle owns it
    ReferencedByDocument,// an open document snapshot holds this exact ref
    ActiveSelection,     // a palette default points at this exact ref
    ExplicitlyInstalled, // a standalone user registration, not package-owned
    Builtin              // builtins are never removed by a package uninstall
};

const char* catalogRetainReasonName(CatalogRetainReason);

struct CatalogRetainedRef {
    DefinitionRef ref;
    CatalogRetainReason reason = CatalogRetainReason::ReferencedByPackage;
    std::vector<DefinitionRef> owners; // other bundles that hold it (empty otherwise)
};

struct CatalogUninstallPlan {
    DefinitionRef package;
    std::vector<DefinitionRef> dependencies;       // every exact owned dependency
    std::vector<DefinitionRef> removable;          // safe to drop (never shared)
    std::vector<CatalogRetainedRef> retained;      // exact ref + why it stays
    LibraryVersion expected;                       // CAS precondition
    Revision generation = 0;                       // storage generation inspected
    ValidationReport validation;

    bool ok() const { return validation.errorCount == 0 && package.kind == ResourceKind::CatalogBundle; }
};

// Compute the retention-safe removal set for one installed catalog. A dependency
// is removable only when it is owned by this package, is not a builtin, is not
// explicitly installed standalone, is not referenced by another installed
// bundle, is not held by any supplied document snapshot and is not an active
// palette selection. `documentRefs` are exact refs from live document snapshots.
CatalogUninstallPlan planCatalogUninstall(const LibraryView&, const DefinitionRef& package,
                                          const std::vector<DefinitionRef>& documentRefs,
                                          ResourceIssues&);

#if defined(PV_NATIVE_STORAGE)
struct CatalogUninstallOutcome {
    std::optional<OperationReceipt> receipt; // absent: T05 has no removal commit
    ValidationReport validation;
    bool performed = false;
};

// Durable removal needs a store-side commit that publishes the index generation
// without the package registration and with cleared selections. T05's public
// API only adds definitions/selections and publishes receipts, so this verifies
// the plan against the live store and then returns a typed blocker with zero
// writes. It never deletes blobs or edits the index directly.
CatalogUninstallOutcome commitCatalogUninstall(LibraryStore&, const CatalogUninstallPlan&, std::string operationId);
#endif

} // namespace pv
