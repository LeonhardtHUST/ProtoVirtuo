// designElectronics — the resource manager and the canvas assembly entry (T13).
//
// One page, opened from the Settings sheet, with two modes:
//
//   * Resources — the four resource kinds (templates, components, catalogs,
//     assemblies) from the installed library, a preview of the selected exact
//     descriptor, a default-template selection, export, a constrained removal
//     review, and an import flow that shows the *same* structured report MCP
//     returns. The page never decodes, validates, plans or commits a resource
//     itself: every answer comes from the T04 ResourceService, the T11 catalog
//     layer, the T05 LibraryStore and the T12 assembly commands.
//   * Assemblies — capture the conductive closure of the current canvas
//     selection, preview the required support, choose a host anchor, then
//     preview and apply the insertion (one document transaction, one undo step).
//
// Persistence is asynchronous: a long store commit runs on a worker thread and
// the page reports progress. The completion is accepted only when the exact
// root/revision it was bound to is still the one that came back; a stale, failed
// or unknown completion keeps the page's dirty flag set, so a later frame cannot
// present an old library as current.
//
// Build note: the page lives in a header because T13's file lease does not
// include CMakeLists.txt (see the handoff: adding src/ui/*.cpp to DE_SOURCES is
// an integration request). The translation literals deliberately stay in
// panels_settings.cpp: tools/i18n_check.py only scans src/*.{cpp,h}, so a key
// literal that exists only in src/ui/ would be reported as "never used".
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "app.h"
#include "commands/assembly_commands.h"
#include "i18n.h"
#include "partmodels.h"
#include "resources/assembly_bundle.h"
#include "resources/builtin_templates.h"
#include "resources/catalog_bundle.h"
#include "resources/resource_registry.h"
#include "resources/resource_service.h"
#include "resources/template_model.h"
#include "resources/resource_validation.h"
#include "storage/library_store.h"

namespace rm {

// Every string the page renders: the including translation unit defines
// RM_KEYS(X) once (panels_settings.cpp) and both the enum and the literal table
// expand it, so a new label cannot be added without a translation key.
#ifndef RM_KEYS
#error "define RM_KEYS(X) before including ui/resource_manager.h (see panels_settings.cpp)"
#endif

enum class K {
#define RM_ENUM_ENTRY(name, text) name,
    RM_KEYS(RM_ENUM_ENTRY)
#undef RM_ENUM_ENTRY
    Count
};

// The literal table is defined in panels_settings.cpp (same repository lease).
const char* key(K k);

inline const char* kindKey(int index) {
    switch (index) {
        case 0: return key(K::KindTemplates);
        case 1: return key(K::KindComponents);
        case 2: return key(K::KindCatalogs);
        default: return key(K::KindAssemblies);
    }
}

inline pv::ResourceKind kindAt(int index) {
    switch (index) {
        case 0: return pv::ResourceKind::Template;
        case 1: return pv::ResourceKind::Component;
        case 2: return pv::ResourceKind::CatalogBundle;
        default: return pv::ResourceKind::AssemblyBundle;
    }
}

inline const char* originKey(pv::ResourceOrigin origin) {
    switch (origin) {
        case pv::ResourceOrigin::Builtin: return key(K::OriginBuiltin);
        case pv::ResourceOrigin::Bundle: return key(K::OriginBundle);
        case pv::ResourceOrigin::Document: return key(K::OriginDocument);
        default: return key(K::OriginUser);
    }
}

inline std::string shortHash(const std::string& hash) {
    return hash.size() > 12 ? hash.substr(0, 12) + "…" : hash;
}

inline std::string kindExtension(pv::ResourceKind kind) {
    switch (kind) {
        case pv::ResourceKind::Template: return ".pvtemplate";
        case pv::ResourceKind::Component: return ".dezpart";
        case pv::ResourceKind::CatalogBundle: return ".pvbundle";
        case pv::ResourceKind::AssemblyBundle: return ".pvbundle";
        default: return ".json";
    }
}

inline std::string kindShortName(pv::ResourceKind kind) {
    switch (kind) {
        case pv::ResourceKind::Template: return "template";
        case pv::ResourceKind::Component: return "component";
        case pv::ResourceKind::CatalogBundle: return "catalog";
        case pv::ResourceKind::AssemblyBundle: return "assembly";
        default: return "resource";
    }
}

// ---------------------------------------------------------------------------
// Async persistence state
//
// Kept pure (no SDL/App dependency) so the ordering rules can be asserted on
// their own: a failed, stale or unknown completion never clears `dirty`.
// ---------------------------------------------------------------------------
struct Persistence {
    enum class Phase { Idle, Running, Succeeded, Failed, Stale };

    Phase phase = Phase::Idle;
    bool dirty = false;
    std::string code;
    std::string detail;
    std::string operationId;
    std::string boundRootId;
    pv::Revision boundRevision = 0;
    pv::Revision resultRevision = 0;
    std::uint64_t startedMs = 0;
    std::uint64_t finishedMs = 0;

    bool running() const { return phase == Phase::Running; }

    void begin(std::string operation, std::string root, pv::Revision revision, std::uint64_t now) {
        phase = Phase::Running;
        dirty = true;
        code.clear();
        detail.clear();
        operationId = std::move(operation);
        boundRootId = std::move(root);
        boundRevision = revision;
        resultRevision = 0;
        startedMs = now;
        finishedMs = 0;
    }

    // The single place that may clear `dirty`. `fresh` is true only when the
    // completion's root and revision are exactly the ones the commit was bound
    // to; anything else (failed, stale, unknown) keeps the dirty flag set.
    bool complete(bool commitOk, std::string completionCode, bool fresh, pv::Revision revision,
                  std::uint64_t now) {
        resultRevision = revision;
        finishedMs = now;
        code = std::move(completionCode);
        if (!commitOk || !fresh) {
            phase = commitOk ? Phase::Stale : Phase::Failed;
            dirty = true;
            return false;
        }
        phase = Phase::Succeeded;
        dirty = false;
        code.clear();
        return true;
    }

    void fail(std::string failureCode, std::string message, std::uint64_t now) {
        phase = Phase::Failed;
        dirty = true;
        code = std::move(failureCode);
        detail = std::move(message);
        finishedMs = now;
    }

    void ignore(std::string why, std::uint64_t now) {
        phase = Phase::Stale;
        dirty = true;
        code = "STALE_LIBRARY_STATE";
        detail = std::move(why);
        finishedMs = now;
    }
};

// ---------------------------------------------------------------------------
// Page state
// ---------------------------------------------------------------------------

class ResourceManager {
public:
    void draw(App& app, Rect body);

private:
    // One durable commit on a worker thread. Results are written once and read
    // only after `done` is published under the same lock.
    struct CommitJob {
        std::atomic<bool> done{false};
        bool progressLogged = false;
        std::mutex mutex;
        bool opened = false;
        std::optional<pv::OperationReceipt> receipt;
        pv::ValidationReport openIssues;
        pv::ValidationReport commitIssues;
        pv::ValidationReport readIssues;
        std::optional<pv::LibraryView> view;
        // Last member on purpose: its destructor joins the worker before the
        // fields above are destroyed.
        std::future<void> future;
    };

    enum class Mode { Resources, Assemblies };
    enum class Severity { Info, Ok, Warning, Error };

    // ---- persistent page state ----
    App* app_ = nullptr;
    Mode mode_ = Mode::Resources;
    int kind_ = 0;

    bool libraryInitialized_ = false;
    bool libraryReady_ = false;
    bool lazyOverride_ = false;
    std::filesystem::path dataRoot_;
    std::vector<pv::ResourceSnapshot> builtins_;
    std::unique_ptr<pv::ResourceService> service_;
    std::unique_ptr<pv::ResourceService> trustedService_;
    // The service that produced the current plan. Plans are owned per service:
    // pin/forget must use the same instance that previewed the source.
    pv::ResourceService* planService_ = nullptr;
    std::unique_ptr<pv::LibraryStore> ownStore_;
    pv::LibraryStore* store_ = nullptr;
    std::optional<pv::LibraryView> view_;
    pv::ValidationReport libraryReport_;

    std::vector<pv::DefinitionRef> rows_;
    pv::DefinitionRef selectedRef_;
    bool hasSelected_ = false;

    // import
    std::vector<std::filesystem::path> files_;
    bool filesScanned_ = false;
    std::string importPath_;
    pv::ImportPlan plan_;
    bool hasPlan_ = false;
    bool planIsDefault_ = false;
    pv::RequestedImportChoices choices_;
    pv::PinnedBatch batch_;

    // removal review (never performs a write)
    bool hasRemoval_ = false;
    pv::CatalogUninstallPlan removal_;

    // A conflict decision re-runs the service preview. It must not replace the
    // plan while its choice list is being drawn, so the decision is applied at
    // the start of the next frame.
    bool hasPendingResolve_ = false;
    pv::ImportChoice pendingChoice_;
    pv::ImportDecision pendingDecision_ = pv::ImportDecision::Reject;

    // persistence
    Persistence persist_;
    std::shared_ptr<CommitJob> job_;
    std::uint64_t operationSerial_ = 0;

    // assembly
    std::string assemblyId_ = "t13-assembly";
    std::string assemblyName_ = "T13 capture";
    std::string assemblyVersion_;
    int supportPolicy_ = 0;  // 0 include_required, 1 require_explicit, 2 include_all
    bool preserveGlobalNets_ = false;
    std::vector<int> acceptedSupport_;
    bool captured_ = false;
    pv::AssemblyCapture capture_;
    pv::ValidationReport captureReport_;
    std::string captureCode_;
    float anchorX_ = 0, anchorY_ = 0;
    std::string anchorXText_ = "0", anchorYText_ = "0";
    int rotation_ = 0;
    bool flip_ = false;
    bool hasInsert_ = false;
    bool insertApplied_ = false;
    pv::AssemblyInsertResult insert_;
    pv::ValidationReport insertReport_;

    // status line
    std::string status_;
    Severity statusSeverity_ = Severity::Info;

    // -----------------------------------------------------------------------
    // helpers
    // -----------------------------------------------------------------------
    static void logLine(const char* format, ...);

    static pv::ResourceValidationOptions validationOptions() {
        pv::ResourceValidationOptions options = pv::classicPartResourceOptions();
        options.normalizeTemplate = pv::normalizeTemplate;
        options.validateDomain = &pv::validateAssemblyBundleDomain;
        return options;
    }

    // Bundle closure rows are document projections: a bundle source is validated
    // with the same resolved-legacy switch trusted storage uses on reopen. Author
    // components/templates stay on the strict service and can never claim the
    // reserved legacy namespace.
    static pv::ResourceValidationOptions trustedValidationOptions() {
        pv::ResourceValidationOptions options = validationOptions();
        options.allowResolvedLegacy = true;
        return options;
    }

    static std::string formatRef(const pv::DefinitionRef& ref) {
        std::string out = kindShortName(ref.kind) + ":" + ref.id;
        if (ref.variant != "default") out += "[" + ref.variant + "]";
        out += "@" + shortHash(ref.contentHash);
        return out;
    }

