// ProtoVirtuo — see appdata.h. The migration is deliberately small: copy, never
// move or delete, and stop instead of guessing when something looks unusual.
#include "appdata.h"

#include <cstdint>
#include <filesystem>
#include <utility>

#include <SDL3/SDL.h>

namespace appdata {
namespace {

namespace fs = std::filesystem;

bool isDirectory(const std::string& path) {
    if (path.empty()) return false;
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path.c_str(), &info)) return false;
    return info.type == SDL_PATHTYPE_DIRECTORY;
}

std::string trimmed(std::string path) {
    while (path.size() > 1 && (path.back() == '/' || path.back() == '\\')) path.pop_back();
    return path;
}

bool hasEntries(const fs::path& dir) {
    std::error_code ec;
    fs::directory_iterator it(dir, ec);
    return !ec && it != fs::directory_iterator();
}

void copyTree(const fs::path& source, const fs::path& target, std::size_t depth, MigrationReport& report) {
    if (!report.error.empty()) return;
    if (depth > kMaxDepth) {
        report.skipped++;
        return;
    }
    std::error_code ec;
    fs::directory_iterator it(source, fs::directory_options::skip_permission_denied, ec);
    if (ec) {
        report.error = "cannot list " + source.u8string();
        return;
    }
    const fs::directory_iterator end;
    for (; it != end; it.increment(ec)) {
        if (ec) {
            report.error = "cannot list " + source.u8string();
            return;
        }
        const fs::directory_entry& entry = *it;
        const fs::path destination = target / entry.path().filename();
        if (entry.is_symlink(ec) || ec) {  // never follow: loops and escapes stay out
            report.skipped++;
            continue;
        }
        if (entry.is_directory(ec)) {
            if (!ec) {
                fs::create_directories(destination, ec);
                if (ec) {
                    report.error = "cannot create " + destination.u8string();
                    return;
                }
                copyTree(entry.path(), destination, depth + 1, report);
            }
            continue;
        }
        if (!entry.is_regular_file(ec) || ec) {
            report.skipped++;
            continue;
        }
        const std::uintmax_t size = entry.file_size(ec);
        if (ec) {
            report.skipped++;
            continue;
        }
        if (size > kMaxFileBytes) {
            report.skipped++;
            continue;
        }
        if (report.files >= kMaxFiles) {
            report.error = "file count cap reached";
            return;
        }
        if (report.bytes + size > kMaxTotalBytes) {
            report.error = "total size cap reached";
            return;
        }
        // Never overwrite. symlink_status sets an error for "not there yet";
        // only an existing entry (including a dangling symlink) is a skip.
        std::error_code statError;
        const fs::file_status existing = fs::symlink_status(destination, statError);
        (void)statError;
        if (fs::exists(existing)) {
            report.skipped++;
            continue;
        }
        fs::copy_file(entry.path(), destination, fs::copy_options::none, ec);
        if (ec) {
            report.error = "cannot copy " + entry.path().u8string();
            return;
        }
        report.files++;
        report.bytes += size;
    }
}

}  // namespace

std::string prefRoot() {
    // Resolved once: SDL_GetPrefPath creates the directory on the way, and every
    // caller in the process must agree on the same root.
    static const std::string root = [] {
        char* pref = SDL_GetPrefPath(kOrganisation, kApplication);
        std::string path = pref ? pref : std::string();
        if (pref) SDL_free(pref);
        return path;
    }();
    return root;
}

std::string legacyPrefRootIfPresent() {
    // Both roots are SDL_GetPrefPath(<organisation>, <application>) results, so
    // they are siblings under the same platform base. Deriving the old path from
    // the new one keeps the probe free of side effects; SDL_GetPrefPath itself
    // would create the old directory and make "does it exist?" meaningless.
    const std::string root = prefRoot();
    if (root.size() < 4) return {};
    const char separator = root.back();
    if (separator != '/' && separator != '\\') return {};
    const std::string organisationSegment = std::string(kOrganisation) + separator;
    const std::string applicationSegment = std::string(kApplication) + separator;
    if (root.size() <= organisationSegment.size() + applicationSegment.size()) return {};
    const std::size_t applicationAt = root.size() - applicationSegment.size();
    if (root.compare(applicationAt, applicationSegment.size(), applicationSegment) != 0) return {};
    if (applicationAt < organisationSegment.size()) return {};
    const std::size_t organisationAt = applicationAt - organisationSegment.size();
    if (root.compare(organisationAt, organisationSegment.size(), organisationSegment) != 0) return {};
    const std::string base = root.substr(0, organisationAt);
    const std::string legacy = base + kLegacyOrganisation + separator + kLegacyApplication + separator;
    return isDirectory(legacy) ? legacy : std::string();
}

MigrationReport migrateLegacyRoot(const std::string& legacyRoot, const std::string& newRoot) {
    MigrationReport report;
#ifdef __EMSCRIPTEN__
    // The browser build keeps its data in IndexedDB (docs/app/loader.js) and has
    // no pre-1.0 native tree to migrate.
    (void)legacyRoot;
    (void)newRoot;
    return report;
#else
    if (legacyRoot.empty() || newRoot.empty()) return report;
    try {
        const fs::path source = fs::u8path(trimmed(legacyRoot));
        const fs::path target = fs::u8path(trimmed(newRoot));
        std::error_code ec;
        if (!fs::is_directory(source, ec) || ec) return report;
        if (!fs::is_directory(target, ec) || ec) {
            fs::create_directories(target, ec);
            if (ec) {
                report.error = "cannot create " + target.u8string();
                return report;
            }
        }
        // "First start" means the new root is completely unused. Anything in it
        // was written by this build, so copying over it could only mix two trees.
        if (hasEntries(target)) return report;
        report.attempted = true;
        copyTree(source, target, 0, report);
    } catch (const std::exception& e) {
        report.error = e.what();
    }
    return report;
#endif
}

MigrationReport migrateOnStartup() {
    MigrationReport report;
#ifndef __EMSCRIPTEN__
    const std::string root = prefRoot();
    if (root.empty()) return report;
    const std::string legacy = legacyPrefRootIfPresent();
    if (legacy.empty()) return report;
    report = migrateLegacyRoot(legacy, root);
    if (report.attempted) {
        SDL_Log("data root: copied legacy designElectronics data %s -> %s (%llu files, %llu bytes%s%s)",
                legacy.c_str(), root.c_str(), (unsigned long long)report.files,
                (unsigned long long)report.bytes, report.error.empty() ? "" : ", stopped: ",
                report.error.c_str());
        if (report.skipped)
            SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "data root: left %llu legacy entries alone",
                        (unsigned long long)report.skipped);
    }
#endif
    return report;
}

}  // namespace appdata
