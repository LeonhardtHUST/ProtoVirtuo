#include "storage/app_paths.h"
#include "storage/migration.h"

#include <chrono>
#include <fstream>
#include <iostream>
#include <random>
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace pv;
namespace fs = std::filesystem;
#define CHECK(e) do { if (!(e)) throw std::runtime_error(std::string(#e) + " at line " + std::to_string(__LINE__)); } while (false)

namespace {
struct Temp {
    fs::path root;
    Temp() {
        std::random_device rd;
        const auto base = fs::canonical(fs::temp_directory_path());
        for (int i = 0; i < 20; ++i) {
            auto p = base / ("pv-t05-" + std::to_string(rd()) + "-" + std::to_string(rd()));
            if (fs::create_directory(p)) { root = std::move(p); return; }
        }
        throw std::runtime_error("Could not create isolated test root");
    }
    ~Temp() {
        // Exact directory created successfully by this test, not env/config input.
        if (!root.empty()) { std::error_code ec; fs::remove_all(root, ec); }
    }
};
std::string readFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    CHECK(f.good());
    std::string bytes{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    CHECK(!f.bad());
    return bytes;
}
void writeFile(const fs::path& p, const std::string& bytes) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f << bytes;
    f.close();
    CHECK(f.good());
}
Json parse(const std::string& bytes) { Json j; StrictJsonError e; CHECK(Json::parseStrict(bytes, j, e)); return j; }
std::string canonical(const Json& j) { std::string bytes; CHECK(j.canonicalize(bytes)); return bytes; }
bool has(const ValidationReport& report, const char* code) {
    for (const auto& item : report.issues) if (item.code == code) return true;
    return false;
}
void report(const ValidationReport& r) {
    for (const auto& issue : r.issues) std::cerr << issue.code << " " << issue.jsonPointer << " " << issue.message << '\n';
}
std::unique_ptr<LibraryStore> open(const fs::path& root, LibraryStoreOptions options = {}) {
    ResourceIssues issues;
    auto s = LibraryStore::open(root, std::move(options), issues);
    if (!s) report(issues.report());
    CHECK(s && issues.report().ok());
    return s;
}
LibraryView read(const LibraryStore& s) {
    ResourceIssues issues;
    auto view = s.read(issues);
    if (!view) report(issues.report());
    CHECK(view && issues.report().ok());
    return std::move(*view);
}
struct Prepared { OperationRequest request; PinnedBatch batch; };
Prepared prepare(const LibraryStore& s, ResourceService& service, ResourceSource source, std::string op,
                 const RequestedImportChoices& choices = {}) {
    const auto view = read(s);
    const auto plan = service.preview(std::move(source), view.version, view.registry, choices);
    if (!plan.validation.ok()) report(plan.validation);
    CHECK(plan.validation.ok() && !plan.id.empty());
    ResourceIssues issues;
    auto batch = service.pin(plan.id, issues);
    CHECK(batch);
    service.forget(plan.id);
    return {{{LibraryIdentity{s.rootId()}, std::move(op)}, kLibraryCommitImportCommand, view.version.revision, plan.id}, std::move(batch)};
}
OperationReceipt commit(const LibraryStore& store, const Prepared& prep, CommitState state) {
    ResourceIssues admission;
    auto r = store.commitImport(prep.request, prep.batch, admission);
    if (!r) report(admission.report());
    CHECK(r && admission.report().ok());
    if (r->state != state) report(r->validation);
    CHECK(r->state == state);
    return *r;
}
OperationReceipt lookup(const LibraryStore& store, const OperationKey& key) {
    ResourceIssues issues;
    auto r = store.lookup(key, issues);
    CHECK(r && issues.report().ok());
    return *r;
}
Json renameComponent(Json component, const char* id) {
    component.erase("content_hash");
    component.findMember("meta")->set("id", id);
    return component;
}
Json legacyPart(const Json& component, const char* type, bool replacements = false) {
    auto part = component["part"];
    part.set("type", type);
    Json meta = Json::object(), wrapper = Json::object();
    if (replacements) meta.set("replaces", true);
    wrapper.set("format", "designElectronics-part");
    wrapper.set("version", 2);
    wrapper.set("meta", std::move(meta));
    wrapper.set("part", std::move(part));
    return wrapper;
}