    void setStatus(Severity severity, const std::string& text) {
        statusSeverity_ = severity;
        status_ = text;
    }

    void bind(App& app) {
        // A different App means a different library/document session: drop the
        // previous page state (including any in-flight job, whose destructor
        // joins the worker before the next commit starts).
        job_.reset();
        app_ = &app;
        libraryInitialized_ = false;
        libraryReady_ = false;
        lazyOverride_ = false;
        dataRoot_.clear();
        builtins_.clear();
        service_.reset();
        // Plans are owned per service: drop the pointers with their owners too.
        trustedService_.reset();
        planService_ = nullptr;
        hasPlan_ = false;
        plan_ = pv::ImportPlan{};
        batch_.reset();
        choices_.clear();
        ownStore_.reset();
        store_ = nullptr;
        view_.reset();
        libraryReport_ = pv::ValidationReport{};
        rows_.clear();
        hasSelected_ = false;
        selectedRef_ = pv::DefinitionRef{};
        files_.clear();
        filesScanned_ = false;
        importPath_.clear();
        hasPlan_ = false;
        planIsDefault_ = false;
        plan_ = pv::ImportPlan{};
        choices_.clear();
        batch_.reset();
            hasRemoval_ = false;
        hasPendingResolve_ = false;
        pendingDecision_ = pv::ImportDecision::Reject;
        persist_ = Persistence{};
        mode_ = Mode::Resources;
        kind_ = 0;
        captured_ = false;
        capture_ = pv::AssemblyCapture{};
        captureReport_ = pv::ValidationReport{};
        captureCode_.clear();
        acceptedSupport_.clear();
        hasInsert_ = false;
        insertApplied_ = false;
        insert_ = pv::AssemblyInsertResult{};
        insertReport_ = pv::ValidationReport{};
        status_.clear();
        statusSeverity_ = Severity::Info;
    }

    // ---- library ---------------------------------------------------------
    void ensureLibrary(App& app);
    void reloadView();
    void installBuiltinView();
    void scanFiles(App& app);

    pv::ResourceSnapshot selectedSnapshot() const {
        if (!view_ || !hasSelected_) return {};
        return view_->registry.exact(selectedRef_);
    }

    const pv::RegistryEntry* selectedEntry() const {
        if (!view_ || !hasSelected_) return nullptr;
        auto it = view_->registry.entries().find(selectedRef_);
        return it == view_->registry.entries().end() ? nullptr : &it->second;
    }

    bool selectedIsActive() const {
        if (!view_ || !hasSelected_) return false;
        auto active = view_->registry.active(pv::logicalResource(selectedRef_));
        return active && *active == selectedRef_;
    }

    void rebuildRows();
    void logTranslationCoverage();

    std::vector<std::filesystem::path> importDirectories(App& app) const;
    void previewFile(App& app, const std::filesystem::path& path, bool resetChoices = true);
    static bool bundleSource(const std::filesystem::path& path);
    void previewDefaultSelection(App& app);
    bool planReady() const;
    void resolveConflict(const pv::ImportChoice& choice, pv::ImportDecision decision);
    void applyPendingResolve();
    void startCommit(App& app);
    void pumpCommit(App& app);
    void exportSelection(App& app);
    void reviewRemoval(App& app);

    // ---- assembly --------------------------------------------------------
    void captureSelection(App& app);
    void saveCapture(App& app);
    void previewInsert(App& app, bool apply);
    float selectionAnchorX(App& app) const;
    float selectionAnchorY(App& app) const;

    // ---- drawing ---------------------------------------------------------
    void drawTabs(App& app, Rect body, Rect& content, Rect& footer);
    void drawResources(App& app, Rect area);
    void drawResourceList(App& app, Rect area);
    void drawImportList(App& app, Rect area);
    void drawPreview(App& app, Rect area);
    void drawAssemblies(App& app, Rect area);
    void drawFooter(App& app, Rect area);
    void drawReport(App& app, const pv::ValidationReport& report, float& y, Rect area, int maxRows);
};

// ===========================================================================
// Implementation
// ===========================================================================

inline void ResourceManager::logLine(const char* format, ...) {
    std::va_list args;
    va_start(args, format);
    std::vfprintf(stdout, format, args);
    va_end(args);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

namespace detail {

inline std::string firstCode(const pv::ValidationReport& report, const char* fallback) {
    return report.issues.empty() ? std::string(fallback) : report.issues.front().code;
}

inline std::string firstPointer(const pv::ValidationReport& report) {
    return report.issues.empty() ? std::string() : report.issues.front().jsonPointer;
}

inline std::string firstMessage(const pv::ValidationReport& report) {
    return report.issues.empty() ? std::string() : report.issues.front().message;
}

inline std::string commitStateName(pv::CommitState state) {
    switch (state) {
        case pv::CommitState::Unchanged: return "unchanged";
        case pv::CommitState::Queued: return "queued";
        case pv::CommitState::Running: return "running";
        case pv::CommitState::Committed: return "committed";
        case pv::CommitState::Failed: return "failed";
        case pv::CommitState::Cancelled: return "cancelled";
        case pv::CommitState::Unknown: return "unknown";
    }
    return "unknown";
}

inline const char* decisionKey(pv::ImportDecision decision) {
    switch (decision) {
        case pv::ImportDecision::KeepExisting: return key(K::ChoiceKeep);
        case pv::ImportDecision::InstallInactive: return key(K::ChoiceInstall);
        case pv::ImportDecision::SetActive: return key(K::ChoiceActive);
        case pv::ImportDecision::CopyAsNewId: return key(K::ChoiceCopy);
        case pv::ImportDecision::Reject: return key(K::ChoiceReject);
    }
    return key(K::ChoiceReject);
}

}  // namespace detail

// ---------------------------------------------------------------------------
// Library bootstrap and refresh
// ---------------------------------------------------------------------------

inline void ResourceManager::ensureLibrary(App& app) {
    if (libraryInitialized_) return;
    libraryInitialized_ = true;
    service_ = std::make_unique<pv::ResourceService>(validationOptions());
    trustedService_ = std::make_unique<pv::ResourceService>(trustedValidationOptions());

    pv::ResourceIssues builtinIssues;
    if (auto templates = pv::loadBuiltinTemplates(builtinIssues)) builtins_ = *templates;
    else libraryReport_ = builtinIssues.report();

#ifdef PV_NATIVE_STORAGE
    if (app.storage && app.storage->library) {
        // Normal session: the store resolved by App bootstrap. Never reopen it.
        store_ = app.storage->library.get();
        dataRoot_ = app.storage->library->root();
        reloadView();
    } else if (!app.readOnly) {
        // Screenshot/viewer sessions skip the bootstrap store. An explicit
        // absolute PV_DATA_DIR is the system's own library override, so the
        // page may open it here; without it the page stays preview-only.
        const pv::AppEnvironment env = pv::AppEnvironment::capture();
        if (env.dataOverride && !env.dataOverride->empty()) {
            lazyOverride_ = true;
            pv::LibraryStoreOptions options;
            options.recoveryValidation = validationOptions();
            options.builtins = builtins_;
            pv::ResourceIssues openIssues;
            ownStore_ = pv::LibraryStore::open(*env.dataOverride, options, openIssues);
            if (ownStore_) {
                store_ = ownStore_.get();
                dataRoot_ = ownStore_->root();
                reloadView();
            } else {
                libraryReport_ = openIssues.report();
                logLine("[resource-manager] library open failed code=%s",
                        detail::firstCode(libraryReport_, "LIBRARY_OPEN_FAILED").c_str());
            }
        }
    }
#endif

    if (!view_) installBuiltinView();
    scanFiles(app);
    rebuildRows();
    if (!libraryReport_.issues.empty())
        setStatus(Severity::Error,
                  trf(key(K::PersistFailed), {detail::firstCode(libraryReport_, "LIBRARY_READ_FAILED")}));
    logTranslationCoverage();
    logLine("[resource-manager] session ready=%d builtins=%zu root=%s lazy_override=%d",
            libraryReady_ ? 1 : 0, builtins_.size(), dataRoot_.empty() ? "-" : dataRoot_.u8string().c_str(),
            lazyOverride_ ? 1 : 0);
}

inline void ResourceManager::installBuiltinView() {
    pv::ResourceIssues issues;
    pv::ResourceRegistry registry;
    std::vector<pv::RegistryEntry> entries;
    entries.reserve(builtins_.size());
    for (const auto& snapshot : builtins_) entries.push_back({snapshot, pv::ResourceOrigin::Builtin});
    if (!registry.scan(entries, {}, issues) || (!issues.report().ok() && libraryReport_.issues.empty()))
        libraryReport_ = issues.report();
    pv::LibraryView view;
    view.version.dataRootId = "builtin-preview";
    view.version.revision = 0;
    view.generation = 0;
    view.registry = std::move(registry);
    view_ = std::move(view);
    libraryReady_ = false;
}

inline void ResourceManager::reloadView() {
    if (!store_) {
        installBuiltinView();
        return;
    }
    pv::ResourceIssues issues;
    auto view = store_->read(issues);
    libraryReport_ = issues.report();
    if (!view) {
        libraryReady_ = false;
        installBuiltinView();
        return;
    }
    view_ = *view;
    libraryReady_ = true;
    rebuildRows();
}

inline void ResourceManager::rebuildRows() {
    rows_.clear();
    if (!view_) return;
    for (const auto& [ref, entry] : view_->registry.entries()) {
        (void)entry;
        if (ref.kind == kindAt(kind_)) rows_.push_back(ref);
    }
    if (hasSelected_ && !view_->registry.exact(selectedRef_)) {
        hasSelected_ = false;
        selectedRef_ = pv::DefinitionRef{};
    }
}

inline void ResourceManager::logTranslationCoverage() {
    std::size_t missing = 0;
    for (int i = 0; i < static_cast<int>(K::Count); ++i) {
        const char* text = key(static_cast<K>(i));
        if (!text || !*text || !i18n::exists(text)) {
            ++missing;
            if (missing <= 8) logLine("[resource-manager] i18n missing key=%s", text ? text : "(empty)");
        }
    }
    logLine("[resource-manager] i18n missing=%zu lang=%s", missing, i18n::lang().c_str());
}

inline std::vector<std::filesystem::path> ResourceManager::importDirectories(App& app) const {
    std::vector<std::filesystem::path> dirs;
#ifdef PV_NATIVE_STORAGE
    if (app.storage && app.storage->library) {
        dirs.push_back(app.storage->paths.bundlesDir);
        dirs.push_back(app.storage->paths.templatesDir);
        dirs.push_back(app.storage->paths.partsDir);
        dirs.push_back(app.storage->paths.bundlesDir.parent_path() / "imports");
        return dirs;
    }
#else
    (void)app;
#endif
    if (!dataRoot_.empty()) {
        dirs.push_back(dataRoot_ / "bundles");
        dirs.push_back(dataRoot_ / "templates");
        dirs.push_back(dataRoot_ / "parts");
        // A capture saved by this page lands here and goes back in through the
        // same ResourceService import as any other bundle file.
        dirs.push_back(dataRoot_ / "imports");
    }
    return dirs;
}

inline void ResourceManager::scanFiles(App& app) {
    files_.clear();
    filesScanned_ = true;
    std::size_t scanned = 0;
    std::error_code ec;
    for (const auto& dir : importDirectories(app)) {
        if (!std::filesystem::is_directory(dir, ec)) continue;
        for (std::filesystem::directory_iterator it(dir, ec), end; it != end && !ec; it.increment(ec)) {
            if (files_.size() >= 96) break;
            const std::filesystem::path& path = it->path();
            if (!it->is_regular_file(ec)) continue;
            const std::string name = path.filename().u8string();
            const auto dot = name.find_last_of('.');
            if (dot == std::string::npos) continue;
            // The library stores immutable content-addressed blobs as
            // <64-hex>.json inside the same directories: they are installed
            // resources, not import sources.
            const std::string stem = name.substr(0, dot);
            if (stem.size() == 64 &&
                std::all_of(stem.begin(), stem.end(), [](char c) {
                    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
                }))
                continue;
            std::string ext = name.substr(dot);
            for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (ext != ".pvtemplate" && ext != ".dezpart" && ext != ".pvbundle" && ext != ".json") continue;
            std::error_code sizeError;
            const auto size = std::filesystem::file_size(path, sizeError);
            if (sizeError || size > pv::kMaxResourceBytes) continue;
            files_.push_back(path);
            ++scanned;
        }
    }
    std::sort(files_.begin(), files_.end());
    logLine("[resource-manager] files=%zu root=%s", scanned, dataRoot_.empty() ? "-" : dataRoot_.u8string().c_str());
}

// ---------------------------------------------------------------------------
// Import preview and conflict resolution
// ---------------------------------------------------------------------------

inline bool ResourceManager::planReady() const {
    if (!hasPlan_ || plan_.id.empty() || !plan_.validation.ok()) return false;
    for (const auto& choice : plan_.choices)
        if (choice.decision == pv::ImportDecision::Reject) return false;
    return true;
}

// A bundle carries frozen closure rows, so it is validated as trusted storage
// content rather than as an author-supplied descriptor. Classify it by the
// parsed format/version/kind (a bundle descriptor uses `"kind":"catalog"` or
// `"kind":"assembly"`), never by a guessed marker substring.
inline bool ResourceManager::bundleSource(const std::filesystem::path& path) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size == 0 || size > pv::kMaxResourceBytes) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Json document;
    StrictJsonError error;
    if (!Json::parseStrict(text, document, error, pv::kMaxResourceBytes)) return false;
    return pv::isBundleDocument(document);
}

