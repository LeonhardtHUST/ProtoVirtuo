// ProtoVirtuo — T11 catalog bundle regression (private runner).
//
// Covers the catalog-specific guarantees that sit on top of T04's
// validateResource/ImportPlan and T05's LibraryStore index commit:
//
//   1. a self-contained manifest with an exact dependency closure, built only
//      from exact refs and validated all-or-nothing;
//   2. T04 ImportPlan conflict analysis with exact inspected refs, explicit
//      rejection / keep / copy-as-new decisions and no automatic overwrite;
//   3. atomic installation through the T05 index commit with a durable
//      receipt/locator, idempotent replay and a restart that reopens the refs;
//   4. deterministic byte-identical export that never rewrites installed data;
//   5. uninstall retention: shared dependencies, document snapshots and
//      standalone/builtin entries are never queued for removal, and the planner
//      refuses to fake a durable removal behind the store.
//
// Everything runs in a private temporary root; no user data, no network.
#include "resources/catalog_bundle.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <set>
#include <stdexcept>

using namespace pv;
namespace fs = std::filesystem;

#define CHECK(expr)                                                                        \
    do {                                                                                   \
        if (!(expr)) throw std::runtime_error(std::string(#expr) + " at line " +           \
                                              std::to_string(__LINE__));                   \
    } while (false)

namespace {

// ---------------------------------------------------------------------------
// small helpers
// ---------------------------------------------------------------------------

std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    CHECK(in.good());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
Json parse(const std::string& bytes) {
    Json value;
    StrictJsonError error;
    CHECK(Json::parseStrict(bytes, value, error));
    return value;
}
std::string canonical(const Json& value) {
    std::string bytes;
    CHECK(value.canonicalize(bytes));
    return bytes;
}
bool has(const ValidationReport& report, const char* code, const char* pointer = nullptr) {
    for (const auto& issue : report.issues)
        if (issue.code == code && (pointer == nullptr || issue.jsonPointer == pointer)) return true;
    return false;
}
void report(const ValidationReport& report) {
    for (const auto& issue : report.issues)
        std::cerr << issue.code << " " << issue.jsonPointer << " " << issue.message << '\n';
}
ValidatedInput valid(const Json& document, ResourceValidationOptions options = {}) {
    ResourceIssues issues;
    auto result = validateResource(document, issues, options);
    if (!issues.report().ok()) report(issues.report());
    CHECK(result.root && issues.report().ok());
    return result;
}

// An exclusively created temporary directory, removed by this test only.
struct Temp {
    fs::path root;
    Temp() {
        std::random_device random;
        const auto base = fs::canonical(fs::temp_directory_path());
        for (int i = 0; i < 20; ++i) {
            auto candidate = base / ("pv-t11-" + std::to_string(random()) + "-" + std::to_string(random()));
            if (fs::create_directory(candidate)) {
                root = std::move(candidate);
                return;
            }
        }
        throw std::runtime_error("Could not create an isolated test root");
    }
    ~Temp() {
        if (!root.empty()) {
            std::error_code error;
            fs::remove_all(root, error);
        }
    }
};

std::unique_ptr<LibraryStore> openStore(const fs::path& root, LibraryStoreOptions options = {}) {
    ResourceIssues issues;
    auto store = LibraryStore::open(root, std::move(options), issues);
    if (!store) report(issues.report());
    CHECK(store && issues.report().ok());
    return store;
}
LibraryView readView(const LibraryStore& store) {
    ResourceIssues issues;
    auto view = store.read(issues);
    if (!view) report(issues.report());
    CHECK(view && issues.report().ok());
    return std::move(*view);
}
OperationReceipt lookupReceipt(const LibraryStore& store, const OperationKey& key) {
    ResourceIssues issues;
    auto receipt = store.lookup(key, issues);
    if (!receipt) report(issues.report());
    CHECK(receipt && issues.report().ok());
    return *receipt;
}
// A service with room for the plans this test keeps alive on purpose.
ResourceService service() {
    return ResourceService({}, {128, 256 * 1024 * 1024, std::chrono::minutes(30)});
}
CatalogImportAnalysis analysisFor(const LibraryStore& store, ResourceService& svc, const std::string& bytes,
                                  const RequestedImportChoices& resolved = {}) {
    const auto view = readView(store);
    return analyzeCatalogImport(svc, InlineResource{bytes}, view, resolved);
}
CatalogInstallOutcome install(LibraryStore& store, ResourceService& svc, const CatalogImportAnalysis& analysis,
                              const std::string& operationId) {
    auto outcome = installCatalog(store, svc, analysis, operationId);
    if (!outcome.ok()) report(outcome.validation);
    return outcome;
}
CatalogInstallOutcome install(std::unique_ptr<LibraryStore>& store, ResourceService& svc,
                              const CatalogImportAnalysis& analysis, const std::string& operationId) {
    return install(*store, svc, analysis, operationId);
}
std::string indexBytes(const fs::path& root) { return readFile(root / "index.v1.json"); }

ResourceRegistry publisherRegistry(const std::vector<ResourceSnapshot>& snapshots) {
    ResourceIssues issues;
    ResourceRegistry registry;
    std::vector<RegistryEntry> entries;
    for (const auto& snapshot : snapshots) entries.push_back({snapshot, ResourceOrigin::User});
    if (!registry.scan(entries, {}, issues)) report(issues.report());
    CHECK(issues.report().ok());
    return registry;
}

struct Publisher {
    std::vector<ResourceSnapshot> snapshots;
    ResourceRegistry registry;
    explicit Publisher(std::initializer_list<ResourceSnapshot> values) : snapshots(values) {
        registry = publisherRegistry(snapshots);
    }
};

CatalogManifest manifestFor(const ResourceRegistry& registry, const std::string& id,
                            const std::vector<DefinitionRef>& members) {
    ResourceIssues issues;
    auto manifest = buildCatalogManifest({id, id + " name", "1.0.0", members}, registry, issues);
    if (!manifest.ok()) report(issues.report());
    CHECK(manifest.ok());
    return manifest;
}

Json variant(const Json& component, const char* fastening, const std::string& resistance,
             const char* id = nullptr) {
    Json copy = component;
    if (id) {
        copy.findMember("meta")->set("id", id);
        copy.findMember("part")->set("type", id);
    }
    copy.findMember("part")->findMember("properties")->set(fastening, resistance);
    return copy;
}

// ---------------------------------------------------------------------------
// 1. self-contained manifest and exact closure
// ---------------------------------------------------------------------------

void manifest(const Json& baseComponent) {
    const auto oneK = valid(baseComponent).root;
    const auto tenK = valid(variant(baseComponent, "resistance", "10k", "demo_resistor_10k")).root;
    Publisher publisher{oneK, tenK};
    const auto manifestValue = manifestFor(publisher.registry, "demo_catalog",
                                          {oneK->ref(), tenK->ref()});
    CHECK(manifestValue.ref.kind == ResourceKind::CatalogBundle);
    CHECK(manifestValue.document["format"].str() == kBundleFormat);
    CHECK(manifestValue.document["kind"].str() == "catalog");
    CHECK(manifestValue.document["members"].size() == 2);
    CHECK(manifestValue.document["resources"].size() == 2);
    CHECK(manifestValue.closure.size() == 2);
    CHECK(manifestValue.closure[0] == oneK->ref() && manifestValue.closure[1] == tenK->ref());
    // Every row is the independently normalized descriptor, not a re-encoded copy.
    for (size_t i = 0; i < 2; ++i) {
        Json rowRef = manifestValue.document["resources"][i];
        rowRef.erase("document");
        DefinitionRef ref;
        CHECK(readDefinitionRef(rowRef, ref));
        CHECK(ref == manifestValue.closure[i]);
        CHECK(canonical(manifestValue.document["resources"][i]["document"]) ==
              (i == 0 ? oneK : tenK)->canonicalBytes());
    }
    // Self-contained: revalidating the emitted bytes produces the same exact
    // ref, bytes and member order.
    ResourceIssues reverify;
    auto validated = validateResource(parse(manifestValue.bytes), reverify);
    CHECK(reverify.report().ok() && validated.root);
    CHECK(validated.root->ref() == manifestValue.ref);
    CHECK(validated.root->canonicalBytes() == manifestValue.bytes);
    CHECK(validated.dependencies.size() == 2);
    CHECK(validated.dependencies[0]->ref() == oneK->ref());
    CHECK(validated.dependencies[1]->ref() == tenK->ref());

    // Determinism: a registry scanned in a different order yields identical bytes.
    ResourceIssues other;
    ResourceRegistry reversed = publisherRegistry({tenK, oneK});
    auto again = buildCatalogManifest({"demo_catalog", "demo_catalog name", "1.0.0",
                                       {oneK->ref(), tenK->ref()}}, reversed, other);
    CHECK(other.report().ok() && again.ok());
    CHECK(again.bytes == manifestValue.bytes && again.ref == manifestValue.ref);

    // Exact ref only: a different hash under the same logical ID is not a substitute.
    auto request = CatalogManifestRequest{"demo_catalog", "name", "1.0.0", {oneK->ref(), tenK->ref()}};
    request.members[0].contentHash = std::string(64, '0');
    ResourceIssues missing;
    auto unresolved = buildCatalogManifest(request, publisher.registry, missing);
    CHECK(!unresolved.ok() && unresolved.bytes.empty());
    CHECK(has(missing.report(), "UNRESOLVED_DEFINITION_REF", "/members/0"));

    // A nested bundle is not a closure row.
    ResourceIssues nested;
    auto asBundle = buildCatalogManifest({"nested_catalog", "name", "1.0.0", {manifestValue.ref}},
                                         publisher.registry, nested);
    CHECK(!asBundle.ok() && has(nested.report(), "NESTED_BUNDLE", "/members/0"));

    // Duplicate member rows are rejected, not de-duplicated silently.
    ResourceIssues duplicate;
    auto twice = buildCatalogManifest({"duplicate_catalog", "name", "1.0.0", {oneK->ref(), oneK->ref()}},
                                      publisher.registry, duplicate);
    CHECK(!twice.ok() && has(duplicate.report(), "DUPLICATE_MEMBER_REF", "/members/1"));

    // Invalid catalog ID fails before any row is built.
    ResourceIssues invalidId;
    auto badId = buildCatalogManifest({"9nope", "name", "1.0.0", {oneK->ref()}}, publisher.registry, invalidId);
    CHECK(!badId.ok() && has(invalidId.report(), "RESOURCE_ID", "/meta/id"));
}

// ---------------------------------------------------------------------------
// 2. install/export/replay/restart
// ---------------------------------------------------------------------------

void installExportRestart(const Json& baseComponent) {
    const auto oneK = valid(baseComponent).root;
    const auto tenK = valid(variant(baseComponent, "resistance", "10k", "demo_resistor_10k")).root;
    Publisher publisher{oneK, tenK};
    const auto catalog = manifestFor(publisher.registry, "demo_catalog", {oneK->ref(), tenK->ref()});

    Temp temp;
    const auto root = temp.root / "library";
    auto store = openStore(root);
    auto svc = service();
    const auto before = readView(*store);
    CHECK(before.version.revision == 0 && before.registry.entries().empty());

    // A second catalog gives an independent unit for the stale-plan check.
    const auto unique = valid(variant(baseComponent, "resistance", "470", "demo_resistor_470")).root;
    Publisher secondary{oneK, unique};
    const auto catalogSecondary =
        manifestFor(secondary.registry, "demo_catalog_secondary", {unique->ref()});
    auto stalePlan = analysisFor(*store, svc, catalogSecondary.bytes);
    CHECK(stalePlan.ready && stalePlan.plan.expected.revision == 0);

    // Analysis reuses T04's plan; a clean catalog is ready with three additions.
    auto first = analysisFor(*store, svc, catalog.bytes);
    CHECK(first.ready && first.conflicts.empty());
    CHECK(first.package == catalog.ref);
    CHECK(first.closure == catalog.closure);
    CHECK(first.entries.size() == 3);
    CHECK(first.additions.size() == 3 && first.reused.empty());
    CHECK(first.plan.inputDigest == sha256(catalog.bytes));
    CHECK(first.plan.normalizedDigest == catalog.ref.contentHash);

    auto installed = install(store, svc, first, "op-catalog-install");
    CHECK(installed.ok() && installed.changed());
    CHECK(installed.receipt->state == CommitState::Committed);
    CHECK(installed.receipt->before == std::optional<Revision>(0));
    CHECK(installed.receipt->after == std::optional<Revision>(1));
    CHECK(installed.package == catalog.ref);
    CHECK(installed.locator["scope"]["domain"].str() == "library");
    CHECK(installed.locator["scope"]["data_root_id"].str() == store->rootId());
    CHECK(installed.locator["operation_id"].str() == "op-catalog-install");

    // The stale plan bound to revision 0 fails the commit CAS, not silently applies.
    auto staleCommit = installCatalog(*store, svc, stalePlan, "op-stale-plan");
    CHECK(!staleCommit.ok() && !staleCommit.changed());
    CHECK(has(staleCommit.validation, "STALE_LIBRARY_BINDING"));

    auto view = readView(*store);
    CHECK(view.version.revision == 1);
    CHECK(view.registry.exact(catalogSecondary.ref) == nullptr); // never applied
    CHECK(view.registry.exact(catalog.ref) != nullptr);
    CHECK(view.registry.exact(oneK->ref()) != nullptr);
    CHECK(view.registry.exact(tenK->ref()) != nullptr);
    const auto ownership = view.bundleDependencies.find(catalog.ref);
    CHECK(ownership != view.bundleDependencies.end() && ownership->second == catalog.closure);

    // Deterministic export: the installed immutable bytes, verified, no rewrite.
    ResourceIssues exportIssues;
    auto exported = exportCatalog(view, catalog.ref, exportIssues);
    CHECK(exportIssues.report().ok() && exported.ok());
    CHECK(exported.bytes == catalog.bytes);
    CHECK(exported.ref == catalog.ref);
    CHECK(exported.closure == catalog.closure);
    auto exportedAgain = exportCatalog(view, catalog.ref, exportIssues);
    CHECK(exportedAgain.bytes == exported.bytes && exportedAgain.ref == exported.ref);
    CHECK(readView(*store).version.revision == 1); // export is pure
    // Determinism across stores: the exported bytes install into a fresh store
    // and re-export byte/ref-identically.
    auto copyStore = openStore(temp.root / "library-copy");
    auto copyService = service();
    auto copyAnalysis = analysisFor(*copyStore, copyService, exported.bytes);
    CHECK(copyAnalysis.ready && copyAnalysis.conflicts.empty());
    auto copyInstall = install(copyStore, copyService, copyAnalysis, "op-copy-install");
    CHECK(copyInstall.ok() && copyInstall.changed());
    CHECK(copyInstall.package == exported.ref);
    ResourceIssues copyIssues;
    auto copyExport = exportCatalog(readView(*copyStore), copyInstall.package, copyIssues);
    CHECK(copyIssues.report().ok() && copyExport.ok());
    CHECK(copyExport.bytes == exported.bytes && copyExport.ref == exported.ref);
    CHECK(copyExport.closure == exported.closure);
    // Exporting a non-bundle is refused rather than coercing a descriptor.
    ResourceIssues notCatalog;
    CHECK(!exportCatalog(view, oneK->ref(), notCatalog).ok());
    CHECK(has(notCatalog.report(), "NOT_A_CATALOG_BUNDLE", "/ref"));

    // Durable receipt and locator survive a lookup by the original locator.
    const OperationKey key{LibraryIdentity{store->rootId()}, "op-catalog-install"};
    const auto lookedUp = lookupReceipt(*store, key);
    CHECK(lookedUp.state == CommitState::Committed && lookedUp.changed);
    CHECK(lookedUp.requestDigest == installed.receipt->requestDigest);
    CHECK(lookedUp.before == installed.receipt->before && lookedUp.after == installed.receipt->after);

    // Replay: same locator + same plan returns the recorded receipt without a write.
    auto replay = install(store, svc, first, "op-catalog-install");
    CHECK(replay.ok());
    CHECK(replay.receipt->requestDigest == installed.receipt->requestDigest);
    CHECK(replay.receipt->before == installed.receipt->before);
    CHECK(replay.receipt->after == installed.receipt->after);
    CHECK(readView(*store).version.revision == 1);
    // A different plan under the same locator is refused before any write.
    auto second = analysisFor(*store, svc, catalog.bytes);
    auto reusedId = installCatalog(*store, svc, second, "op-catalog-install");
    CHECK(!reusedId.ok() && has(reusedId.validation, "OPERATION_ID_REUSED"));
    CHECK(readView(*store).version.revision == 1);

    // Repeat import with a fresh plan/operation id is an idempotent no-op.
    CHECK(second.ready && second.conflicts.empty());
    CHECK(second.additions.empty() && second.reused.size() == 3);
    auto noop = install(store, svc, second, "op-catalog-repeat");
    CHECK(noop.ok() && noop.noop());
    CHECK(noop.receipt->before == noop.receipt->after);
    CHECK(noop.receipt->before == std::optional<Revision>(1));
    CHECK(readView(*store).version.revision == 1);
    CHECK(noop.receipt->result["ref"]["content_hash"].str() == catalog.ref.contentHash);

    // Restart: a fresh store handle reopens the same refs, bytes and receipt.
    store.reset();
    store = openStore(root);
    auto reopened = readView(*store);
    CHECK(reopened.version.dataRootId == installed.locator["scope"]["data_root_id"].str());
    CHECK(reopened.version.revision == 1);
    CHECK(reopened.registry.exact(catalog.ref) != nullptr);
    CHECK(reopened.registry.exact(oneK->ref()) != nullptr);
    CHECK(reopened.registry.exact(tenK->ref()) != nullptr);
    CHECK(reopened.bundleDependencies.at(catalog.ref) == catalog.closure);
    ResourceIssues reopenExport;
    auto reexport = exportCatalog(reopened, catalog.ref, reopenExport);
    CHECK(reopenExport.report().ok() && reexport.bytes == catalog.bytes && reexport.ref == catalog.ref);
    CHECK(lookupReceipt(*store, key).requestDigest == installed.receipt->requestDigest);
    // A repeat after restart is still a no-op on the same revision.
    auto afterRestart = analysisFor(*store, svc, catalog.bytes);
    CHECK(afterRestart.ready && afterRestart.reused.size() == 3);
    auto restartNoop = install(store, svc, afterRestart, "op-catalog-restart");
    CHECK(restartNoop.ok() && restartNoop.noop());
    CHECK(readView(*store).version.revision == 1);
}

// ---------------------------------------------------------------------------
// 3. bad member rejects the whole bundle without touching the store
// ---------------------------------------------------------------------------

void replayAfterPlanLoss(const Json& baseComponent) {
    const auto oneK = valid(baseComponent).root;
    const auto tenK = valid(variant(baseComponent, "resistance", "10k", "demo_resistor_10k")).root;
    Publisher publisher{oneK, tenK};
    const auto catalog = manifestFor(publisher.registry, "demo_catalog_replay", {oneK->ref(), tenK->ref()});

    Temp temp;
    const auto root = temp.root / "library";
    auto store = openStore(root);
    auto svc = service();
    auto first = analysisFor(*store, svc, catalog.bytes);
    CHECK(first.ready);
    auto installed = install(store, svc, first, "op-catalog-replay");
    CHECK(installed.ok() && installed.changed());
    const auto digest = installed.receipt->requestDigest;
    const auto revision = readView(*store).version.revision;

    // A fresh service has no pinned plan: a retry must still find the durable
    // receipt under the same operation id (lookup before pin/commit).
    auto fresh = service();
    auto replay = installCatalog(*store, fresh, first, "op-catalog-replay");
    CHECK(replay.ok() && replay.receipt.has_value());
    CHECK(replay.receipt->requestDigest == digest);
    // The replayed receipt is the recorded one: it still describes the original
    // commit, while this call itself performs no new write.
    CHECK(replay.changed() == installed.receipt->changed);
    CHECK(replay.receipt->state == CommitState::Committed);
    CHECK(replay.locator["operation_id"].str() == "op-catalog-replay");
    CHECK(readView(*store).version.revision == revision);

    // The same id with a different plan must be refused without writing.
    const auto other = valid(variant(baseComponent, "resistance", "47k", "demo_resistor_47k")).root;
    auto secondSvc = service();
    Publisher otherPublisher{oneK, other};
    const auto otherCatalog = manifestFor(otherPublisher.registry, "demo_catalog_replay_b", {oneK->ref(), other->ref()});
    auto otherAnalysis = analysisFor(*store, secondSvc, otherCatalog.bytes);
    CHECK(otherAnalysis.ready);
    auto reused = installCatalog(*store, secondSvc, otherAnalysis, "op-catalog-replay");
    CHECK(!reused.ok());
    CHECK(readView(*store).version.revision == revision);

    // And an id that never committed still needs a live plan: a service without
    // the pin cannot install, so replay never weakens validation.
    auto unpinnedService = service();
    auto unpinned = installCatalog(*store, unpinnedService, otherAnalysis, "op-catalog-never-committed");
    CHECK(!unpinned.ok());
    CHECK(readView(*store).version.revision == revision);
}

void badMember(const Json& baseComponent) {
    const auto oneK = valid(baseComponent).root;
    const auto tenK = valid(variant(baseComponent, "resistance", "10k", "demo_resistor_10k")).root;
    Publisher publisher{oneK, tenK};
    const auto catalog = manifestFor(publisher.registry, "demo_catalog", {oneK->ref(), tenK->ref()});

    Temp temp;
    const auto root = temp.root / "library";
    auto store = openStore(root);
    auto svc = service();
    // Install a first catalog so the store has visible content to protect.
    auto good = analysisFor(*store, svc, catalog.bytes);
    CHECK(install(store, svc, good, "op-good").ok());
    const auto before = readView(*store);
    const auto bytesBefore = indexBytes(root);

    // Second member loses a declared-view coordinate. T04 reports the exact
    // pointer; the catalog layer must not submit any of the three rows.
    Json broken = parse(catalog.bytes);
    broken.findMember("resources")->findItem(1)->findMember("document")->findMember("part")
          ->findMember("pins")->findItem(0)->erase("breadboard");
    const auto brokenBytes = canonical(broken);
    auto rejected = analysisFor(*store, svc, brokenBytes);
    CHECK(!rejected.ready);
    CHECK(has(rejected.plan.validation, "COORDINATE", "/resources/1/document/part/pins/0/breadboard"));
    CHECK(rejected.plan.id.empty());
    auto refused = installCatalog(*store, svc, rejected, "op-broken-member");
    CHECK(!refused.ok() && !refused.attempted());
    CHECK(has(refused.validation, "COORDINATE", "/resources/1/document/part/pins/0/breadboard"));

    // A member naming a hash that no row provides is equally fatal.
    Json unresolved = parse(catalog.bytes);
    unresolved.findMember("members")->findItem(0)->set("content_hash", std::string(64, '0'));
    auto missing = analysisFor(*store, svc, canonical(unresolved));
    CHECK(!missing.ready && has(missing.plan.validation, "UNRESOLVED_DEFINITION_REF", "/members/0"));
    CHECK(!installCatalog(*store, svc, missing, "op-missing-member").ok());

    // Neither fatal bundle staged a blob, registration or generation.
    const auto after = readView(*store);
    CHECK(after.version.revision == before.version.revision);
    CHECK(after.registry.entries().size() == before.registry.entries().size());
    CHECK(after.bundleDependencies.size() == before.bundleDependencies.size());
    CHECK(indexBytes(root) == bytesBefore);
}

// ---------------------------------------------------------------------------
// 4. same logical ID, different hashes coexist by exact ref
// ---------------------------------------------------------------------------

void twoHashes(const Json& baseComponent) {
    const auto oneK = valid(baseComponent).root;
    const auto tenK = valid(variant(baseComponent, "resistance", "10k", "demo_resistor_10k")).root;
    const auto oneK2k = valid(variant(baseComponent, "resistance", "2k")).root; // same logical ID, new hash
    const auto oneK3k = valid(variant(baseComponent, "resistance", "3k")).root;
    CHECK(oneK2k->ref().id == oneK->ref().id);
    CHECK(!(oneK2k->ref() == oneK->ref()));

    Publisher publisher{oneK, tenK, oneK2k, oneK3k};
    const auto catalogA = manifestFor(publisher.registry, "demo_catalog_a", {oneK->ref(), tenK->ref()});
    const auto catalogB = manifestFor(publisher.registry, "demo_catalog_b", {oneK2k->ref()});
    const auto catalogC = manifestFor(publisher.registry, "demo_catalog_c", {oneK3k->ref()});

    Temp temp;
    const auto root = temp.root / "library";
    auto store = openStore(root);
    auto svc = service();
    auto a = analysisFor(*store, svc, catalogA.bytes);
    CHECK(a.ready && install(store, svc, a, "op-a").changed());

    // The second catalog collides on the component logical ID. No automatic
    // overwrite: the analysis is not ready and names the exact inspected refs.
    auto b = analysisFor(*store, svc, catalogB.bytes);
    CHECK(!b.ready);
    CHECK(b.conflicts.size() == 1);
    const auto& conflict = b.conflicts.front();
    CHECK(conflict.incoming == oneK2k->ref());
    CHECK(conflict.logical == logicalResource(oneK->ref()));
    CHECK(conflict.installed.size() == 1 && conflict.installed.front() == oneK->ref());
    CHECK(conflict.activeBefore == std::optional<DefinitionRef>(oneK->ref()));
    CHECK(!conflict.builtin && conflict.copyAllowed && conflict.replaceAllowed && !conflict.exact);
    CHECK(has(b.plan.validation, "RESOURCE_CONFLICT", "/choices/0"));
    CHECK(readView(*store).version.revision == 1); // analysis is pure
    CHECK(readView(*store).registry.exact(oneK2k->ref()) == nullptr);
    // A conflicting plan can never be installed implicitly.
    auto refusedOverwrite = installCatalog(*store, svc, b, "op-overwrite");
    CHECK(!refusedOverwrite.ok());
    CHECK(!refusedOverwrite.attempted());
    CHECK(has(refusedOverwrite.validation, "RESOURCE_CONFLICT", "/choices/0"));
    CHECK(readView(*store).version.revision == 1);

    // Explicit keep-as-inactive: both hashes coexist, the old active stays.
    auto inactiveChoices = resolveCatalogConflict(conflict, ImportDecision::InstallInactive);
    auto b2 = analysisFor(*store, svc, catalogB.bytes, inactiveChoices);
    CHECK(b2.ready && b2.conflicts.empty());
    CHECK(b2.additions.size() == 2); // the new component hash + the bundle root
    auto installedB = install(store, svc, b2, "op-b");
    CHECK(installedB.ok() && installedB.changed());

    auto view = readView(*store);
    CHECK(view.registry.exact(oneK->ref()) != nullptr);
    CHECK(view.registry.exact(oneK2k->ref()) != nullptr);
    CHECK(view.registry.candidates(logicalResource(oneK->ref())).size() == 2);
    // No last-writer-wins: the palette default is still the originally selected hash.
    CHECK(view.registry.active(logicalResource(oneK->ref())) == std::optional<DefinitionRef>(oneK->ref()));
    CHECK(view.bundleDependencies.at(catalogA.ref) == catalogA.closure);
    CHECK(view.bundleDependencies.at(catalogB.ref) == catalogB.closure);

    // Each bundle exports its own exact hash; the two exports never merge.
    ResourceIssues issues;
    auto exportA = exportCatalog(view, catalogA.ref, issues);
    auto exportB = exportCatalog(view, catalogB.ref, issues);
    CHECK(issues.report().ok() && exportA.ok() && exportB.ok());
    CHECK(exportA.closure[0] == oneK->ref());
    CHECK(exportB.closure[0] == oneK2k->ref());
    CHECK(exportA.bytes != exportB.bytes);
    CHECK(exportCatalog(readView(*store), catalogB.ref, issues).bytes == exportB.bytes);

    // Explicit replace: a third hash is installed only because the caller asked.
    auto c = analysisFor(*store, svc, catalogC.bytes);
    CHECK(!c.ready && c.conflicts.size() == 1);
    CHECK(c.conflicts.front().activeBefore == std::optional<DefinitionRef>(oneK->ref()));
    auto replaceChoices = resolveCatalogConflict(c.conflicts.front(), ImportDecision::SetActive);
    auto c2 = analysisFor(*store, svc, catalogC.bytes, replaceChoices);
    CHECK(c2.ready);
    auto replaced = install(store, svc, c2, "op-c");
    CHECK(replaced.ok() && replaced.changed());
    view = readView(*store);
    CHECK(view.registry.exact(oneK->ref()) != nullptr);
    CHECK(view.registry.exact(oneK2k->ref()) != nullptr);
    CHECK(view.registry.exact(oneK3k->ref()) != nullptr);
    CHECK(view.registry.active(logicalResource(oneK->ref())) == std::optional<DefinitionRef>(oneK3k->ref()));
    CHECK(view.registry.candidates(logicalResource(oneK->ref())).size() == 3);

    // Restart: all hashes and the explicit active choice are reopened, not rescanned.
    store.reset();
    store = openStore(root);
    view = readView(*store);
    CHECK(view.registry.exact(oneK->ref()) != nullptr);
    CHECK(view.registry.exact(oneK2k->ref()) != nullptr);
    CHECK(view.registry.exact(oneK3k->ref()) != nullptr);
    CHECK(view.registry.active(logicalResource(oneK->ref())) == std::optional<DefinitionRef>(oneK3k->ref()));
    CHECK(view.bundleDependencies.at(catalogB.ref) == catalogB.closure);
    CHECK(exportCatalog(view, catalogB.ref, issues).bytes == exportB.bytes);

    // Explicit "keep existing" for a *different* bundle under the same logical
    // ID: the incoming unit is discarded and the installed bundle is untouched.
    Publisher second{oneK2k};
    const auto catalogA2 = manifestFor(second.registry, "demo_catalog_a", {oneK2k->ref()});
    CHECK(catalogA2.ref.id == catalogA.ref.id && !(catalogA2.ref == catalogA.ref));
    auto keep = analysisFor(*store, svc, catalogA2.bytes);
    CHECK(!keep.ready && keep.conflicts.size() == 1);
    CHECK(keep.conflicts.front().incoming == catalogA2.ref);
    CHECK(keep.conflicts.front().installed.size() == 1 &&
          keep.conflicts.front().installed.front() == catalogA.ref);
    auto kept = analysisFor(*store, svc, catalogA2.bytes,
                            resolveCatalogConflict(keep.conflicts.front(), ImportDecision::KeepExisting));
    CHECK(kept.ready && kept.conflicts.empty());
    CHECK(kept.package == catalogA.ref);
    CHECK(kept.closure.empty() && kept.additions.empty());
    CHECK(kept.reused.size() == 1 && kept.reused.front() == catalogA.ref);
    const auto revisionBeforeKeep = readView(*store).version.revision;
    auto keptOutcome = installCatalog(*store, svc, kept, "op-keep-existing");
    CHECK(keptOutcome.ok() && keptOutcome.noop());
    CHECK(keptOutcome.package == catalogA.ref);
    CHECK(readView(*store).version.revision == revisionBeforeKeep);
    CHECK(readView(*store).bundleDependencies.at(catalogA.ref) == catalogA.closure);
}

// ---------------------------------------------------------------------------
// 5. builtin collision derives a copy, never retargets the builtin
// ---------------------------------------------------------------------------

void builtinConflict(const Json& baseComponent) {
    const auto oneK = valid(baseComponent).root;
    const auto oneK2k = valid(variant(baseComponent, "resistance", "2k")).root;
    Publisher publisher{oneK2k};
    const auto catalog = manifestFor(publisher.registry, "demo_catalog_builtin", {oneK2k->ref()});

    Temp temp;
    const auto root = temp.root / "library";
    LibraryStoreOptions options;
    options.builtins = {oneK};
    auto store = openStore(root, options);
    auto svc = service();
    auto view = readView(*store);
    CHECK(view.registry.hasBuiltin(logicalResource(oneK->ref())));
    CHECK(view.registry.exact(oneK->ref()) != nullptr);

    auto analysis = analysisFor(*store, svc, catalog.bytes);
    CHECK(!analysis.ready && analysis.conflicts.size() == 1);
    const auto& conflict = analysis.conflicts.front();
    CHECK(conflict.builtin && conflict.copyAllowed && !conflict.replaceAllowed);
    CHECK(conflict.installed.size() == 1 && conflict.installed.front() == oneK->ref());

    // Explicitly retargeting a builtin is refused by T04's validator.
    auto replaceAttempt = analysisFor(*store, svc, catalog.bytes,
                                      resolveCatalogConflict(conflict, ImportDecision::SetActive));
    CHECK(!replaceAttempt.ready);
    CHECK(has(replaceAttempt.plan.validation, "BUILTIN_ACTIVE_PROTECTED"));

    // The contract default (derived copy) is suggested non-destructively.
    const auto suggestions = suggestCatalogResolutions(analysis);
    CHECK(suggestions.size() == 1 && suggestions.count(oneK2k->ref()) == 1);
    CHECK(suggestions.at(oneK2k->ref()).decision == ImportDecision::CopyAsNewId);
    CHECK(suggestions.at(oneK2k->ref()).activeBefore == conflict.activeBefore);
    auto copied = analysisFor(*store, svc, catalog.bytes, suggestions);
    CHECK(copied.ready && copied.conflicts.empty());
    CHECK(copied.entries.size() == 2);
    const auto& copyEntry = copied.entries.front();
    CHECK(copyEntry.action == CatalogAction::CopyAsNew && copyEntry.resulting);
    CHECK(copyEntry.resulting->id != oneK->ref().id);
    CHECK(!(copyEntry.resulting->contentHash == oneK2k->ref().contentHash));
    auto installed = install(store, svc, copied, "op-builtin-copy");
    CHECK(installed.ok() && installed.changed());

    view = readView(*store);
    CHECK(view.registry.hasBuiltin(logicalResource(oneK->ref())));
    CHECK(view.registry.active(logicalResource(oneK->ref())) == std::optional<DefinitionRef>(oneK->ref()));
    CHECK(view.registry.exact(*copyEntry.resulting) != nullptr);
    CHECK(view.bundleDependencies.at(installed.package).front() == *copyEntry.resulting);

    // Restart keeps the builtin active and the derived copy installed.
    store.reset();
    store = openStore(root, options);
    view = readView(*store);
    CHECK(view.registry.active(logicalResource(oneK->ref())) == std::optional<DefinitionRef>(oneK->ref()));
    CHECK(view.registry.exact(*copyEntry.resulting) != nullptr);
}

// ---------------------------------------------------------------------------
// 6. uninstall retention and the durable-removal boundary
// ---------------------------------------------------------------------------

void uninstall(const Json& baseComponent) {
    const auto oneK = valid(baseComponent).root;
    const auto tenK = valid(variant(baseComponent, "resistance", "10k", "demo_resistor_10k")).root;
    const auto oneK2k = valid(variant(baseComponent, "resistance", "2k")).root;
    const auto unique = valid(variant(baseComponent, "resistance", "470", "demo_resistor_470")).root;
    Publisher publisher{oneK, tenK, oneK2k, unique};
    const auto catalogA = manifestFor(publisher.registry, "demo_catalog_a", {oneK->ref(), tenK->ref()});
    const auto catalogB = manifestFor(publisher.registry, "demo_catalog_b", {oneK2k->ref()});
    const auto catalogC = manifestFor(publisher.registry, "demo_catalog_c", {unique->ref()});
    const auto catalogE = manifestFor(publisher.registry, "demo_catalog_e", {unique->ref()});

    Temp temp;
    const auto root = temp.root / "library";
    auto store = openStore(root);
    auto svc = service();
    auto a = analysisFor(*store, svc, catalogA.bytes);
    CHECK(a.ready && install(store, svc, a, "op-a").changed());
    // B needs an explicit inactive decision for its 2k hash.
    auto b = analysisFor(*store, svc, catalogB.bytes);
    CHECK(!b.ready && b.conflicts.size() == 1);
    auto b2 = analysisFor(*store, svc, catalogB.bytes,
                          resolveCatalogConflict(b.conflicts.front(), ImportDecision::InstallInactive));
    CHECK(b2.ready && install(store, svc, b2, "op-b").changed());
    auto c = analysisFor(*store, svc, catalogC.bytes);
    CHECK(c.ready && install(store, svc, c, "op-c").changed());
    auto e = analysisFor(*store, svc, catalogE.bytes);
    CHECK(e.ready && install(store, svc, e, "op-e").changed());

    const auto view = readView(*store);
    const auto revision = view.version.revision;
    const auto generation = view.generation;
    const auto bytesBefore = indexBytes(root);

    // A: the shared/active 1k hash is retained, the document-held 10k hash is
    // retained. Nothing in A's closure is queued for removal.
    ResourceIssues issues;
    auto planA = planCatalogUninstall(view, catalogA.ref, {tenK->ref()}, issues);
    CHECK(issues.report().ok() && planA.ok());
    CHECK(planA.dependencies == catalogA.closure);
    CHECK(planA.removable.empty());
    CHECK(planA.retained.size() == 2);
    CHECK(planA.retained[0].ref == oneK->ref());
    CHECK(planA.retained[0].reason == CatalogRetainReason::ActiveSelection);
    CHECK(planA.retained[1].ref == tenK->ref());
    CHECK(planA.retained[1].reason == CatalogRetainReason::ReferencedByDocument);
    CHECK(planA.expected.revision == revision && planA.generation == generation);

    // A document that holds the catalog itself blocks the uninstall.
    ResourceIssues inUse;
    CHECK(!planCatalogUninstall(view, catalogC.ref, {catalogC.ref}, inUse).ok());
    CHECK(has(inUse.report(), "CATALOG_IN_USE_BY_DOCUMENT", "/package"));

    // C: its dependency is shared with package E, so it is retained (not removed).
    auto planC = planCatalogUninstall(view, catalogC.ref, {}, issues);
    CHECK(planC.ok() && planC.removable.empty() && planC.retained.size() == 1);
    CHECK(planC.retained.front().ref == unique->ref());
    CHECK(planC.retained.front().reason == CatalogRetainReason::ReferencedByPackage);
    CHECK(planC.retained.front().owners.size() == 1 &&
          planC.retained.front().owners.front() == catalogE.ref);

    // B: its inactive 2k hash is package-owned, unshared and inactive, so it is
    // the only genuinely removable ref of the four packages.
    auto planB = planCatalogUninstall(view, catalogB.ref, {}, issues);
    CHECK(planB.ok() && planB.removable.size() == 1);
    CHECK(planB.removable.front() == oneK2k->ref());
    CHECK(planB.retained.empty());

    // Planning never removes anything: store bytes and visible refs are intact.
    CHECK(indexBytes(root) == bytesBefore);
    CHECK(readView(*store).version.revision == revision);
    CHECK(readView(*store).registry.exact(tenK->ref()) != nullptr);

    // The durable removal is refused because T05 publishes additions/selection
    // changes only; the planner must not delete blobs or rewrite the index.
    auto performed = commitCatalogUninstall(*store, planA, "op-uninstall-a");
    CHECK(!performed.performed && !performed.receipt.has_value());
    CHECK(has(performed.validation, "UNINSTALL_REQUIRES_STORE_REMOVAL"));
    CHECK(indexBytes(root) == bytesBefore);
    CHECK(readView(*store).version.revision == revision);
    CHECK(readView(*store).registry.exact(catalogA.ref) != nullptr);
    CHECK(readView(*store).registry.exact(catalogB.ref) != nullptr);
    CHECK(readView(*store).registry.exact(tenK->ref()) != nullptr);
    ResourceIssues exportIssues;
    CHECK(exportCatalog(readView(*store), catalogA.ref, exportIssues).bytes ==
          exportCatalog(view, catalogA.ref, exportIssues).bytes);

    // An unsafe removal set (a still-active ref) is rejected before the boundary.
    auto unsafePlan = planA;
    unsafePlan.removable.push_back(oneK->ref());
    auto unsafe = commitCatalogUninstall(*store, unsafePlan, "op-uninstall-unsafe");
    CHECK(!unsafe.performed && has(unsafe.validation, "CATALOG_UNINSTALL_UNSAFE"));
    CHECK(indexBytes(root) == bytesBefore);

    // A plan bound to a stale generation is rejected: the store advanced.
    const auto stalePlan = planB;
    auto f = analysisFor(*store, svc, catalogE.bytes); // no-op, but publishes a generation
    auto advanced = install(store, svc, f, "op-e-repeat");
    CHECK(advanced.ok() && advanced.noop());
    CHECK(readView(*store).generation > generation);
    auto stale = commitCatalogUninstall(*store, stalePlan, "op-uninstall-stale");
    CHECK(!stale.performed && has(stale.validation, "STALE_LIBRARY_BINDING"));

    // Unknown packages and non-catalog refs are refused by the planner itself.
    ResourceIssues unknown;
    auto notInstalled = planCatalogUninstall(readView(*store),
                                            manifestFor(publisher.registry, "demo_catalog_absent",
                                                        {unique->ref()}).ref, {}, unknown);
    CHECK(!notInstalled.ok() && has(unknown.report(), "CATALOG_NOT_INSTALLED"));
    ResourceIssues notBundle;
    CHECK(!planCatalogUninstall(readView(*store), oneK->ref(), {}, notBundle).ok());
    CHECK(has(notBundle.report(), "NOT_A_CATALOG_BUNDLE", "/package"));
}

// ---------------------------------------------------------------------------
// 7. interrupted publication leaves no half-visible package
// ---------------------------------------------------------------------------

void interruptedInstall(const Json& baseComponent) {
    const auto oneK = valid(baseComponent).root;
    const auto tenK = valid(variant(baseComponent, "resistance", "10k", "demo_resistor_10k")).root;
    Publisher publisher{oneK, tenK};
    const auto catalog = manifestFor(publisher.registry, "demo_catalog", {oneK->ref(), tenK->ref()});

    Temp temp;
    const auto root = temp.root / "library";
    // The initial index creation must succeed; only the catalog publication is
    // made to fail while staging the next index, so the old generation survives.
    bool inject = false;
    LibraryStoreOptions options;
    options.fault = [&inject](StoreIoStep step) { return inject && step == StoreIoStep::WriteIndex; };
    auto store = openStore(root, options);
    inject = true;
    auto svc = service();
    auto analysis = analysisFor(*store, svc, catalog.bytes);
    CHECK(analysis.ready);
    auto failed = installCatalog(*store, svc, analysis, "op-interrupted");
    CHECK(!failed.ok() && failed.attempted());
    CHECK(failed.receipt->state == CommitState::Failed);
    CHECK(!failed.receipt->changed);
    // Reopening sees the old complete generation: no registration, revision 0.
    store.reset();
    store = openStore(root);
    auto view = readView(*store);
    CHECK(view.version.revision == 0);
    CHECK(view.registry.exact(catalog.ref) == nullptr);
    CHECK(view.bundleDependencies.empty());
    CHECK(view.registry.entries().empty());
    // The pinned plan is still bound to revision 0, so a clean retry completes.
    auto retry = install(store, svc, analysis, "op-interrupted");
    CHECK(retry.ok() && retry.changed());
    view = readView(*store);
    CHECK(view.version.revision == 1);
    CHECK(view.registry.exact(catalog.ref) != nullptr);
    CHECK(view.bundleDependencies.at(catalog.ref) == catalog.closure);
}

// ---------------------------------------------------------------------------
// 8. catalog-specific refusals on non-bundle sources
// ---------------------------------------------------------------------------

void nonBundleSource(const Json& baseComponent) {
    const auto oneK = valid(baseComponent).root;
    Temp temp;
    const auto root = temp.root / "library";
    auto store = openStore(root);
    auto svc = service();
    auto analysis = analysisFor(*store, svc, oneK->canonicalBytes());
    CHECK(!analysis.ready);
    CHECK(has(analysis.plan.validation, "NOT_A_CATALOG_BUNDLE", "/kind"));
    CHECK(!analysis.plan.id.empty()); // T04 accepted the component; only the catalog layer refuses it
    auto refused = installCatalog(*store, svc, analysis, "op-component");
    CHECK(!refused.ok() && has(refused.validation, "NOT_A_CATALOG_BUNDLE", "/kind"));
    CHECK(readView(*store).version.revision == 0);

    // A catalog analysis with a missing operation id never reaches the store.
    const auto tenK = valid(variant(baseComponent, "resistance", "10k", "demo_resistor_10k")).root;
    Publisher publisher{oneK, tenK};
    const auto catalog = manifestFor(publisher.registry, "demo_catalog", {oneK->ref(), tenK->ref()});
    auto ok = analysisFor(*store, svc, catalog.bytes);
    CHECK(ok.ready);
    auto noId = installCatalog(*store, svc, ok, "");
    CHECK(!noId.ok() && has(noId.validation, "INVALID_OPERATION_ID", "/operation_id"));
    CHECK(readView(*store).version.revision == 0);

    // A plan from a different library root is refused before pinning.
    auto otherRoot = temp.root / "other-library";
    auto other = openStore(otherRoot);
    auto foreign = installCatalog(*other, svc, ok, "op-foreign");
    CHECK(!foreign.ok() && has(foreign.validation, "STALE_LIBRARY_BINDING", "/expected/data_root_id"));
    CHECK(readView(*other).version.revision == 0);
}

} // namespace

int main(int argc, char** argv) try {
    CHECK(argc == 2);
    const fs::path fixtures = argv[1];
    const auto catalogExample = parse(readFile(fixtures / "catalog.v1.json"));
    const Json componentExample = catalogExample["resources"][size_t{0}]["document"];
    manifest(componentExample);
    installExportRestart(componentExample);
    replayAfterPlanLoss(componentExample);
    badMember(componentExample);
    twoHashes(componentExample);
    builtinConflict(componentExample);
    uninstall(componentExample);
    interruptedInstall(componentExample);
    nonBundleSource(componentExample);
    std::cout << "PASS pv_catalog_bundle_test: manifest closure, ImportPlan conflicts, index commit, "
                 "deterministic export, uninstall retention, restart and interruption\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
}