void paths(const Json& component) {
    Temp temp;
    auto appRoot = temp.root / "app";
    ResourceIssues issues;
    auto original = openAppStorage(appRoot, {}, {}, {}, issues);
    CHECK(original && original->paths.effectiveDataRoot == appRoot / "data");
    CHECK(original->paths.historyDir == appRoot / "history" && original->paths.liveDir == appRoot / "agent/instances");
    CHECK(original->paths.settingsFile == appRoot / "config.toml" && !fs::exists(original->paths.settingsFile));
    CHECK(original->paths.autosaveFile == appRoot / "autosave.dez" && !fs::exists(original->paths.autosaveFile));
    CHECK(original->legacyPartsInput == appRoot / "parts" && !fs::exists(*original->legacyPartsInput));
    const auto id = original->paths.dataRootId;
    const auto pending = temp.root / "next";
    CHECK(setPendingDataRoot(*original, pending, issues));
    CHECK(original->paths.effectiveDataRoot == appRoot / "data" && !fs::exists(pending));
    auto review = openAppStorage(appRoot, {}, {}, {}, issues);
    CHECK(review && review->paths.dataRootId == id && review->paths.pendingDataRoot == pending);
    CHECK(has(review->pendingValidation, "PENDING_DATA_ROOT_REVIEW_REQUIRED") && !fs::exists(pending));

    AppEnvironment env;
    env.dataOverride = temp.root / "over";
    env.history = temp.root / "history";
    env.live = temp.root / "live";
    int cutovers = 0;
    auto allow = [&](const LibraryStore& target, const fs::path& previous, const std::optional<fs::path>& legacy, ResourceIssues&) {
        ++cutovers;
        CHECK(target.root() == pending && previous == appRoot / "data" && legacy == appRoot / "parts");
        return read(target).stamp();
    };
    const auto settings = appRoot / "data-root.v1.json";
    const auto remembered = readFile(settings);
    auto over = openAppStorage(appRoot, env, {}, allow, issues);
    CHECK(over && over->overrideActive && over->paths.effectiveDataRoot == *env.dataOverride && cutovers == 0);
    CHECK(over->paths.historyDir == *env.history && over->paths.liveDir == *env.live);
    CHECK(over->paths.partsDir == *env.dataOverride / "parts" && !over->legacyPartsInput);
    CHECK(over->paths.dataRootId != id && readFile(settings) == remembered && !fs::exists(pending));
    ResourceIssues overrideSettings;
    CHECK(!setPendingDataRoot(*over, pending, overrideSettings));
    env.legacyParts = temp.root / "explicit-legacy";
    auto explicitLegacy = openAppStorage(temp.root / "not-created", env, {}, allow, issues);
    CHECK(explicitLegacy && explicitLegacy->legacyPartsInput == env.legacyParts && !fs::exists(temp.root / "not-created"));
    env.dataOverride = "relative";
    ResourceIssues relative;
    CHECK(!openAppStorage(appRoot, env, {}, allow, relative) && has(relative.report(), "DATA_ROOT_NOT_ABSOLUTE"));
    env.dataOverride = fs::path{};
    ResourceIssues empty;
    CHECK(!openAppStorage(appRoot, env, {}, allow, empty) && has(empty.report(), "DATA_ROOT_NOT_ABSOLUTE"));
    env.dataOverride = temp.root / "file";
    writeFile(*env.dataOverride, "no");
    ResourceIssues blocked;
    CHECK(!openAppStorage(appRoot, env, {}, allow, blocked) && cutovers == 0 && readFile(settings) == remembered);

    auto deny = [](const LibraryStore&, const fs::path&, const std::optional<fs::path>&, ResourceIssues& r) -> std::optional<LibraryStamp> {
        r.add("TEST_CONFLICT", "/source"); return std::nullopt;
    };
    auto fallback = openAppStorage(appRoot, {}, {}, deny, issues);
    CHECK(fallback && fallback->paths.dataRootId == id && fallback->paths.pendingDataRoot == pending);
    CHECK(has(fallback->pendingValidation, "TEST_CONFLICT") && readFile(settings) == remembered);
    // Even a concurrent no-op receipt invalidates approval of the exact
    // storage generation, though the target's business revision is the same.
    auto raced = [&](const LibraryStore& target, const fs::path&, const std::optional<fs::path>&, ResourceIssues&) {
        auto writer = open(target.root());
        ResourceService service;
        auto install = prepare(*writer, service, InlineResource{canonical(component)}, "install-before-review");
        CHECK(commit(*writer, install, CommitState::Committed).after == 1);
        const auto stamp = read(target).stamp();
        auto noop = prepare(*writer, service, InlineResource{canonical(component)}, "race-after-review");
        CHECK(commit(*writer, noop, CommitState::Unchanged).after == stamp.version.revision);
        return stamp;
    };
    auto changed = openAppStorage(appRoot, {}, {}, raced, issues);
    CHECK(changed && changed->paths.dataRootId == id && changed->paths.pendingDataRoot == pending);
    CHECK(has(changed->pendingValidation, "PENDING_DATA_ROOT_CHANGED") && readFile(settings) == remembered);
    auto switched = openAppStorage(appRoot, {}, {}, allow, issues);
    CHECK(switched && switched->paths.effectiveDataRoot == pending && cutovers == 1 && !switched->paths.pendingDataRoot);
    CHECK(switched->paths.dataRootId != id && original->paths.dataRootId == id);
    auto restarted = openAppStorage(appRoot, {}, {}, {}, issues);
    CHECK(restarted && restarted->paths.dataRootId == switched->paths.dataRootId);
    CHECK(issues.report().ok());
}