inline void ResourceManager::previewFile(App& app, const std::filesystem::path& path, bool resetChoices) {
    (void)app;
    if (!service_ || !view_) return;
    if (resetChoices) choices_.clear();
    hasPlan_ = false;
    planIsDefault_ = false;
    batch_.reset();
    hasRemoval_ = false;
    importPath_ = path.u8string();
    planService_ = bundleSource(path) ? trustedService_.get() : service_.get();
    plan_ = planService_->preview(pv::PathResource{path}, view_->version, view_->registry, choices_);
    hasPlan_ = true;
    std::size_t conflicts = 0, rejects = 0;
    for (const auto& choice : plan_.choices) {
        if (choice.decision == pv::ImportDecision::Reject) ++rejects;
        if (view_->registry.conflicted(pv::logicalResource(choice.incoming))) ++conflicts;
    }
    if (!planReady()) {
        const std::string code = detail::firstCode(plan_.validation, "IMPORT_REJECTED");
        logLine("[resource-manager] preview file=%s ok=0 code=%s pointer=%s errors=%zu rejects=%zu",
                path.filename().u8string().c_str(), code.c_str(), detail::firstPointer(plan_.validation).c_str(),
                plan_.validation.errorCount, rejects);
        setStatus(Severity::Error, trf(key(K::PlanBlocked), {code}));
    } else {
        logLine("[resource-manager] preview file=%s ok=1 plan=%s choices=%zu conflicts=%zu rejects=%zu",
                path.filename().u8string().c_str(), plan_.id.c_str(), plan_.choices.size(), conflicts, rejects);
        setStatus(Severity::Ok, trf(key(K::PlanReady), {std::to_string(plan_.choices.size())}));
    }
}

inline void ResourceManager::resolveConflict(const pv::ImportChoice& choice, pv::ImportDecision decision) {
    // The choice list is being iterated by the current draw, so the expensive
    // re-preview is deferred to the next frame.
    hasPendingResolve_ = true;
    pendingChoice_ = choice;
    pendingDecision_ = decision;
}

inline void ResourceManager::applyPendingResolve() {
    if (!hasPendingResolve_) return;
    hasPendingResolve_ = false;
    pv::RequestedImportChoice request;
    request.decision = pendingDecision_;
    request.activeBefore = pendingChoice_.activeBefore;
    choices_[pendingChoice_.incoming] = request;
    logLine("[resource-manager] conflict decision ref=%s decision=%s",
            formatRef(pendingChoice_.incoming).c_str(), tr(detail::decisionKey(pendingDecision_)).c_str());
    if (planIsDefault_)
        previewDefaultSelection(*app_);
    else if (!importPath_.empty())
        previewFile(*app_, std::filesystem::u8path(importPath_), false);
}

inline void ResourceManager::previewDefaultSelection(App& app) {
    auto snapshot = selectedSnapshot();
    if (!snapshot || !service_ || !view_ || snapshot->ref().kind != pv::ResourceKind::Template) return;
    pv::RequestedImportChoice request;
    request.decision = pv::ImportDecision::SetActive;
    request.activeBefore = view_->registry.active(pv::logicalResource(snapshot->ref()));
    choices_.clear();
    choices_[snapshot->ref()] = request;
    planService_ = service_.get();
    plan_ = service_->preview(pv::InlineResource{snapshot->canonicalBytes()}, view_->version,
                              view_->registry, choices_);
    hasPlan_ = true;
    planIsDefault_ = true;
    importPath_.clear();
    batch_.reset();
    if (!planReady()) {
        const std::string code = detail::firstCode(plan_.validation, "DEFAULT_SELECTION_REJECTED");
        logLine("[resource-manager] default preview ref=%s ok=0 code=%s pointer=%s",
                formatRef(snapshot->ref()).c_str(), code.c_str(), detail::firstPointer(plan_.validation).c_str());
        setStatus(Severity::Error, trf(key(K::PlanBlocked), {code}));
    } else {
        logLine("[resource-manager] default preview ref=%s ok=1 plan=%s", formatRef(snapshot->ref()).c_str(),
                plan_.id.c_str());
        setStatus(Severity::Ok, trf(key(K::PlanReady), {std::to_string(plan_.choices.size())}));
    }
}

// ---------------------------------------------------------------------------
// Durable commit (asynchronous)
// ---------------------------------------------------------------------------

inline void ResourceManager::startCommit(App& app) {
    (void)app;
    if (job_) {
        setStatus(Severity::Warning, tr(key(K::OperationBusy)));
        return;
    }
    if (!planReady()) {
        setStatus(Severity::Warning, tr(key(K::CommitDisabled)));
        return;
    }
#ifdef PV_NATIVE_STORAGE
    if (!libraryReady_ || !store_ || dataRoot_.empty()) {
        const std::uint64_t now = SDL_GetTicks();
        persist_.fail("NO_DURABLE_LIBRARY", "", now);
        setStatus(Severity::Error, trf(key(K::PersistFailed), {"NO_DURABLE_LIBRARY"}));
        logLine("[resource-manager] commit refused code=NO_DURABLE_LIBRARY dirty=%d", persist_.dirty ? 1 : 0);
        return;
    }
    // Durable replay first: a lost response or a retry after plan expiry must
    // return the recorded receipt instead of depending on a live pinned plan.
    // (T05 commitImport repeats this lookup under the store lock.)
    pv::OperationRequest request;
    request.key.scope = pv::LibraryIdentity{view_->version.dataRootId};
    request.key.id = "gui-import-" + plan_.id;
    request.command = pv::kLibraryCommitImportCommand;
    request.expectedRevision = plan_.expected.revision;
    request.planId = plan_.id;
    request.arguments = Json::object();
    {
        pv::ResourceIssues replayIssues;
        pv::LibraryStoreOptions replayOptions;
        replayOptions.recoveryValidation = validationOptions();
        replayOptions.builtins = builtins_;
        if (auto replayStore = pv::LibraryStore::open(dataRoot_, replayOptions, replayIssues)) {
            if (auto replay = replayStore->lookup(request.key, replayIssues)) {
                const auto digest = pv::libraryRequestDigest(request, replayIssues);
                if (digest && replay->requestDigest && *digest == *replay->requestDigest) {
                    const std::uint64_t now = SDL_GetTicks();
                    const pv::Revision current = view_->version.revision;
                    const bool fresh = replay->after && *replay->after == current;
                    persist_.begin(request.key.id, view_->version.dataRootId, current, now);
                    persist_.complete(true, fresh ? "" : "STALE_LIBRARY_STATE", fresh, current, now);
                    if (fresh) {
                        if (planService_) planService_->forget(plan_.id);
                        hasPlan_ = false;
                        batch_.reset();
                        choices_.clear();
                        setStatus(Severity::Ok, trf(key(K::PersistSucceeded),
                                                    {std::to_string(static_cast<unsigned long long>(current))}));
                    } else {
                        setStatus(Severity::Warning, trf(key(K::PersistStale), {"STALE_LIBRARY_STATE"}));
                    }
                    logLine("[resource-manager] commit replay op=%s state=recorded fresh=%d",
                            request.key.id.c_str(), fresh ? 1 : 0);
                    return;
                }
            }
        }
    }
    pv::ResourceIssues pinIssues;
    if (!planService_) planService_ = service_.get();
    batch_ = planService_->pin(plan_.id, pinIssues);
    if (!batch_) {
        const std::uint64_t now = SDL_GetTicks();
        const std::string code = detail::firstCode(pinIssues.report(), "PLAN_EXPIRED");
        persist_.fail(code, "", now);
        setStatus(Severity::Error, trf(key(K::PersistFailed), {code}));
        logLine("[resource-manager] commit pin failed code=%s dirty=1", code.c_str());
        return;
    }

    const std::uint64_t now = SDL_GetTicks();
    persist_.begin(request.key.id, view_->version.dataRootId, view_->version.revision, now);
    auto job = std::make_shared<CommitJob>();
    const std::filesystem::path root = dataRoot_;
    const pv::ResourceValidationOptions options = validationOptions();
    const std::vector<pv::ResourceSnapshot> builtins = builtins_;
    const pv::PinnedBatch batch = batch_;
    CommitJob* raw = job.get();
    try {
        job->future = std::async(std::launch::async, [raw, root, options, builtins, request, batch]() {
        pv::ValidationReport openReport;
        pv::ValidationReport commitReport;
        pv::ValidationReport readReport;
        bool opened = false;
        std::optional<pv::OperationReceipt> receipt;
        std::optional<pv::LibraryView> loaded;
        pv::ResourceIssues openIssues;
        pv::LibraryStoreOptions storeOptions;
        storeOptions.recoveryValidation = options;
        storeOptions.builtins = builtins;
        // A separate immutable store handle keeps the worker independent of the
        // App lifetime; the cross-process lock serializes publication.
        auto store = pv::LibraryStore::open(root, storeOptions, openIssues);
        openReport = openIssues.report();
        if (store) {
            opened = true;
            pv::ResourceIssues commitIssues;
            receipt = store->commitImport(request, batch, commitIssues);
            commitReport = commitIssues.report();
            pv::ResourceIssues readIssues;
            auto read = store->read(readIssues);
            readReport = readIssues.report();
            if (read) loaded = *read;
        }
            std::lock_guard<std::mutex> lock(raw->mutex);
            raw->opened = opened;
            raw->openIssues = std::move(openReport);
            raw->receipt = std::move(receipt);
            raw->commitIssues = std::move(commitReport);
            raw->readIssues = std::move(readReport);
            raw->view = std::move(loaded);
            raw->done.store(true);
        });
    } catch (const std::exception& error) {
        const std::uint64_t failedAt = SDL_GetTicks();
        persist_.fail("LIBRARY_WORKER_UNAVAILABLE", error.what(), failedAt);
        setStatus(Severity::Error, trf(key(K::PersistFailed), {"LIBRARY_WORKER_UNAVAILABLE"}));
        logLine("[resource-manager] commit worker failed code=LIBRARY_WORKER_UNAVAILABLE dirty=1");
        return;
    }
    job_ = job;
    logLine("[resource-manager] commit start op=%s plan=%s bound_root=%s bound_revision=%llu",
            request.key.id.c_str(), plan_.id.c_str(), view_->version.dataRootId.c_str(),
            static_cast<unsigned long long>(view_->version.revision));
#else
    const std::uint64_t now = SDL_GetTicks();
    persist_.fail("NO_DURABLE_LIBRARY", "", now);
    setStatus(Severity::Error, trf(key(K::PersistFailed), {"NO_DURABLE_LIBRARY"}));
    logLine("[resource-manager] commit refused code=NO_DURABLE_LIBRARY dirty=1");
#endif
}

