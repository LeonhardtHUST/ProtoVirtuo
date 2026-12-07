// The pre-1.0 data root is named after the legacy product identifiers
// (SDL_GetPrefPath("designElectronics", "designElectronics")). ProtoVirtuo 1.0
// uses its own root and copies the legacy tree across on first start: without it
// every existing install would silently lose config.toml, history/, parts/ and
// the crash autosave. This test pins the migration contract:
//
//   * a fresh root is filled from the legacy tree, byte for byte;
//   * an already-used root is never touched or mixed;
//   * the legacy tree is never modified or deleted;
//   * symlinks and runaway depth stay out (bounded, best effort);
//   * probing for the legacy root never creates it.
//
// Run as: pv_appdata_migration_test
#include "appdata.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(e) do { if (!(e)) { std::printf("FAIL %s (line %d)\n", #e, __LINE__); ++failures; } } while (false)

static void writeFile(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
}

static std::string readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

static void setDataHome(const fs::path& path) {
#ifdef _WIN32
    _putenv_s("XDG_DATA_HOME", path.string().c_str());
#else
    setenv("XDG_DATA_HOME", path.string().c_str(), 1);
#endif
}

static fs::path scratch(const std::string& name) {
    const fs::path root = fs::temp_directory_path() / "pv-appdata-migration" / name;
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    return root;
}

static void seedLegacy(const fs::path& legacy) {
    writeFile(legacy / "config.toml", "language = \"en\"\n");
    writeFile(legacy / "autosave.dez", "{\"format\":\"ProtoVirtuo\"}\n");
    writeFile(legacy / "history" / "abc" / "v1.dez", "{\"v\":1}\n");
    writeFile(legacy / "parts" / "custom.dezpart", "{\"format\":\"designElectronics-part\"}\n");
    writeFile(legacy / "agent" / "instances" / "123.json", "{\"protocol\":1}\n");
}

int main() {
    // Keep SDL_GetPrefPath (and therefore the legacy-root probe) inside the
    // scratch tree: it must not read or write the real user profile.
    const fs::path dataHome = scratch("data-home");
    setDataHome(dataHome);

    // ---- 1. first start: the legacy tree is copied, not moved ----------------
    {
        const fs::path base = scratch("first-start");
        const fs::path legacy = base / "designElectronics" / "designElectronics";
        const fs::path fresh = base / "ProtoVirtuo" / "ProtoVirtuo";
        seedLegacy(legacy);
        fs::create_directories(fresh);

        const appdata::MigrationReport report =
            appdata::migrateLegacyRoot(legacy.string() + "/", fresh.string() + "/");
        CHECK(report.attempted);
        CHECK(report.error.empty());
        CHECK(report.files == 5);
        CHECK(report.skipped == 0);
        CHECK(report.copiedAnything());
        CHECK(readFile(fresh / "config.toml") == "language = \"en\"\n");
        CHECK(readFile(fresh / "autosave.dez") == "{\"format\":\"ProtoVirtuo\"}\n");
        CHECK(readFile(fresh / "history" / "abc" / "v1.dez") == "{\"v\":1}\n");
        CHECK(readFile(fresh / "parts" / "custom.dezpart") == "{\"format\":\"designElectronics-part\"}\n");
        CHECK(readFile(fresh / "agent" / "instances" / "123.json") == "{\"protocol\":1}\n");
        // The legacy tree stays exactly where it was: no delete, no move.
        CHECK(fs::exists(legacy / "config.toml"));
        CHECK(fs::exists(legacy / "history" / "abc" / "v1.dez"));
        CHECK(fs::exists(legacy / "parts" / "custom.dezpart"));

        // Second start: the new root is no longer empty, so nothing is attempted
        // and a setting the user changed in the new root is never overwritten.
        writeFile(fresh / "config.toml", "language = \"zh-CN\"\n");
        const appdata::MigrationReport again = appdata::migrateLegacyRoot(legacy.string(), fresh.string());
        CHECK(!again.attempted);
        CHECK(again.files == 0);
        CHECK(readFile(fresh / "config.toml") == "language = \"zh-CN\"\n");
    }

    // ---- 2. a used root is never mixed with the legacy tree ------------------
    {
        const fs::path base = scratch("used-root");
        const fs::path legacy = base / "old";
        const fs::path used = base / "new";
        seedLegacy(legacy);
        writeFile(used / "config.toml", "language = \"en\"\n");
        const appdata::MigrationReport report = appdata::migrateLegacyRoot(legacy.string(), used.string());
        CHECK(!report.attempted);
        CHECK(report.files == 0);
        CHECK(!fs::exists(used / "history"));                             // nothing was added
        CHECK(readFile(used / "config.toml") == "language = \"en\"\n");    // nothing overwritten
    }

    // ---- 3. no legacy tree: a no-op, not an error ----------------------------
    {
        const fs::path base = scratch("no-legacy");
        const fs::path fresh = base / "new";
        fs::create_directories(fresh);
        const appdata::MigrationReport missing =
            appdata::migrateLegacyRoot((base / "absent").string(), fresh.string());
        CHECK(!missing.attempted);
        CHECK(missing.error.empty());
        const appdata::MigrationReport empty = appdata::migrateLegacyRoot("", fresh.string());
        CHECK(!empty.attempted);
    }

    // ---- 4. symlinks and over-deep trees are skipped, not followed ----------
    {
        const fs::path base = scratch("bounded");
        const fs::path legacy = base / "old";
        const fs::path fresh = base / "new";
        seedLegacy(legacy);
        const fs::path outside = base / "outside";
        writeFile(outside / "secret.txt", "must not be copied\n");
        std::error_code ec;
        fs::create_directory_symlink(outside, legacy / "linked", ec);
        const bool symlinked = !ec;
        fs::path deep = legacy;
        for (std::size_t i = 0; i <= appdata::kMaxDepth + 1; i++) deep /= ("d" + std::to_string(i));
        writeFile(deep / "too-deep.dez", "{\"deep\":true}\n");

        const appdata::MigrationReport report = appdata::migrateLegacyRoot(legacy.string(), fresh.string());
        CHECK(report.attempted);
        CHECK(report.error.empty());
        CHECK(!fs::exists(fresh / "linked" / "secret.txt"));   // never followed
        if (symlinked) CHECK(report.skipped >= 1);
        CHECK(!fs::exists(fresh / "d0" / "d1" / "d2" / "d3" / "d4" / "d5" / "d6" / "d7" / "d8" / "d9"));
        CHECK(fs::exists(legacy / (symlinked ? "linked" : "config.toml")));  // untouched
    }

#ifndef _WIN32
    // ---- 5. the legacy-root probe never creates the legacy directory -------
    {
        const std::string legacy = appdata::legacyPrefRootIfPresent();
        CHECK(legacy.empty());  // nothing seeded at $XDG_DATA_HOME/designElectronics
        CHECK(!fs::exists(dataHome / "designElectronics"));
        CHECK(!appdata::prefRoot().empty());  // the new root itself is created
        CHECK(fs::is_directory(dataHome / "ProtoVirtuo" / "ProtoVirtuo"));

        fs::create_directories(dataHome / "designElectronics" / "designElectronics");
        const std::string found = appdata::legacyPrefRootIfPresent();
        CHECK(!found.empty());
        CHECK(found.find("designElectronics") != std::string::npos);
        CHECK(found.back() == '/');
    }
#endif

    std::printf("appdata migration test: %s\n", failures == 0 ? "passed" : "FAILED");
    return failures == 0 ? 0 : 1;
}