void transactions(const Json& catalog, const Json& component) {
    Temp temp;
    ResourceService service;
    const auto root = temp.root / "store";
    auto store = open(root);
    const auto v0 = read(*store);
    CHECK(v0.version.revision == 0 && v0.generation == 0 && v0.registry.entries().empty());
    const auto source = temp.root / "input.pvbundle";
    writeFile(source, canonical(catalog));
    auto prepared = prepare(*store, service, PathResource{source}, "id/with\"punctuation");
    const auto catalogRef = prepared.batch->descriptors.root->ref();
    const auto depRef = prepared.batch->descriptors.dependencies.front()->ref();
    const auto oldPlan = prepare(*store, service, InlineResource{canonical(renameComponent(component, "stale-part"))}, "stale");
    const auto first = commit(*store, prepared, CommitState::Committed);
    CHECK(first.changed && first.before == 0 && first.after == 1);
    const auto stale = commit(*store, oldPlan, CommitState::Failed);
    CHECK(has(stale.validation, "STALE_LIBRARY_BINDING") && lookup(*store, oldPlan.request.key).state == CommitState::Unknown);
    ResourceIssues expired;
    CHECK(!service.pin(*prepared.request.planId, expired) && has(expired.report(), "PLAN_EXPIRED"));
    fs::remove(source); // exact temporary test-owned external source
    prepared.batch.reset();
    store.reset();
    store = open(root);
    CHECK(store->rootId() == v0.version.dataRootId);
    const auto replay = commit(*store, prepared, CommitState::Committed);
    CHECK(replay.key == first.key && replay.requestDigest == first.requestDigest && replay.before == first.before && replay.after == first.after);
    CHECK(canonical(replay.result) == canonical(first.result));
    auto mismatch = prepared;
    mismatch.request.planId = "different-expired-id";
    CHECK(has(commit(*store, mismatch, CommitState::Failed).validation, "OPERATION_ID_REUSED"));
    mismatch.request.key.id = "never-seen";
    mismatch.request.expectedRevision = *first.after;
    CHECK(has(commit(*store, mismatch, CommitState::Failed).validation, "PLAN_EXPIRED"));

    const auto after = read(*store);
    CHECK(after.generation == 1 && after.bundleDependencies.at(catalogRef).front() == depRef);
    CHECK(after.registry.entries().at(depRef).origin == ResourceOrigin::Bundle);
    auto unchanged = prepare(*store, service, InlineResource{canonical(catalog)}, "no-op");
    const auto noOp = commit(*store, unchanged, CommitState::Unchanged);
    CHECK(!noOp.changed && noOp.before == 1 && noOp.after == 1);
    CHECK(read(*store).generation == 2 && read(*store).version.revision == 1);
    unchanged.batch.reset();
    store = open(root);
    CHECK(lookup(*store, unchanged.request.key).state == CommitState::Unchanged);
    CHECK(commit(*store, unchanged, CommitState::Unchanged).requestDigest == noOp.requestDigest && read(*store).generation == 2);
    auto direct = prepare(*store, service, InlineResource{canonical(component)}, "direct-ownership");
    CHECK(commit(*store, direct, CommitState::Committed).after == 2);
    CHECK(read(*store).registry.entries().at(depRef).origin == ResourceOrigin::User);

    auto changed = component;
    changed.erase("content_hash");
    changed.findMember("meta")->set("name", "changed display name");
    writeFile(source, canonical(changed));
    ResourceIssues check;
    const auto incoming = validateResource(changed, check).root;
    CHECK(incoming);
    auto fresh = prepare(*store, service, PathResource{source}, "source-edit",
                         {{incoming->ref(), {ImportDecision::SetActive, depRef, {}}}});
    writeFile(source, "changed external bytes");
    CHECK(has(commit(*store, fresh, CommitState::Failed).validation, "SOURCE_CHANGED"));
    CHECK(read(*store).generation == 3 && lookup(*store, fresh.request.key).state == CommitState::Unknown);
    writeFile(source, canonical(changed));
    CHECK(commit(*store, fresh, CommitState::Committed).after == 3);
    const auto newer = read(*store);
    CHECK(newer.registry.exact(depRef) && newer.registry.active(logicalResource(depRef)) == incoming->ref());
    CHECK(newer.bundleDependencies.at(catalogRef).front() == depRef);
    CHECK(commit(*store, unchanged, CommitState::Unchanged).after == 1 && read(*store).generation == 4);

    fs::copy(root, temp.root / "copy", fs::copy_options::recursive);
    ResourceIssues wrongRoot;
    CHECK(!LibraryStore::open(temp.root / "copy", {}, wrongRoot) && has(wrongRoot.report(), "LIBRARY_INDEX_INVALID"));
    auto independent = open(temp.root / "independent");
    CHECK(independent->rootId() != store->rootId());
    ResourceIssues other;
    CHECK(!independent->lookup(prepared.request.key, other) && has(other.report(), "STALE_LIBRARY_BINDING"));
    auto invalid = prepared.request;
    invalid.key.scope = std::monostate{};
    ResourceIssues admission;
    CHECK(!store->commitImport(invalid, {}, admission) && has(admission.report(), "INVALID_LIBRARY_REQUEST"));
    CHECK(read(*store).generation == 4);
    const auto oldRoot = temp.root / "relocated";
    CHECK(root == temp.root / "store" && !fs::exists(oldRoot));
    fs::rename(root, oldRoot); // exact temporary root created above
    fs::copy(oldRoot, root, fs::copy_options::recursive);
    ResourceIssues replaced;
    CHECK(!store->read(replaced) && has(replaced.report(), "LIBRARY_IO"));
}