inline void ResourceManager::pumpCommit(App& app) {
    (void)app;
    if (!job_) return;
    const std::uint64_t now = SDL_GetTicks();
    if (!job_->done.load()) {
        // Observable progress: the worker owns the durable write, and the page
        // keeps reporting the bound operation while it runs.
        if (!job_->progressLogged && now - persist_.startedMs >= 100) {
            job_->progressLogged = true;
            logLine("[resource-manager] commit progress waited_ms=%llu op=%s",
                    static_cast<unsigned long long>(now - persist_.startedMs), persist_.operationId.c_str());
        }
        return;
    }
    // Show the completion for a short minimum even when the commit was fast, so
    // the asynchronous state is visible instead of flashing past in one frame.
    if (persist_.running() && now - persist_.startedMs < 600) {
        if (!job_->progressLogged) {
            job_->progressLogged = true;
            logLine("[resource-manager] commit progress held_ms=%llu op=%s",
                    static_cast<unsigned long long>(now - persist_.startedMs), persist_.operationId.c_str());
        }
        return;
    }

    auto job = job_;
    job_.reset();
    std::lock_guard<std::mutex> lock(job->mutex);

    if (!job->opened) {
        const std::string code = detail::firstCode(job->openIssues, "LIBRARY_OPEN_FAILED");
        persist_.fail(code, detail::firstPointer(job->openIssues), now);
        setStatus(Severity::Error, trf(key(K::PersistFailed), {code}));
        logLine("[resource-manager] commit done state=open_failed code=%s dirty=1", code.c_str());
        return;
    }

    if (job->view) {
        view_ = *job->view;
        libraryReady_ = true;
        rebuildRows();
    }
    libraryReport_ = job->readIssues;

    pv::Revision revision = persist_.boundRevision;
    bool rootMatches = false;
    bool revisionMatches = false;
    if (job->view) {
        revision = job->view->version.revision;
        rootMatches = job->view->version.dataRootId == persist_.boundRootId;
    }

    if (!job->receipt) {
        const std::string code = detail::firstCode(job->commitIssues, "LIBRARY_COMMIT_UNKNOWN");
        persist_.fail(code, detail::firstPointer(job->commitIssues), now);
        setStatus(Severity::Error, trf(key(K::PersistFailed), {code}));
        logLine("[resource-manager] commit done state=unknown code=%s dirty=1", code.c_str());
        return;
    }

    const pv::CommitState state = job->receipt->state;
    const std::string stateName = detail::commitStateName(state);
    bool commitOk = false;
    std::string code;
    if (state == pv::CommitState::Committed || state == pv::CommitState::Unchanged) {
        commitOk = job->receipt->validation.ok();
        if (!commitOk) code = detail::firstCode(job->receipt->validation, "COMMIT_VALIDATION_FAILED");
        revisionMatches = job->view && job->receipt->after &&
                            *job->receipt->after == revision && revision >= persist_.boundRevision;
        if (commitOk && !(rootMatches && revisionMatches)) code = "STALE_LIBRARY_STATE";
    } else {
        code = detail::firstCode(job->receipt->validation, "LIBRARY_COMMIT_FAILED");
    }
    const bool fresh = rootMatches && revisionMatches;
    const bool accepted = persist_.complete(commitOk, code, fresh, revision, now);
    logLine("[resource-manager] commit done state=%s phase=%s dirty=%d revision=%llu root=%s detail=%s",
            stateName.c_str(),
            accepted ? "succeeded" : (commitOk ? "stale" : "failed"),
            persist_.dirty ? 1 : 0, static_cast<unsigned long long>(revision),
            rootMatches ? "matched" : "changed", code.c_str());

    if (accepted) {
        // The commit consumed the pinned batch; release the plan so repeated
        // imports cannot exhaust the service's plan cache.
        if (planService_) planService_->forget(plan_.id);
        setStatus(Severity::Ok,
                  trf(key(K::PersistSucceeded), {std::to_string(static_cast<unsigned long long>(revision))}));
        // The imported resource is now in the registry: select its resulting
        // exact ref and drop the preview.
        pv::DefinitionRef resulting;
        for (const auto& choice : plan_.choices)
            if (choice.resultingRef) resulting = *choice.resultingRef;
        hasPlan_ = false;
        batch_.reset();
        choices_.clear();
        if (resulting.kind != pv::ResourceKind::Invalid && view_) {
            selectedRef_ = resulting;
            hasSelected_ = view_->registry.exact(resulting) != nullptr;
            kind_ = static_cast<int>(resulting.kind == pv::ResourceKind::Template     ? 0
                                     : resulting.kind == pv::ResourceKind::Component ? 1
                                     : resulting.kind == pv::ResourceKind::CatalogBundle ? 2
                                                                                        : 3);
            rebuildRows();
        }
    } else if (commitOk) {
        setStatus(Severity::Warning, trf(key(K::PersistStale), {code}));
    } else {
        setStatus(Severity::Error, trf(key(K::PersistFailed), {code}));
    }
}

// ---------------------------------------------------------------------------
// Export and removal review
// ---------------------------------------------------------------------------

inline void ResourceManager::exportSelection(App& app) {
    (void)app;
    auto snapshot = selectedSnapshot();
    if (!snapshot) return;
    const pv::DefinitionRef ref = snapshot->ref();
    std::string bytes = snapshot->canonicalBytes();
    // A catalog export is verified by the T11 catalog layer (every closure row
    // still resolves, the emitted bytes revalidate to the same ref). Single
    // definitions have no closure; their exact immutable canonical bytes are
    // written. A generic single-resource export belongs to T14B.
    if (ref.kind == pv::ResourceKind::CatalogBundle) {
        if (!libraryReady_ || !view_) {
            setStatus(Severity::Error, trf(key(K::ExportFailed), {"NO_DURABLE_LIBRARY"}));
            logLine("[resource-manager] export refused code=NO_DURABLE_LIBRARY ref=%s", formatRef(ref).c_str());
            return;
        }
        pv::ResourceIssues issues;
        // A catalog's closure rows are frozen document projections: export
        // revalidates them with the same trusted switch the importer and store
        // recovery use, matching the MCP catalog export.
        auto out = pv::exportCatalog(*view_, ref, issues, trustedValidationOptions());
        if (!out.ok()) {
            const std::string code = detail::firstCode(out.validation, "CATALOG_EXPORT_REJECTED");
            setStatus(Severity::Error, trf(key(K::ExportFailed), {code}));
            logLine("[resource-manager] export refused code=%s pointer=%s ref=%s", code.c_str(),
                    detail::firstPointer(out.validation).c_str(), formatRef(ref).c_str());
            return;
        }
        bytes = out.bytes;
    }
    std::filesystem::path dir = dataRoot_.empty() ? (std::filesystem::current_path() / "pv-exports")
                                                  : (dataRoot_ / "exports");
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::string name = kindShortName(ref.kind) + "-" + ref.id + "-" + ref.contentHash.substr(0, 12) +
                             kindExtension(ref.kind);
    const std::filesystem::path path = dir / name;
    if (!writeTextFile(path.u8string(), bytes)) {
        setStatus(Severity::Error, trf(key(K::ExportFailed), {"WRITE_FAILED"}));
        logLine("[resource-manager] export failed code=WRITE_FAILED path=%s", path.u8string().c_str());
        return;
    }
    setStatus(Severity::Ok, trf(key(K::ExportDone), {path.u8string(), std::to_string(bytes.size())}));
    logLine("[resource-manager] export path=%s bytes=%zu kind=%s id=%s", path.u8string().c_str(), bytes.size(),
            kindShortName(ref.kind).c_str(), ref.id.c_str());
}

