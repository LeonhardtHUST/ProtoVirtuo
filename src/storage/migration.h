#pragma once

#include "library_store.h"

namespace pv {

struct LegacyMigration {
    LibraryVersion destination;
    std::vector<PinnedBatch> batches;
};

// Explicit input only: a missing legacy directory is an empty inventory. Never
// recurse or follow symlinked .dezpart entries. Leaving a file out of the
// selected list is the caller's explicit conflict-resolution decision.
std::optional<std::vector<std::filesystem::path>> scanLegacyParts(const std::filesystem::path&, ResourceIssues&);

// Use ResourceService configured for the classic legacy adapter. No writes or
// independent parsing. Choose source paths explicitly after inspecting inventory.
std::optional<LegacyMigration> prepareLegacyMigration(const LibraryStore&, ResourceService&,
    const std::vector<std::filesystem::path>& selected, ResourceIssues&);
bool applyLegacyMigration(const LibraryStore&, const LegacyMigration&, ResourceIssues&);

} // namespace pv