void failures(const Json& catalog, const Json& component) {
    Temp temp;
    ResourceService service;
    const std::vector<StoreIoStep> faultPoints{StoreIoStep::WriteBlob, StoreIoStep::SyncBlob, StoreIoStep::InstallBlob,
        StoreIoStep::SyncBlobDirectory, StoreIoStep::WriteIndex, StoreIoStep::SyncIndex,
        StoreIoStep::ReplaceIndex, StoreIoStep::SyncIndexDirectory};
    std::size_t n = 0;
    for (const auto step : faultPoints) {
        bool armed = false;
        int fired = 0;
        LibraryStoreOptions opts;
        opts.fault = [&](StoreIoStep current) {
            if (!armed || step != current) return false;
            // Index failures occur after all blobs. Earlier blob faults occur on
            // the second blob so a successfully staged file already exists.
            const auto count = ++fired;
            return count == (step <= StoreIoStep::SyncBlobDirectory ? 2 : 1);
        };
        const auto root = temp.root / ("fail-" + std::to_string(++n));
        auto store = open(root, opts);
        const auto old = readFile(root / "index.v1.json");
        const auto prep = prepare(*store, service, InlineResource{canonical(catalog)}, "try");
        armed = true;
        const bool uncertain = step == StoreIoStep::SyncIndexDirectory;
        const auto failed = commit(*store, prep, uncertain ? CommitState::Unknown : CommitState::Failed);
        CHECK(has(failed.validation, uncertain ? "LIBRARY_OUTCOME_UNKNOWN" : "LIBRARY_IO") && fired > 0);
        CHECK(!failed.before && !failed.after && !failed.changed);
        store.reset();
        store = open(root);
        if (uncertain) {
            CHECK(read(*store).version.revision == 1 && lookup(*store, prep.request.key).state == CommitState::Committed);
            CHECK(commit(*store, {prep.request, {}}, CommitState::Committed).after == 1);
        } else {
            CHECK(readFile(root / "index.v1.json") == old);
            CHECK(read(*store).registry.entries().empty() && read(*store).generation == 0);
            CHECK(lookup(*store, prep.request.key).state == CommitState::Unknown);
            CHECK(commit(*store, prep, CommitState::Committed).after == 1);
        }
        CHECK(read(*store).registry.entries().size() == catalog["resources"].size() + 1 && read(*store).generation == 1);
    }
    auto real = open(temp.root / "real-error");
    const auto op = prepare(*real, service, InlineResource{canonical(component)}, "fs-error");
    writeFile(real->root() / "parts", "not a directory");
    CHECK(has(commit(*real, op, CommitState::Failed).validation, "LIBRARY_IO"));
    CHECK(read(*real).generation == 0);
    fs::remove(real->root() / "parts"); // exact temporary file written above
    CHECK(commit(*real, op, CommitState::Committed).after == 1);
    const auto hash = op.batch->descriptors.root->ref().contentHash;
    writeFile(real->root() / "parts" / (hash + ".json"), "corrupt");
    ResourceIssues corrupt;
    CHECK(!LibraryStore::open(real->root(), {}, corrupt) && has(corrupt.report(), "LIBRARY_INDEX_INVALID"));
}