inline void ResourceManager::reviewRemoval(App& app) {
    auto snapshot = selectedSnapshot();
    if (!snapshot) return;
    const pv::DefinitionRef ref = snapshot->ref();
    const pv::RegistryEntry* entry = selectedEntry();
    if (entry && entry->origin == pv::ResourceOrigin::Builtin) {
        setStatus(Severity::Warning, tr(key(K::BuiltinProtected)));
        logLine("[resource-manager] removal blocked code=BUILTIN_PROTECTED ref=%s", formatRef(ref).c_str());
        return;
    }
    hasRemoval_ = false;
    if (ref.kind != pv::ResourceKind::CatalogBundle || !libraryReady_ || !view_) {
        setStatus(Severity::Info, trf(key(K::RemovalUnavailable), {"STORE_REMOVAL_UNAVAILABLE"}));
        logLine("[resource-manager] removal blocked code=STORE_REMOVAL_UNAVAILABLE ref=%s", formatRef(ref).c_str());
        return;
    }
    std::set<pv::DefinitionRef> documentRefs;
    for (const auto& part : app.doc.parts)
        if (part.definition) documentRefs.insert(part.definition->ref());
    std::vector<pv::DefinitionRef> refs(documentRefs.begin(), documentRefs.end());
    pv::ResourceIssues issues;
    removal_ = pv::planCatalogUninstall(*view_, ref, refs, issues);
    hasRemoval_ = true;
    const std::string planCode = removal_.validation.ok() ? "OK" : detail::firstCode(removal_.validation, "UNINSTALL_PLAN");
    logLine("[resource-manager] removal plan ref=%s removable=%zu retained=%zu code=%s",
            formatRef(ref).c_str(), removal_.removable.size(), removal_.retained.size(), planCode.c_str());
#ifdef PV_NATIVE_STORAGE
    if (store_ && removal_.ok()) {
        // T05's public API has no removal commit; this returns the typed blocker
        // with zero writes so the GUI can show why nothing was deleted.
        auto outcome = pv::commitCatalogUninstall(*store_, removal_, "gui-uninstall-review");
        const std::string code = detail::firstCode(outcome.validation, "UNINSTALL_REQUIRES_STORE_REMOVAL");
        logLine("[resource-manager] removal review code=%s performed=%d", code.c_str(),
                outcome.performed ? 1 : 0);
        setStatus(Severity::Warning, trf(key(K::RemovalUnavailable), {code}));
        return;
    }
#endif
    setStatus(removal_.ok() ? Severity::Ok : Severity::Error,
              removal_.ok() ? trf(key(K::RemovalPlan), {std::to_string(removal_.removable.size()),
                                                        std::to_string(removal_.retained.size())})
                            : trf(key(K::RemovalUnavailable),
                                  {detail::firstCode(removal_.validation, "UNINSTALL_PLAN_INVALID")}));
}

// ---------------------------------------------------------------------------
// Assembly capture and insertion
// ---------------------------------------------------------------------------

inline void ResourceManager::captureSelection(App& app) {
    pv::AssemblySelection selection;
    selection.parts.assign(app.selParts.begin(), app.selParts.end());
    selection.wires.assign(app.selWires.begin(), app.selWires.end());
    selection.notes.assign(app.selNotes.begin(), app.selNotes.end());
    selection.annotations.assign(app.selAnnos.begin(), app.selAnnos.end());

    pv::AssemblyCaptureOptions options;
    options.bundleId = assemblyId_;
    options.bundleName = assemblyName_;
    options.bundleVersion = assemblyVersion_;
    options.supportPolicy = supportPolicy_ == 1   ? pv::AssemblySupportPolicy::RequireExplicit
                            : supportPolicy_ == 2 ? pv::AssemblySupportPolicy::IncludeAll
                                                  : pv::AssemblySupportPolicy::IncludeRequired;
    options.acceptedSupportParts = acceptedSupport_;
    options.preserveGlobalNamedNets = preserveGlobalNets_;

    pv::ResourceIssues issues;
    captured_ = pv::captureAssemblySelection(app.doc, selection, options, capture_, issues);
    captureReport_ = issues.report();
    hasInsert_ = false;
    insertApplied_ = false;
    if (captured_) {
        captureCode_.clear();
        setStatus(Severity::Ok, trf(key(K::CaptureOk),
                                    {std::to_string(capture_.summary.parts), std::to_string(capture_.summary.wires),
                                     std::to_string(capture_.summary.ports)}));
        logLine("[resource-manager] capture ok=1 parts=%d wires=%d support_required=%d support_included=%d "
                "ports=%d boundary=%zu",
                capture_.summary.parts, capture_.summary.wires, capture_.summary.supportRequired,
                capture_.summary.supportIncluded, capture_.summary.ports, capture_.boundary.size());
    } else {
        captureCode_ = detail::firstCode(captureReport_, "ASSEMBLY_CAPTURE_REJECTED");
        setStatus(Severity::Error, trf(key(K::CaptureBlocked), {captureCode_}));
        logLine("[resource-manager] capture ok=0 code=%s pointer=%s support_required=%d",
                captureCode_.c_str(), detail::firstPointer(captureReport_).c_str(),
                capture_.summary.supportRequired);
    }
}

inline void ResourceManager::saveCapture(App& app) {
    (void)app;
    if (!captured_ || capture_.canonical.empty()) {
        setStatus(Severity::Warning, tr(key(K::NoBundle)));
        return;
    }
    if (dataRoot_.empty()) {
        setStatus(Severity::Warning, tr(key(K::NoStore)));
        logLine("[resource-manager] capture save refused code=NO_DURABLE_LIBRARY");
        return;
    }
    std::filesystem::path dir = dataRoot_ / "imports";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::string name =
        "assembly-" + capture_.ref.id + "-" + capture_.ref.contentHash.substr(0, 12) + ".pvbundle";
    const std::filesystem::path path = dir / name;
    if (!writeTextFile(path.u8string(), capture_.canonical)) {
        setStatus(Severity::Error, trf(key(K::ExportFailed), {"WRITE_FAILED"}));
        logLine("[resource-manager] capture save failed code=WRITE_FAILED path=%s", path.u8string().c_str());
        return;
    }
    scanFiles(app);
    setStatus(Severity::Ok, trf(key(K::ExportDone), {path.u8string(), std::to_string(capture_.canonical.size())}));
    logLine("[resource-manager] capture save path=%s bytes=%zu ref=%s", path.u8string().c_str(),
            capture_.canonical.size(), formatRef(capture_.ref).c_str());
}

inline void ResourceManager::previewInsert(App& app, bool apply) {
    if (!captured_ || capture_.bundle.isNull()) {
        setStatus(Severity::Warning, tr(key(K::NoBundle)));
        return;
    }
    Json arguments = Json::object();
    arguments.set("bundle", capture_.bundle);
    // One host anchor for every view keeps the three views aligned to the same
    // host world position; T12 applies it as the per-view translation.
    Json views = Json::object();
    Json anchor = Json::array();
    anchor.push(static_cast<double>(anchorX_));
    anchor.push(static_cast<double>(anchorY_));
    for (int view = 0; view < NUM_VIEWS; ++view) {
        Json pose = Json::object();
        pose.set("anchor", anchor);
        pose.set("rotation", rotation_);
        pose.set("flip", flip_);
        views.set(viewKey(view), pose);
    }
    arguments.set("views", views);
    arguments.set("global_named_nets", preserveGlobalNets_ ? "keep" : "isolate");
    arguments.set("preview", !apply);
    arguments.set("apply", apply);

    const std::size_t undoBefore = app.undoStack.size();
    pv::AssemblyInsertResult result;
    pv::AssemblyCommandResult commandResult;
    if (apply) app.beginEdit();
    const bool ok = pv::runAssemblyInsert(app.doc, arguments, result, commandResult);
    if (apply) app.endEdit();
    insert_ = result;
    insertReport_ = commandResult.validation;
    hasInsert_ = true;
    insertApplied_ = apply && ok && result.applied;
    if (ok) {
        if (apply) {
            setStatus(Severity::Ok, trf(key(K::InsertApplied),
                                        {std::to_string(result.objects.size()),
                                         std::to_string(static_cast<unsigned long long>(result.after))}));
        } else {
            setStatus(Severity::Ok, trf(key(K::InsertPreview),
                                        {std::to_string(result.objects.size()),
                                         std::to_string(result.portBindings.size()),
                                         tr(result.partitionMatched ? key(K::PartitionMatched)
                                                                    : key(K::PartitionMismatch))}));
        }
        if (apply) {
            app.clearSelection();
            app.ensureConn();
        }
    } else {
        const std::string code = commandResult.code.empty()
                                     ? detail::firstCode(insertReport_, "ASSEMBLY_INSERT_REJECTED")
                                     : commandResult.code;
        setStatus(Severity::Error, trf(key(K::InsertBlocked), {code}));
    }
    logLine("[resource-manager] insert apply=%d ok=%d code=%s pointer=%s objects=%zu ports=%zu applied=%d "
            "undo=%zu revision=%llu->%llu partition=%d message=%s",
            apply ? 1 : 0, ok ? 1 : 0, commandResult.code.c_str(),
            detail::firstPointer(insertReport_).c_str(), result.objects.size(),
            result.portBindings.size(), result.applied ? 1 : 0, app.undoStack.size(),
            static_cast<unsigned long long>(result.before), static_cast<unsigned long long>(result.after),
            result.partitionMatched ? 1 : 0, detail::firstMessage(insertReport_).c_str());
    (void)undoBefore;
}

inline float ResourceManager::selectionAnchorX(App& app) const {
    bool any = false;
    Rect bounds;
    for (int id : app.selParts) {
        const PartInst* part = app.doc.part(id);
        if (!part) continue;
        const Rect box = part->worldBounds(app.view);
        bounds = any ? bounds.united(box) : box;
        any = true;
    }
    return any ? bounds.center().x : anchorX_;
}

inline float ResourceManager::selectionAnchorY(App& app) const {
    bool any = false;
    Rect bounds;
    for (int id : app.selParts) {
        const PartInst* part = app.doc.part(id);
        if (!part) continue;
        const Rect box = part->worldBounds(app.view);
        bounds = any ? bounds.united(box) : box;
        any = true;
    }
    return any ? bounds.center().y : anchorY_;
}

// ===========================================================================
// Drawing
// ===========================================================================

inline void ResourceManager::draw(App& app, Rect body) {
    if (app_ != &app) bind(app);
    ensureLibrary(app);
    pumpCommit(app);
    applyPendingResolve();

    Rect content, footer;
    drawTabs(app, body, content, footer);
    if (mode_ == Mode::Resources) drawResources(app, content);
    else drawAssemblies(app, content);
    drawFooter(app, footer);
}

inline void ResourceManager::drawTabs(App& app, Rect body, Rect& content, Rect& footer) {
    UI& ui = app.ui;
    const float s = ui.s;
    const float tabH = 34 * s;
    const float width = std::min(190 * s, body.w * 0.28f);
    if (ui.button("rm-tab-resources", Rect(body.x, body.y, width, tabH), tr(key(K::TabResources)), BTN_TAB,
                  mode_ == Mode::Resources)) {
        if (mode_ != Mode::Resources) logLine("[resource-manager] page=resources");
        mode_ = Mode::Resources;
    }
    if (ui.button("rm-tab-assemblies", Rect(body.x + width + 6 * s, body.y, width, tabH),
                  tr(key(K::TabAssemblies)), BTN_TAB, mode_ == Mode::Assemblies)) {
        if (mode_ != Mode::Assemblies) logLine("[resource-manager] page=assemblies");
        mode_ = Mode::Assemblies;
    }
    // Library identity is part of every report; showing it here keeps the page
    // honest about which exact store the numbers come from.
    if (view_ && !libraryReady_) {
        ui.g->text({body.r(), body.y + tabH / 2},
                   ui.g->ellipsize(tr(key(K::PersistNoStore)), 11.5f * s, body.w * 0.40f), 11.5f * s,
                   ui.th.textDim, 2);
    } else if (view_) {
        const std::string root = view_->version.dataRootId.size() > 16
                                     ? view_->version.dataRootId.substr(0, 16) + "…"
                                     : view_->version.dataRootId;
        const std::string label =
            trf(key(K::LibraryRoot), {root}) + "  ·  " +
            trf(key(K::LibraryRevision), {std::to_string(static_cast<unsigned long long>(view_->version.revision))});
        ui.g->text({body.r(), body.y + tabH / 2}, ui.g->ellipsize(label, 11.5f * s, body.w * 0.34f), 11.5f * s,
                   ui.th.textDim, 2);
    }
    footer = Rect(body.x, body.b() - 62 * s, body.w, 62 * s);
    const float top = body.y + tabH + 10 * s;
    content = Rect(body.x, top, body.w, std::max(60 * s, footer.y - top - 6 * s));
}

