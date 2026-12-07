// ProtoVirtuo — where the app keeps its preferences and data, and the one-time
// migration of a pre-1.0 install's tree into the ProtoVirtuo root.
//
// The 0.x builds used SDL_GetPrefPath("designElectronics", "designElectronics").
// Renaming the root without migrating would strand config.toml, history/,
// parts/ and the crash autosave of every existing install. On the first start
// after the rename the legacy tree is therefore copied into the new root and the
// app keeps using the new one. Nothing under the legacy root is ever deleted: it
// stays untouched as a fallback and can be removed by the user by hand.
#pragma once

#include <cstddef>
#include <string>

namespace appdata {

// Product identity used for the preference/data root. The legacy pair is frozen:
// it names the pre-1.0 root that migrating installs still have on disk.
inline constexpr const char* kOrganisation = "ProtoVirtuo";
inline constexpr const char* kApplication = "ProtoVirtuo";
inline constexpr const char* kLegacyOrganisation = "designElectronics";
inline constexpr const char* kLegacyApplication = "designElectronics";

// This installation's per-user preference directory, with the trailing
// separator SDL_GetPrefPath returns (empty when SDL cannot provide one). The
// directory is created on demand, exactly like the plain SDL call it wraps.
std::string prefRoot();

// The legacy preference directory, but only when it already exists. Probing must
// never create it, otherwise every fresh install would grow an empty old folder
// and the "first start" test below could never be trusted.
std::string legacyPrefRootIfPresent();

struct MigrationReport {
    bool attempted = false;   // legacy tree found and the new root had no entries
    std::size_t files = 0;    // regular files copied
    std::size_t skipped = 0;  // entries left alone (symlinks, oversized, unavailable)
    unsigned long long bytes = 0;
    std::string error;        // first failure; the copy stops there (partial copy stays)
    bool copiedAnything() const { return files > 0; }
};

// Copy `legacyRoot` into `newRoot` when `newRoot` has no entries at all.
// Bounded and best effort: never deletes, never overwrites an existing file,
// never follows symlinks, and stops at the caps below. Either path may carry a
// trailing separator.
constexpr std::size_t kMaxFiles = 5000;
constexpr std::size_t kMaxDepth = 8;
constexpr unsigned long long kMaxFileBytes = 64ull * 1024 * 1024;
constexpr unsigned long long kMaxTotalBytes = 512ull * 1024 * 1024;
MigrationReport migrateLegacyRoot(const std::string& legacyRoot, const std::string& newRoot);

// Startup hook: discover both roots, migrate once, log the outcome (SDL_Log).
// Cheap after the first start because a non-empty new root is a no-op.
MigrationReport migrateOnStartup();

}  // namespace appdata