void migrate(const Json& component) {
    Temp temp;
    ResourceValidationOptions validation;
    validation.allowLegacyComponent = true;
    ResourceService service(validation);
    const auto source = temp.root / "classic";
    fs::create_directory(source);
    const auto one = source / "one.dezpart", two = source / "two.dezpart", three = source / "three.dezpart";
    auto old = legacyPart(component, "classic-one");
    writeFile(one, canonical(old));
    writeFile(two, canonical(legacyPart(component, "classic-two")));
    writeFile(source / "unrelated", "ignore");
    auto store = open(temp.root / "migrated");
    ResourceIssues issues;
    const auto inventory = scanLegacyParts(source, issues);
    CHECK(inventory && *inventory == (std::vector<fs::path>{one, two}));
    auto plan = prepareLegacyMigration(*store, service, *inventory, issues);
    CHECK(plan && plan->batches.size() == 2 && read(*store).generation == 0);
    const auto oneRef = plan->batches.front()->descriptors.root->ref();
    const auto saved = readFile(two);
    writeFile(two, "{} changed");
    ResourceIssues swap;
    CHECK(!applyLegacyMigration(*store, *plan, swap) && has(swap.report(), "SOURCE_CHANGED"));
    CHECK(read(*store).registry.entries().empty());
    writeFile(two, saved);
    CHECK(applyLegacyMigration(*store, *plan, issues));
    store = open(store->root());
    auto v = read(*store);
    CHECK(v.version.revision == 1 && v.generation == 1 && v.registry.entries().size() == 2);
    CHECK(v.registry.active(logicalResource(oneRef)) == oneRef && readFile(one) == canonical(old));
    CHECK(readFile(two) == saved);
    ResourceIssues stale;
    CHECK(!applyLegacyMigration(*store, *plan, stale) && has(stale.report(), "STALE_LIBRARY_BINDING"));
    plan = prepareLegacyMigration(*store, service, *inventory, issues);
    CHECK(plan && applyLegacyMigration(*store, *plan, issues) && read(*store).generation == 1);

    old.findMember("meta")->set("name", "competing classic part");
    writeFile(three, canonical(old));
    ResourceIssues conflict;
    CHECK(!prepareLegacyMigration(*store, service, {three}, conflict) && has(conflict.report(), "RESOURCE_CONFLICT"));
    CHECK(read(*store).registry.active(logicalResource(oneRef)) == oneRef);
    auto empty = open(temp.root / "empty");
    auto competing = prepareLegacyMigration(*empty, service, {one, three}, issues);
    CHECK(competing);
    ResourceIssues collisions;
    CHECK(!applyLegacyMigration(*empty, *competing, collisions) && has(collisions.report(), "LEGACY_MIGRATION_CONFLICT"));
    CHECK(read(*empty).generation == 0 && read(*empty).registry.entries().empty());
    writeFile(three, canonical(legacyPart(component, "classic-override", true)));
    ResourceIssues overrideReview;
    CHECK(!prepareLegacyMigration(*empty, service, {three}, overrideReview) && has(overrideReview.report(), "LEGACY_OVERRIDE_REVIEW"));
    auto native = prepare(*empty, service, InlineResource{canonical(component)}, "native");
    CHECK(commit(*empty, native, CommitState::Committed).changed);
    writeFile(three, canonical(component));
    auto notLegacy = prepareLegacyMigration(*empty, service, {three}, issues);
    CHECK(notLegacy);
    ResourceIssues nativeReject;
    CHECK(!applyLegacyMigration(*empty, *notLegacy, nativeReject) && has(nativeReject.report(), "INVALID_LEGACY_MIGRATION_BATCH"));
}