inline void ResourceManager::drawResources(App& app, Rect area) {
    UI& ui = app.ui;
    const float s = ui.s;
    const float gap = 10 * s;
    const float leftW = std::clamp(area.w * 0.38f, 230 * s, 420 * s);
    const Rect left(area.x, area.y, leftW, area.h);
    const Rect right(area.x + leftW + gap, area.y, area.w - leftW - gap, area.h);

    // Kind selector: one combo keeps the four kinds readable in both languages.
    std::string kindValue = std::to_string(kind_);
    const std::vector<std::string> kindOptions = {"0", "1", "2", "3"};
    if (ui.comboField("rm-kind", Rect(left.x, left.y, left.w, 32 * s), kindValue, kindOptions, false,
                      [](const std::string& value) {
                          return std::string(tr(kindKey(std::atoi(value.c_str()))));
                      })) {
        const int next = std::atoi(kindValue.c_str());
        if (next != kind_) {
            kind_ = next;
            rebuildRows();
            hasSelected_ = false;
            hasRemoval_ = false;
            setStatus(Severity::Info, trf(key(K::LibraryCount), {std::to_string(rows_.size())}));
            logLine("[resource-manager] kind=%s rows=%zu", kindShortName(kindAt(kind_)).c_str(), rows_.size());
        }
    }

    const float listTop = left.y + 40 * s;
    const float importH = std::clamp(left.h * 0.34f, 120 * s, 260 * s);
    const Rect listArea(left.x, listTop, left.w, left.h - (listTop - left.y) - importH - gap);
    const Rect importArea(left.x, listArea.b() + gap, left.w, importH);
    drawResourceList(app, listArea);
    drawImportList(app, importArea);
    drawPreview(app, right);
}

inline void ResourceManager::drawResourceList(App& app, Rect area) {
    UI& ui = app.ui;
    const float s = ui.s;
    auto& th = ui.th;
    ui.g->text({area.x, area.y + 10 * s},
               trf(key(K::LibraryCount), {std::to_string(rows_.size())}), 12 * s, th.textDim, 0);
    const Rect list(area.x, area.y + 24 * s, area.w, area.h - 24 * s);
    if (rows_.empty()) {
        ui.wrappedText(Rect(list.x, list.y + 4 * s, list.w, 0), tr(key(K::Empty)), th.textDim, 12 * s);
        return;
    }
    const float rowH = 46 * s;
    const float contentH = std::max(list.h, rowH * static_cast<float>(rows_.size()) + 4 * s);
    const float oy = ui.beginScroll("rm-list", list, contentH);
    float y = list.y + oy + 2 * s;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        const pv::DefinitionRef ref = rows_[i];
        const bool selected = hasSelected_ && ref == selectedRef_;
        const Rect row(list.x, y, list.w, rowH - 4 * s);
        const bool clicked = ui.button("rm-row-" + std::to_string(i), row, "", BTN_FLAT, selected);
        const pv::RegistryEntry* entry = nullptr;
        auto it = view_->registry.entries().find(ref);
        if (it != view_->registry.entries().end()) entry = &it->second;
        auto activeRef = view_->registry.active(pv::logicalResource(ref));
        const bool active = activeRef && *activeRef == ref;
        const bool conflicted = view_->registry.conflicted(pv::logicalResource(ref));
        std::string title = ref.id;
        if (ref.variant != "default") title += "  [" + ref.variant + "]";
        ui.g->text({row.x + 10 * s, row.y + 13 * s}, ui.g->ellipsize(title, 13 * s, row.w - 34 * s), 13 * s,
                   th.text, 0);
        std::string sub = entry ? std::string(tr(originKey(entry->origin))) : std::string(tr(key(K::OriginUser)));
        sub += "  ·  " + shortHash(ref.contentHash);
        if (conflicted) sub += "  ·  !";
        ui.g->text({row.x + 10 * s, row.y + 30 * s}, ui.g->ellipsize(sub, 11 * s, row.w - 34 * s), 11 * s,
                   conflicted ? th.danger : th.textDim, 0);
        if (active) ui.g->text({row.r() - 9 * s, row.y + 13 * s}, "*", 15 * s, th.accent, 2);
        if (clicked) {
            selectedRef_ = ref;
            hasSelected_ = true;
            hasRemoval_ = false;
            logLine("[resource-manager] select ref=%s", formatRef(ref).c_str());
        }
        y += rowH;
    }
    ui.endScroll();
}

inline void ResourceManager::drawImportList(App& app, Rect area) {
    UI& ui = app.ui;
    const float s = ui.s;
    auto& th = ui.th;
    const float headH = 24 * s;
    ui.g->text({area.x, area.y + 10 * s}, tr(key(K::ImportTitle)), 12 * s, th.textDim, 0);
    if (ui.button("rm-rescan", Rect(area.r() - 74 * s, area.y, 74 * s, 22 * s), tr(key(K::Rescan)), BTN_NORMAL))
        scanFiles(app);
    float top = area.y + headH;
    if (!libraryReady_) {
        const float h = ui.wrappedText(Rect(area.x, top, area.w, 0), tr(key(K::NoStore)), th.textDim, 11.5f * s);
        top += h + 4 * s;
    } else {
        const std::string folder = importPath_.empty() ? std::string() : std::string();
        (void)folder;
    }
    const Rect list(area.x, top, area.w, area.b() - top);
    if (files_.empty()) {
        ui.wrappedText(Rect(list.x, list.y + 2 * s, list.w, 0), tr(key(K::ImportNone)), th.textDim, 11.5f * s);
        return;
    }
    const float rowH = 28 * s;
    const float contentH = std::max(list.h, rowH * static_cast<float>(files_.size()) + 4 * s);
    const float oy = ui.beginScroll("rm-files", list, contentH);
    float y = list.y + oy + 2 * s;
    for (std::size_t i = 0; i < files_.size(); ++i) {
        const Rect row(list.x, y, list.w, rowH - 3 * s);
        const bool selected = !importPath_.empty() && files_[i].u8string() == importPath_;
        const bool clicked = ui.button("rm-file-" + std::to_string(i), row, "", BTN_FLAT, selected);
        const std::string name = files_[i].filename().u8string();
        ui.g->text({row.x + 8 * s, row.center().y}, ui.g->ellipsize(name, 12 * s, row.w - 12 * s), 12 * s,
                   th.text, 0);
        if (clicked) {
            logLine("[resource-manager] import file=%s", name.c_str());
            previewFile(app, files_[i]);
        }
        y += rowH;
    }
    ui.endScroll();
}

