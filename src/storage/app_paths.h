#pragma once

#include "library_store.h"

namespace pv {

// Inject at bootstrap/test callsites rather than changing the process env.
struct AppEnvironment {
    std::optional<std::filesystem::path> dataOverride, legacyParts, history, live;
    static AppEnvironment capture();
};

struct AppStorage {
    AppPaths paths;
    std::unique_ptr<LibraryStore> library;
    std::optional<std::filesystem::path> legacyPartsInput;
    bool overrideActive = false;
    ValidationReport pendingValidation; // pending failure can coexist with usable current root
};

// Invoked only on normal startup with a pending root. Caller must validate the
// proposed cutover and resolve all conflicts (or explicitly choose an empty
// switch). Return the stamp of the exact target view reviewed after any writes,
// or nullopt to keep the effective setting unchanged. Do not write data-root
// settings from inside the callback; the settings lock is held.
using PendingCutover = std::function<std::optional<LibraryStamp>(const LibraryStore& target,
    const std::filesystem::path& previous, const std::optional<std::filesystem::path>& legacyInput,
    ResourceIssues&)>;

// appRoot is the absolute application prefs directory supplied by bootstrap
// (currently SDL_GetPrefPath). Does not itself open config/autosave/history/live.
std::optional<AppStorage> openAppStorage(const std::filesystem::path& appRoot,
    const AppEnvironment&, const LibraryStoreOptions&, const PendingCutover&, ResourceIssues&);

// Persists/revokes a pending option only; does not switch the live AppPaths.
// A next startup must approve promotion. An override session cannot modify it.
bool setPendingDataRoot(const AppStorage&, const std::optional<std::filesystem::path>&, ResourceIssues&);

} // namespace pv
