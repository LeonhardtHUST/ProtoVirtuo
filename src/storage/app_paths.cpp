#include "app_paths.h"

#ifdef _WIN32
#include <cwchar>
#else
#include <cstdlib>
#endif

namespace pv {
namespace {
using namespace storage_detail;
constexpr const char* kRootSettings = "data-root.v1.json";
constexpr const char* kSettingsLock = ".pv-data-root.lock";

struct RootSettings {
    std::optional<fs::path> effective, pending;
};
RootSettings loadSettings(const fs::path& root) {
    constexpr std::size_t max = 1024 * 1024;
    const auto bytes = readRegular(root / kRootSettings, max);
    if (!bytes) return {};
    Json doc;
    StrictJsonError error;
    if (!Json::parseStrict(*bytes, doc, error, max) || doc.size() != 3 ||
        !doc["version"].exactSafeInteger() || doc["version"].num() != 1)
        throw IoError("Invalid data-root settings");
    const auto field = [&](const char* key) -> std::optional<fs::path> {
        if (!doc.has(key)) throw IoError("Missing data-root setting");
        if (doc[key].isNull()) return {};
        if (!doc[key].isString()) throw IoError("Invalid data-root setting");
        const auto path = fs::u8path(doc[key].str());
        if (!usableAbsolutePath(path)) throw IoError("Data-root setting must be absolute");
        return path;
    };
    return {field("effective_data_root"), field("pending_data_root")};
}
void saveSettings(const fs::path& root, const RootSettings& settings) {
    Json doc = Json::object();
    doc.set("version", 1);
    doc.set("effective_data_root", settings.effective ? Json(settings.effective->u8string()) : Json());
    doc.set("pending_data_root", settings.pending ? Json(settings.pending->u8string()) : Json());
    std::string bytes;
    if (!doc.canonicalize(bytes)) throw IoError("Data-root settings must use UTF-8 paths");
    replaceFile(root / kRootSettings, bytes);
}

std::optional<fs::path> envPath(const char* name) {
#ifdef _WIN32
    const std::string key(name);
    const auto* value = _wgetenv(std::wstring(key.begin(), key.end()).c_str());
#else
    const auto* value = std::getenv(name);
#endif
    if (!value) return std::nullopt;
    return fs::path(value);
}
fs::path domainPath(const std::optional<fs::path>& replacement, const fs::path& fallback) {
    if (!replacement || replacement->empty()) return fallback;
    if (replacement->native().find(fs::path::value_type{}) != fs::path::string_type::npos) throw IoError("Invalid path override");
    return fs::absolute(*replacement).lexically_normal();
}
void setLibraryPaths(AppStorage& app) {
    auto& path = app.paths;
    path.effectiveDataRoot = app.library->root();
    path.templatesDir = path.effectiveDataRoot / "templates";
    path.partsDir = path.effectiveDataRoot / "parts";
    path.bundlesDir = path.effectiveDataRoot / "bundles";
    path.dataRootId = app.library->rootId();
}
void settingsError(ResourceIssues& issues, const std::exception& e) {
    issues.add(dynamic_cast<const OutcomeUnknown*>(&e) ? "SETTINGS_OUTCOME_UNKNOWN" : "DATA_ROOT_SETTINGS_IO", "", e.what());
}
} // namespace

AppEnvironment AppEnvironment::capture() {
    return {envPath("PV_DATA_DIR"), envPath("DE_PARTS_DIR"), envPath("DE_HISTORY_DIR"), envPath("DE_LIVE_DIR")};
}

std::optional<AppStorage> openAppStorage(const fs::path& appRoot, const AppEnvironment& env,
    const LibraryStoreOptions& options, const PendingCutover& cutover, ResourceIssues& issues) {
    if (!usableAbsolutePath(appRoot)) {
        issues.add("APP_ROOT_NOT_ABSOLUTE", "");
        return std::nullopt;
    }
    try {
        AppStorage app;
        auto& path = app.paths;
        path.appRoot = fs::weakly_canonical(appRoot);
        if (path.appRoot.filename().empty() && path.appRoot != path.appRoot.root_path()) path.appRoot = path.appRoot.parent_path();
        path.historyDir = domainPath(env.history, path.appRoot / "history");
        path.liveDir = domainPath(env.live, path.appRoot / "agent" / "instances");
        path.settingsFile = path.appRoot / "config.toml";
        path.autosaveFile = path.appRoot / "autosave.dez";
        app.overrideActive = env.dataOverride.has_value();
        // Never reach into real legacy input implicitly on an override startup.
        if (env.legacyParts) {
            if (!env.legacyParts->empty()) app.legacyPartsInput = domainPath(env.legacyParts, {});
        } else if (!app.overrideActive) app.legacyPartsInput = path.appRoot / "parts";

        if (app.overrideActive) {
            app.library = LibraryStore::open(*env.dataOverride, options, issues);
        } else {
            ensureDirectory(path.appRoot);
            DirectoryLock settingsLock(path.appRoot / kSettingsLock);
            syncDirectory(path.appRoot);
            auto settings = loadSettings(path.appRoot);
            path.pendingDataRoot = settings.pending;
            const auto previous = settings.effective.value_or(path.appRoot / "data");
            if (settings.pending) {
                ResourceIssues pending;
                if (!cutover) pending.add("PENDING_DATA_ROOT_REVIEW_REQUIRED", "/pending_data_root");
                else {
                    auto target = LibraryStore::open(*settings.pending, options, pending);
                    std::optional<LibraryStamp> reviewed;
                    if (target) try {
                        reviewed = cutover(*target, previous, app.legacyPartsInput, pending);
                    } catch (const std::exception& e) {
                        pending.add("PENDING_DATA_ROOT_REJECTED", "/pending_data_root", e.what());
                    }
                    if (reviewed && pending.report().ok()) {
                        // Settings lock is already held. Hold the target store
                        // lock across the generation check and settings replace.
                        try {
                            if (target->finalizeCutover(*reviewed, [&] {
                                    saveSettings(path.appRoot, {target->root(), std::nullopt});
                                }, pending)) {
                                path.pendingDataRoot.reset();
                                app.library = std::move(target);
                            }
                        } catch (const OutcomeUnknown&) { throw; }
                        catch (const std::exception& e) { settingsError(pending, e); }
                    } else if (pending.report().ok()) pending.add("PENDING_DATA_ROOT_REJECTED", "/pending_data_root");
                }
                app.pendingValidation = pending.report();
            }
            if (!app.library) app.library = LibraryStore::open(previous, options, issues);
        }
        if (!app.library) return std::nullopt;
        setLibraryPaths(app);
        return app;
    } catch (const std::exception& e) { settingsError(issues, e); }
    return std::nullopt;
}

bool setPendingDataRoot(const AppStorage& app, const std::optional<fs::path>& target, ResourceIssues& issues) {
    if (app.overrideActive || !app.library || !usableAbsolutePath(app.paths.appRoot)) {
        issues.add("DATA_ROOT_SETTINGS_UNAVAILABLE", ""); return false;
    }
    if (target && !usableAbsolutePath(*target)) {
        issues.add("DATA_ROOT_NOT_ABSOLUTE", "/pending_data_root"); return false;
    }
    try {
        DirectoryLock lock(app.paths.appRoot / kSettingsLock);
        syncDirectory(app.paths.appRoot);
        auto settings = loadSettings(app.paths.appRoot);
        if (target == settings.pending) return true;
        settings.pending = target;
        saveSettings(app.paths.appRoot, settings);
        return true;
    } catch (const std::exception& e) { settingsError(issues, e); }
    return false;
}
} // namespace pv