void recoveryPolicy(const Json& catalog, const Json& templateFixture) {
    Temp temp;
    ResourceIssues issues;
    auto validatedCatalog = validateResource(catalog, issues);
    CHECK(issues.report().ok() && validatedCatalog.root && !validatedCatalog.dependencies.empty());
    LibraryStoreOptions missingBuiltinMembers;
    missingBuiltinMembers.builtins.push_back(validatedCatalog.root);
    auto store = open(temp.root / "builtin-catalog", missingBuiltinMembers);
    ResourceService normal;
    const auto catalogPlan = prepare(*store, normal, InlineResource{canonical(catalog)}, "builtin-catalog");
    CHECK(!catalogPlan.batch->changes.registrations.empty());
    const auto rejected = commit(*store, catalogPlan, CommitState::Failed);
    CHECK(has(rejected.validation, "CANDIDATE_NOT_RECOVERABLE"));
    CHECK(read(*store).generation == 0 && lookup(*store, catalogPlan.request.key).state == CommitState::Unknown);
    CHECK(!fs::exists(store->root() / "parts") && !fs::exists(store->root() / "bundles"));

    ResourceValidationOptions compatible;
    const auto projection = templateFixture["normalized"];
    // Exercise the T07 callback boundary using the frozen contract vector;
    // this is not a production template geometry test.
    compatible.normalizeTemplate = [&](Json& doc, ResourceIssues&, const std::string&) {
        doc = projection;
        return true;
    };
    ResourceService templates(compatible);
    store = open(temp.root / "incompatible-template"); // no template recovery validator
    auto incoming = prepare(*store, templates, InlineResource{templateFixture["source_utf8"].str()}, "template");
    CHECK(has(commit(*store, incoming, CommitState::Failed).validation, "CANDIDATE_NOT_RECOVERABLE"));
    CHECK(read(*store).generation == 0 && !fs::exists(store->root() / "templates"));
    CHECK(lookup(*store, incoming.request.key).state == CommitState::Unknown);
    LibraryStoreOptions matching;
    matching.recoveryValidation = compatible;
    const auto root = store->root();
    store.reset();
    store = open(root, matching);
    CHECK(commit(*store, incoming, CommitState::Committed).changed);
    store = open(root, matching);
    CHECK(read(*store).generation == 1 && read(*store).registry.exact(incoming.batch->descriptors.root->ref()));
}

void builtinsAndExhaustion(const Json& component) {
    Temp temp;
    ResourceIssues issues;
    const auto builtin = validateResource(component, issues).root;
    CHECK(builtin);
    LibraryStoreOptions opts;
    opts.builtins.push_back(builtin);
    auto store = open(temp.root / "builtin-store", opts);
    CHECK(read(*store).registry.hasBuiltin(logicalResource(builtin->ref())));
    CHECK(!fs::exists(store->root() / "parts"));
    ResourceService service;
    const auto reuse = prepare(*store, service, InlineResource{canonical(component)}, "reuse");
    CHECK(commit(*store, reuse, CommitState::Unchanged).after == 0 && !fs::exists(store->root() / "parts"));

    const auto exhausted = temp.root / "exhausted";
    store = open(exhausted);
    const auto indexPath = exhausted / "index.v1.json";
    store.reset();
    auto index = parse(readFile(indexPath));
    index.set("generation", static_cast<std::int64_t>(kMaxWireInteger));
    index.set("revision", static_cast<std::int64_t>(kMaxWireInteger));
    writeFile(indexPath, canonical(index)); // synthetic high water mark, never a production store
    store = open(exhausted);
    auto next = prepare(*store, service, InlineResource{canonical(component)}, "beyond-max");
    CHECK(has(commit(*store, next, CommitState::Failed).validation, "REVISION_EXHAUSTED"));
    CHECK(read(*store).version.revision == kMaxWireInteger && !fs::exists(exhausted / "parts"));
}