inline void ResourceManager::drawPreview(App& app, Rect area) {
    UI& ui = app.ui;
    const float s = ui.s;
    auto& th = ui.th;

    auto snapshot = selectedSnapshot();
    const bool planMode = hasPlan_;
    float contentH = area.h;
    if (planMode) {
        contentH = (10 + static_cast<float>(plan_.choices.size()) * 5 + 8) * 22 * s;
        contentH += 40 * s;  // commit row
    } else if (snapshot) {
        std::size_t jsonLines = 0;
        const std::string dump = snapshot->projection().dump(1);
        for (char c : dump)
            if (c == '\n' && ++jsonLines >= 240) break;
        contentH = 300 * s + static_cast<float>(jsonLines) * 13 * s;
        if (hasRemoval_)
            contentH += static_cast<float>(removal_.removable.size() + removal_.retained.size()) * 20 * s + 40 * s;
    } else {
        contentH = area.h;
    }
    contentH = std::max(contentH, area.h);
    const float oy = ui.beginScroll("rm-preview", area, contentH);
    float y = area.y + oy + 2 * s;

    auto text = [&](const std::string& value, std::uint32_t color, float px, float height) {
        ui.g->text({area.x, y + height * 0.5f}, ui.g->ellipsize(value, px, area.w - 6 * s), px, color, 0);
        y += height;
    };
    auto heading = [&](const std::string& value) {
        y += 4 * s;
        ui.g->text({area.x, y + 8 * s}, value, 11.5f * s, th.textDim, 0);
        y += 24 * s;
    };

    if (planMode) {
        heading(tr(key(K::PlanTitle)));
        const std::string source = planIsDefault_ ? std::string(tr(key(K::SetDefault)))
                                                  : (importPath_.empty() ? std::string("-") : importPath_);
        text(tr(key(K::PreviewSource)) + ": " + source, th.text, 12 * s, 20 * s);
        text(tr(key(K::PlanId)) + ": " + (plan_.id.empty() ? std::string("-") : shortHash(plan_.id)), th.textDim,
             11.5f * s, 18 * s);
        text(tr(key(K::ExpectedRevision)) + ": " +
                 std::to_string(static_cast<unsigned long long>(plan_.expected.revision)),
             th.textDim, 11.5f * s, 18 * s);
        text(tr(key(K::Closure)) + ": " + std::to_string(plan_.dependencyClosure.size()), th.textDim, 11.5f * s,
             18 * s);
        if (!plan_.validation.ok())
            text(trf(key(K::PlanBlocked), {detail::firstCode(plan_.validation, "IMPORT_REJECTED")}), th.danger,
                 12 * s, 20 * s);
        else
            text(trf(key(K::PlanReady), {std::to_string(plan_.choices.size())}), th.ok, 12 * s, 20 * s);

        // Conflicts need an explicit exact-ref decision; the GUI only forwards
        // the decision to T04's planner and re-previews.
        bool anyConflict = false;
        for (const auto& choice : plan_.choices) {
            const bool unresolved = choice.decision == pv::ImportDecision::Reject;
            const bool conflicted = view_ && view_->registry.conflicted(pv::logicalResource(choice.incoming));
            if (!unresolved && !conflicted) continue;
            if (!anyConflict) {
                anyConflict = true;
                heading(tr(key(K::Conflicts)));
            }
            text(formatRef(choice.incoming), th.text, 12 * s, 20 * s);
            const std::string decision = tr(detail::decisionKey(choice.decision));
            text(std::string("  ") + tr(key(K::PlanReview)) + ": " + decision,
                 choice.decision == pv::ImportDecision::Reject ? th.danger : th.textDim, 11.5f * s, 16 * s);
            const float bw = std::min(108 * s, (area.w - 2 * 6 * s) / 3);
            const Rect row(area.x, y, area.w, 28 * s);
            if (ui.button("rm-keep", Rect(row.x, row.y, bw, 26 * s), tr(key(K::ChoiceKeep)), BTN_NORMAL))
                resolveConflict(choice, pv::ImportDecision::KeepExisting);
            if (ui.button("rm-copy", Rect(row.x + bw + 6 * s, row.y, bw, 26 * s), tr(key(K::ChoiceCopy)),
                          BTN_NORMAL))
                resolveConflict(choice, pv::ImportDecision::CopyAsNewId);
            if (ui.button("rm-active", Rect(row.x + 2 * (bw + 6 * s), row.y, bw, 26 * s),
                          tr(key(K::ChoiceActive)), BTN_NORMAL))
                resolveConflict(choice, pv::ImportDecision::SetActive);
            y += 32 * s;
        }
        y += 4 * s;
        heading(tr(key(K::IssuesTitle)) + " (" + std::to_string(plan_.validation.totalIssues) + ")");
        drawReport(app, plan_.validation, y, Rect(area.x, y, area.w, 0), 8);
        y += 6 * s;

        const bool enabled = planReady() && !persist_.running();
        if (ui.button("rm-commit", Rect(area.x, y, area.w, 34 * s), tr(key(K::Commit)),
                      enabled ? BTN_PRIMARY : BTN_NORMAL, false, enabled))
            startCommit(app);
        y += 38 * s;
        if (!planReady())
            text(tr(key(K::CommitDisabled)), th.textDim, 11.5f * s, 18 * s);
        else if (persist_.running())
            text(tr(key(K::OperationBusy)), th.accent, 11.5f * s, 18 * s);
    } else if (snapshot) {
        heading(tr(key(K::PreviewTitle)));
        text(tr(key(K::PreviewId)) + ": " + snapshot->ref().id, th.text, 13 * s, 22 * s);
        text(tr(key(K::PreviewVariant)) + ": " + snapshot->ref().variant, th.textDim, 12 * s, 20 * s);
        text(tr(key(K::PreviewHash)) + ": " + shortHash(snapshot->ref().contentHash), th.textDim, 12 * s,
             20 * s);
        const pv::RegistryEntry* entry = selectedEntry();
        text(tr(key(K::PreviewOrigin)) + ": " + (entry ? tr(originKey(entry->origin)) : std::string("-")),
             th.textDim, 12 * s, 20 * s);
        if (selectedIsActive())
            text(tr(key(K::ActiveDefault)), th.accent, 12 * s, 20 * s);
        if (view_ && (snapshot->ref().kind == pv::ResourceKind::CatalogBundle ||
                      snapshot->ref().kind == pv::ResourceKind::AssemblyBundle)) {
            auto deps = view_->bundleDependencies.find(snapshot->ref());
            if (deps != view_->bundleDependencies.end())
                text(tr(key(K::PreviewDependencies)) + ": " + std::to_string(deps->second.size()), th.textDim,
                     12 * s, 20 * s);
        }
        y += 6 * s;
        const float bw = (area.w - 2 * 6 * s) / 3;
        // Only a template kind has a "default" meaning; catalog/assembly kinds
        // have no palette selection to promote.
        const bool canDefault = snapshot->ref().kind == pv::ResourceKind::Template;
        if (ui.button("rm-default", Rect(area.x, y, bw, 32 * s), tr(key(K::SetDefault)), BTN_NORMAL,
                      false, libraryReady_ && canDefault))
            previewDefaultSelection(app);
        if (ui.button("rm-export", Rect(area.x + bw + 6 * s, y, bw, 32 * s), tr(key(K::Export)), BTN_NORMAL))
            exportSelection(app);
        if (ui.button("rm-remove", Rect(area.x + 2 * (bw + 6 * s), y, bw, 32 * s), tr(key(K::CheckRemoval)),
                      BTN_NORMAL))
            reviewRemoval(app);
        y += 38 * s;

        if (hasRemoval_) {
            heading(trf(key(K::RemovalPlan),
                        {std::to_string(removal_.removable.size()), std::to_string(removal_.retained.size())}));
            for (const auto& ref : removal_.removable)
                text(tr(key(K::Removable)) + ": " + formatRef(ref), th.ok, 11.5f * s, 18 * s);
            for (const auto& retained : removal_.retained) {
                std::string row = tr(key(K::Retained)) + ": " + formatRef(retained.ref) + "  (" +
                                  pv::catalogRetainReasonName(retained.reason) + ")";
                text(row, th.textDim, 11.5f * s, 18 * s);
            }
            drawReport(app, removal_.validation, y, Rect(area.x, y, area.w, 0), 6);
            y += 4 * s;
        }

        heading(tr(key(K::PreviewJson)));
        const std::string dump = snapshot->projection().dump(1);
        const float lineH = 13 * s;
        std::size_t drawn = 0;
        std::string line;
        for (char c : dump) {
            if (c == '\n') {
                ui.g->text({area.x, y + lineH * 0.5f}, ui.g->ellipsize(line, 10.5f * s, area.w - 6 * s),
                           10.5f * s, th.textDim, 0, FONT_MONO);
                y += lineH;
                line.clear();
                if (++drawn >= 240) break;
            } else {
                line.push_back(c);
            }
        }
        if (!line.empty()) {
            ui.g->text({area.x, y + lineH * 0.5f}, ui.g->ellipsize(line, 10.5f * s, area.w - 6 * s),
                       10.5f * s, th.textDim, 0, FONT_MONO);
            y += lineH;
        }
    } else {
        ui.wrappedText(Rect(area.x, area.y + 8 * s, area.w, 0), tr(key(K::PreviewNone)), th.textDim, 13 * s);
    }
    ui.endScroll();
}

inline void ResourceManager::drawReport(App& app, const pv::ValidationReport& report, float& y, Rect area,
                                        int maxRows) {
    UI& ui = app.ui;
    const float s = ui.s;
    auto& th = ui.th;
    // The shared structured report, exactly what the command layer serializes for
    // MCP: code, severity, JSON pointer, message.
    const Json page = pv::validationReportJson(report, maxRows);
    const Json& rows = page["issues"];
    if (rows.size() == 0) {
        ui.g->text({area.x, y + 8 * s}, tr(key(K::NoIssues)), 11.5f * s, th.textDim, 0);
        y += 20 * s;
        return;
    }
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const Json& row = rows[i];
        const std::string severity = row["severity"].str();
        const std::uint32_t color =
            severity == "error" ? th.danger : severity == "warning" ? th.accent : th.textDim;
        const char* severityKey = severity == "error"   ? key(K::SeverityError)
                                  : severity == "warning" ? key(K::SeverityWarning)
                                                          : key(K::SeverityInfo);
        std::string line = std::string(tr(severityKey)) + ": " + row["code"].str();
        const std::string pointer = row["pointer"].str();
        if (!pointer.empty()) line += "  " + pointer;
        ui.g->text({area.x, y + 8 * s}, ui.g->ellipsize(line, 11 * s, area.w), 11 * s, color, 0, FONT_MONO);
        y += 18 * s;
    }
    const double total = page["total_issues"].num();
    if (total > static_cast<double>(rows.size())) {
        ui.g->text({area.x, y + 8 * s},
                   trf(key(K::IssueMore),
                       {std::to_string(static_cast<long long>(total) - static_cast<long long>(rows.size()))}),
                   11 * s, th.textDim, 0);
        y += 18 * s;
    }
}

