#include "migration.h"

#include <algorithm>

namespace pv {
namespace fs = std::filesystem;

std::optional<std::vector<fs::path>> scanLegacyParts(const fs::path& root, ResourceIssues& issues) {
    if (!storage_detail::usableAbsolutePath(root)) {
        issues.add("LEGACY_INPUT_NOT_ABSOLUTE", "/source"); return std::nullopt;
    }
    try {
        std::vector<fs::path> paths;
        const auto status = fs::symlink_status(root);
        if (!fs::exists(status)) return paths;
        if (!fs::is_directory(status)) {
            issues.add("LEGACY_INPUT_NOT_DIRECTORY", "/source"); return std::nullopt;
        }
        for (const auto& entry : fs::directory_iterator(root)) {
            if (entry.path().extension() != ".dezpart") continue;
            if (!fs::is_regular_file(entry.symlink_status())) {
                issues.add("LEGACY_INPUT_NOT_REGULAR", "/source"); return std::nullopt;
            }
            paths.push_back(entry.path());
        }
        std::sort(paths.begin(), paths.end()); // reproducible diagnostics only
        return paths;
    } catch (const std::exception&) { issues.add("LEGACY_INPUT_UNREADABLE", "/source"); }
    return std::nullopt;
}

std::optional<LegacyMigration> prepareLegacyMigration(const LibraryStore& target, ResourceService& service,
    const std::vector<fs::path>& selected, ResourceIssues& issues) {
    const auto view = target.read(issues);
    if (!view) return std::nullopt;
    LegacyMigration result{view->version, {}};
    for (std::size_t i = 0; i < selected.size(); ++i) {
        const auto pointer = pointerChild("/sources", i);
        std::error_code ec;
        if (!storage_detail::usableAbsolutePath(selected[i]) || selected[i].extension() != ".dezpart" ||
            !fs::is_regular_file(fs::symlink_status(selected[i], ec))) {
            issues.add("LEGACY_INPUT_NOT_REGULAR", pointer); return std::nullopt;
        }
        auto plan = service.preview(PathResource{selected[i]}, view->version, view->registry);
        if (!plan.validation.ok() || plan.id.empty()) {
            for (const auto& issue : plan.validation.issues)
                issues.add(issue.code, pointer + issue.jsonPointer, issue.message, issue.severity);
            if (plan.validation.ok() || plan.validation.nextCursor) issues.add("LEGACY_PREVIEW_REJECTED", pointer);
            return std::nullopt;
        }
        auto pin = service.pin(plan.id, issues);
        service.forget(plan.id);
        if (!pin) return std::nullopt;
        result.batches.push_back(std::move(pin));
    }
    return result;
}

bool applyLegacyMigration(const LibraryStore& target, const LegacyMigration& plan, ResourceIssues& issues) {
    return target.migratePrepared(plan.destination, plan.batches, issues);
}

} // namespace pv