#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
void expectExit(pid_t child, int code) {
    int status = 0;
    CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == code);
}
void processes(const Json& catalog) {
    Temp temp;
    ResourceService service;
    // Cold reopen after killing the writer at native publish boundaries. This
    // tests kernel process teardown, not power loss or filesystem corruption.
    for (const auto point : {StoreIoStep::ReplaceIndex, StoreIoStep::SyncIndexDirectory}) {
        const auto root = temp.root / (point == StoreIoStep::ReplaceIndex ? "old" : "new");
        auto store = open(root);
        auto prep = prepare(*store, service, InlineResource{canonical(catalog)}, "process-crash");
        const auto child = fork();
        if (child == 0) {
            try {
                bool armed = false;
                LibraryStoreOptions opts;
                opts.fault = [&](StoreIoStep s) { if (armed && s == point) _exit(74); return false; };
                auto writer = open(root, opts);
                armed = true;
                ResourceIssues admission;
                writer->commitImport(prep.request, prep.batch, admission);
            } catch (...) {}
            _exit(75);
        }
        expectExit(child, 74);
        store = open(root);
        if (point == StoreIoStep::ReplaceIndex) {
            CHECK(read(*store).generation == 0 && read(*store).registry.entries().empty());
            CHECK(lookup(*store, prep.request.key).state == CommitState::Unknown);
        } else {
            CHECK(read(*store).generation == 1 && read(*store).registry.entries().size() == catalog["resources"].size() + 1);
            CHECK(commit(*store, {prep.request, {}}, CommitState::Committed).after == 1);
        }
    }
    auto store = open(temp.root / "racing");
    commit(*store, prepare(*store, service, InlineResource{canonical(catalog)}, "install"), CommitState::Committed);
    const auto noOp = prepare(*store, service, InlineResource{canonical(catalog)}, "racing-no-op");
    int gate[2];
    CHECK(pipe(gate) == 0);
    const auto entry = [&] {
        const auto pid = fork();
        if (pid == 0) {
            close(gate[1]);
            char go;
            if (::read(gate[0], &go, 1) != 1) _exit(2);
            close(gate[0]);
            try { commit(*store, noOp, CommitState::Unchanged); }
            catch (...) { _exit(3); }
            _exit(0);
        }
        return pid;
    };
    const auto a = entry();
    const auto b = entry();
    close(gate[0]);
    CHECK(::write(gate[1], "--", 2) == 2);
    close(gate[1]);
    expectExit(a, 0);
    expectExit(b, 0);
    CHECK(read(*store).version.revision == 1 && read(*store).generation == 2);
}
#endif
} // namespace

int main(int argc, char** argv) try {
    CHECK(argc == 2);
    const fs::path fixtures = argv[1];
    const auto catalog = parse(readFile(fixtures / "catalog.v1.json"));
    const auto component = catalog["resources"][std::size_t{0}]["document"];
    ResourceIssues issues;
    OperationRequest vector{{LibraryIdentity{"test-store"}, "any-id"}, kLibraryCommitImportCommand, 7, "plan-demo"};
    const auto example = parse(readFile(fixtures / "operation-receipt.json"));
    CHECK(libraryRequestDigest(vector, issues) == example["receipt"]["request_digest"].str());
    paths(component);
    std::cout << "PASS bootstrap paths and deferred promotion\n";
    transactions(catalog, component);
    std::cout << "PASS durable receipt replay, CAS, no-op generation, ownership and exact refs\n";
    failures(catalog, component);
    std::cout << "PASS filesystem failure injection (8 points) and real filesystem error\n";
    migrate(component);
    std::cout << "PASS prepared migration, conflicts, idempotence and source recheck\n";
    recoveryPolicy(catalog, parse(readFile(fixtures / "template-normalization.json")));
    builtinsAndExhaustion(component);
    std::cout << "PASS candidate recovery policy, builtins not unpacked, revision exhaustion\n";
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__)
    processes(catalog);
    std::cout << "PASS native cross-process lock race and interruption/reopen\n";
#else
    std::cout << "NOT_RUN POSIX process interruption and lock race on this platform\n";
#endif
    return 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL " << e.what() << '\n';
    return 1;
}