inline void ResourceManager::drawAssemblies(App& app, Rect area) {
    UI& ui = app.ui;
    const float s = ui.s;
    auto& th = ui.th;

    float contentH = 20 * s;
    contentH += 30 * s + 22 * s + 22 * s;  // heading, counts, hint
    contentH += 54 * s;                    // bundle identity fields
    contentH += 62 * s;                    // support label + policy + preserve
    contentH += 46 * s;                    // capture button
    contentH += 44 * s;                    // capture status
    contentH += 24 * s + static_cast<float>(capture_.support.size()) * 36 * s;
    contentH += 24 * s + static_cast<float>(capture_.boundary.size()) * 20 * s;
    contentH += 24 * s + 40 * s + 36 * s + 54 * s;  // anchor heading, fields, buttons, rotation label+row
    contentH += 46 * s;                             // insert buttons
    contentH += 44 * s;                             // insert status
    contentH += 24 * s + static_cast<float>(insert_.hostContacts.size()) * 20 * s;
    contentH += 24 * s + 8 * 20 * s;
    contentH = std::max(contentH, area.h);

    const float oy = ui.beginScroll("rm-assembly", area, contentH);
    float y = area.y + oy + 2 * s;
    auto heading = [&](const std::string& value) {
        y += 4 * s;
        ui.g->text({area.x, y + 8 * s}, value, 11.5f * s, th.textDim, 0);
        y += 24 * s;
    };
    auto text = [&](const std::string& value, std::uint32_t color, float px, float height) {
        ui.g->text({area.x, y + height * 0.5f}, ui.g->ellipsize(value, px, area.w - 6 * s), px, color, 0);
        y += height;
    };

    heading(tr(key(K::AssemblySelection)));
    text(trf(key(K::AssemblyCounts),
             {std::to_string(app.selParts.size()), std::to_string(app.selWires.size()),
              std::to_string(app.selNotes.size()), std::to_string(app.selAnnos.size())}),
         th.text, 12.5f * s, 22 * s);
    if (app.selParts.empty() && app.selWires.empty())
        text(tr(key(K::AssemblyNone)), th.textDim, 11.5f * s, 20 * s);
    else
        text(tr(key(K::SelectionHint)), th.textDim, 11.5f * s, 20 * s);

    // bundle identity
    const float fieldW = (area.w - 2 * 8 * s) / 3;
    ui.g->text({area.x, y + 8 * s}, tr(key(K::BundleId)), 11 * s, th.textDim, 0);
    ui.g->text({area.x + fieldW + 8 * s, y + 8 * s}, tr(key(K::BundleName)), 11 * s, th.textDim, 0);
    ui.g->text({area.x + 2 * (fieldW + 8 * s), y + 8 * s}, tr(key(K::BundleVersion)), 11 * s, th.textDim, 0);
    y += 18 * s;
    ui.textField("rm-bundle-id", Rect(area.x, y, fieldW, 32 * s), assemblyId_, "");
    ui.textField("rm-bundle-name", Rect(area.x + fieldW + 8 * s, y, fieldW, 32 * s), assemblyName_, "");
    ui.textField("rm-bundle-version", Rect(area.x + 2 * (fieldW + 8 * s), y, fieldW, 32 * s), assemblyVersion_,
                 "");
    y += 40 * s;

    // support policy + global names
    ui.g->text({area.x, y + 8 * s}, tr(key(K::SupportPolicy)), 11 * s, th.textDim, 0);
    y += 18 * s;
    std::string policyValue = std::to_string(supportPolicy_);
    const std::vector<std::string> policyOptions = {"0", "1", "2"};
    if (ui.comboField("rm-support", Rect(area.x, y, std::min(300 * s, area.w * 0.55f), 32 * s), policyValue,
                      policyOptions, false, [](const std::string& value) {
                          const int index = std::atoi(value.c_str());
                          return std::string(tr(key(index == 1   ? K::SupportRequireExplicit
                                                    : index == 2 ? K::SupportIncludeAll
                                                                 : K::SupportIncludeRequired)));
                      })) {
        supportPolicy_ = std::atoi(policyValue.c_str());
    }
    if (ui.checkbox("rm-preserve-global", Rect(area.x + std::min(300 * s, area.w * 0.55f) + 14 * s, y,
                                               area.w - std::min(300 * s, area.w * 0.55f) - 20 * s, 32 * s),
                    tr(key(K::PreserveGlobal)), preserveGlobalNets_)) {
        // the value is edited in place; nothing else to do
    }
    y += 42 * s;

    const float captureW = std::min(260 * s, area.w * 0.34f);
    if (ui.button("rm-capture", Rect(area.x, y, captureW, 34 * s), tr(key(K::Capture)), BTN_PRIMARY))
        captureSelection(app);
    if (ui.button("rm-save-capture", Rect(area.x + captureW + 10 * s, y,
                                          std::min(240 * s, area.w * 0.34f), 34 * s),
                  tr(key(K::SaveCapture)), BTN_NORMAL, false, captured_))
        saveCapture(app);
    y += 42 * s;
    if (captured_) {
        text(trf(key(K::CaptureOk),
                 {std::to_string(capture_.summary.parts), std::to_string(capture_.summary.wires),
                  std::to_string(capture_.summary.ports)}),
             th.ok, 12 * s, 20 * s);
        if (!capture_.support.empty() || !capture_.boundary.empty())
            text(trf(key(K::Closure), {std::to_string(capture_.summary.scopes)}), th.textDim, 11.5f * s, 20 * s);
    } else if (!captureCode_.empty()) {
        text(trf(key(K::CaptureBlocked), {captureCode_}), th.danger, 12 * s, 20 * s);
        text(detail::firstPointer(captureReport_), th.textDim, 11 * s, 18 * s);
    } else {
        text(tr(key(K::NoBundle)), th.textDim, 11.5f * s, 20 * s);
    }

    heading(tr(key(K::SupportList)));
    if (capture_.support.empty()) {
        text(tr(key(K::NoIssues)), th.textDim, 11.5f * s, 20 * s);
    } else {
        for (const auto& item : capture_.support) {
            std::string label = item.label.empty() ? item.localId : item.label;
            if (!item.type.empty()) label += "  " + item.type;
            label += std::string("  [") +
                     tr(item.required ? key(K::SupportRequired) : key(K::SupportOptional)) + "]";
            const float rowH = 32 * s;
            const float acceptW = 92 * s;
            ui.g->text({area.x, y + rowH * 0.5f}, ui.g->ellipsize(label, 12 * s, area.w - acceptW - 8 * s), 12 * s,
                       item.accepted ? th.ok : th.text, 0);
            if (item.required && !item.accepted) {
                if (ui.button("rm-accept-" + std::to_string(item.partId),
                              Rect(area.r() - acceptW, y, acceptW, rowH - 4 * s), tr(key(K::Accept)),
                              BTN_NORMAL)) {
                    acceptedSupport_.push_back(item.partId);
                    logLine("[resource-manager] support accepted part=%d", item.partId);
                    captureSelection(app);
                }
            }
            y += 36 * s;
        }
    }

    heading(tr(key(K::BoundaryList)));
    if (capture_.boundary.empty()) {
        text(tr(key(K::BoundaryNone)), th.textDim, 11.5f * s, 20 * s);
    } else {
        for (const auto& item : capture_.boundary) {
            const std::string line = item.kind + "  " + item.name + "  " + item.anchor + " -> " + item.external;
            text(line, th.textDim, 11 * s, 20 * s);
        }
    }

    heading(tr(key(K::AnchorTitle)));
    ui.g->text({area.x, y + 8 * s}, tr(key(K::AnchorX)), 11 * s, th.textDim, 0);
    ui.g->text({area.x + 120 * s, y + 8 * s}, tr(key(K::AnchorY)), 11 * s, th.textDim, 0);
    y += 18 * s;
    const std::string oldX = anchorXText_;
    const std::string oldY = anchorYText_;
    ui.textField("rm-anchor-x", Rect(area.x, y, 110 * s, 32 * s), anchorXText_, "0");
    ui.textField("rm-anchor-y", Rect(area.x + 120 * s, y, 110 * s, 32 * s), anchorYText_, "0");
    if (oldX != anchorXText_) {
        char* end = nullptr;
        const float value = std::strtof(anchorXText_.c_str(), &end);
        if (end && end != anchorXText_.c_str() && *end == '\0') anchorX_ = value;
    }
    if (oldY != anchorYText_) {
        char* end = nullptr;
        const float value = std::strtof(anchorYText_.c_str(), &end);
        if (end && end != anchorYText_.c_str() && *end == '\0') anchorY_ = value;
    }
    if (ui.button("rm-anchor-selection", Rect(area.x + 250 * s, y, 150 * s, 32 * s), tr(key(K::UseSelection)),
                  BTN_NORMAL)) {
        anchorX_ = selectionAnchorX(app);
        anchorY_ = selectionAnchorY(app);
        anchorXText_ = std::to_string(static_cast<int>(std::lround(anchorX_)));
        anchorYText_ = std::to_string(static_cast<int>(std::lround(anchorY_)));
    }
    if (ui.button("rm-anchor-origin", Rect(area.x + 410 * s, y, 130 * s, 32 * s), tr(key(K::UseOrigin)),
                  BTN_NORMAL)) {
        anchorX_ = 0;
        anchorY_ = 0;
        anchorXText_ = "0";
        anchorYText_ = "0";
    }
    y += 40 * s;

    ui.g->text({area.x, y + 8 * s}, tr(key(K::Rotation)), 11 * s, th.textDim, 0);
    y += 18 * s;
    std::string rotationValue = std::to_string(rotation_);
    const std::vector<std::string> rotationOptions = {"0", "90", "180", "270"};
    if (ui.comboField("rm-rotation", Rect(area.x, y, 110 * s, 32 * s), rotationValue, rotationOptions, false,
                      [](const std::string& value) { return value + "°"; })) {
        rotation_ = std::atoi(rotationValue.c_str());
    }
    ui.checkbox("rm-flip", Rect(area.x + 120 * s, y, 140 * s, 32 * s), tr(key(K::Flip)), flip_);
    y += 40 * s;

    const bool canInsert = captured_ && !capture_.bundle.isNull();
    if (ui.button("rm-insert-preview", Rect(area.x, y, std::min(220 * s, area.w * 0.3f), 34 * s),
                  tr(key(K::PreviewInsert)), BTN_NORMAL, false, canInsert))
        previewInsert(app, false);
    if (ui.button("rm-insert-apply", Rect(area.x + std::min(220 * s, area.w * 0.3f) + 10 * s, y,
                                          std::min(240 * s, area.w * 0.32f), 34 * s),
                  tr(key(K::ApplyInsert)), BTN_PRIMARY, false, canInsert))
        previewInsert(app, true);
    y += 44 * s;

    if (hasInsert_) {
        const std::string summary =
            trf(key(K::InsertPreview),
                {std::to_string(insert_.objects.size()), std::to_string(insert_.portBindings.size()),
                 tr(insert_.partitionMatched ? key(K::PartitionMatched) : key(K::PartitionMismatch))});
        text(summary, insert_.ok ? th.ok : th.danger, 12 * s, 20 * s);
        if (insertApplied_)
            text(trf(key(K::InsertApplied),
                     {std::to_string(insert_.objects.size()),
                      std::to_string(static_cast<unsigned long long>(insert_.after))}),
                 th.ok, 12 * s, 20 * s);
    } else {
        text(tr(key(K::NoBundle)), th.textDim, 11.5f * s, 20 * s);
    }

    heading(tr(key(K::ContactsTitle)));
    if (!hasInsert_ || insert_.hostContacts.empty()) {
        text(tr(key(K::NoIssues)), th.textDim, 11.5f * s, 20 * s);
    } else {
        for (const auto& contact : insert_.hostContacts) {
            const std::string line = contact.kind + "  " + contact.inserted + " -> " + contact.host;
            text(line, contact.planned || contact.support ? th.textDim : th.danger, 11 * s, 20 * s);
        }
    }

    heading(tr(key(K::IssuesTitle)));
    pv::ValidationReport report = insertReport_;
    if (!hasInsert_) report = captureReport_;
    drawReport(app, report, y, Rect(area.x, y, area.w, 0), 8);
    ui.endScroll();
}

inline void ResourceManager::drawFooter(App& app, Rect area) {
    UI& ui = app.ui;
    const float s = ui.s;
    auto& th = ui.th;
    ui.g->fillRect(Rect(area.x - 4 * s, area.y, area.w + 8 * s, 1 * s), th.border);

    std::string persistence;
    std::uint32_t color = th.textDim;
    switch (persist_.phase) {
        case Persistence::Phase::Idle:
            persistence = libraryReady_ ? tr(key(K::PersistIdle)) : tr(key(K::PersistNoStore));
            break;
        case Persistence::Phase::Running:
            persistence = trf(key(K::PersistRunning), {std::to_string(SDL_GetTicks() - persist_.startedMs)});
            color = th.accent;
            break;
        case Persistence::Phase::Succeeded:
            persistence = trf(key(K::PersistSucceeded),
                              {std::to_string(static_cast<unsigned long long>(persist_.resultRevision))});
            color = th.ok;
            break;
        case Persistence::Phase::Failed:
            persistence = trf(key(K::PersistFailed), {persist_.code});
            color = th.danger;
            break;
        case Persistence::Phase::Stale:
            persistence = trf(key(K::PersistStale), {persist_.code});
            color = th.accent;
            break;
    }
    ui.g->text({area.x, area.y + 12 * s}, ui.g->ellipsize(persistence, 12 * s, area.w), 12 * s, color, 0);
    if (persist_.dirty && persist_.phase != Persistence::Phase::Running)
        ui.g->text({area.x, area.y + 30 * s}, tr(key(K::PersistDirty)), 11.5f * s, th.danger, 0);
    else if (!persist_.detail.empty())
        ui.g->text({area.x, area.y + 30 * s}, ui.g->ellipsize(persist_.detail, 11 * s, area.w), 11 * s,
                   th.textDim, 0);
    if (!status_.empty()) {
        const std::uint32_t statusColor = statusSeverity_ == Severity::Ok      ? th.ok
                                          : statusSeverity_ == Severity::Error ? th.danger
                                          : statusSeverity_ == Severity::Warning ? th.accent
                                                                                 : th.textDim;
        ui.g->text({area.x, area.y + 48 * s}, ui.g->ellipsize(status_, 11.5f * s, area.w), 11.5f * s, statusColor,
                   0);
    }
}

// Opens the page as its own modal sheet. The settings sheet calls this from its
// "Resources & assemblies…" entry; the page keeps its state per App so a language
// switch or a reopened sheet does not lose a pending plan.
inline void openResourceManagerSheet(App& app) {
    static std::unique_ptr<ResourceManager> manager;
    static App* owner = nullptr;
    if (!manager || owner != &app) {
        manager = std::make_unique<ResourceManager>();
        owner = &app;
    }
    ResourceManager* page = manager.get();
    app.ui.openSheet("resource-manager", tr(key(K::Title)), 1040, 720,
                     [page, &app](Rect body) { page->draw(app, body); });
}

}  // namespace rm
