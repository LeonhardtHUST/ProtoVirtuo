#pragma once

#include "resource_validation.h"

namespace pv {

// Read the immutable compiled-in assets, never the filesystem or a user alias.
// On any failure, no snapshots are returned.
std::optional<std::vector<ResourceSnapshot>> loadBuiltinTemplates(ResourceIssues&);

// Historical breadboard variants only; no fallback for an unknown size.
std::optional<std::string_view> builtinBreadboardId(std::string_view legacySize);

} // namespace pv
