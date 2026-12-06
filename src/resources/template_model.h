#pragma once

#include "resources/resource_validation.h"

namespace pv {

// Install as ResourceValidationOptions::normalizeTemplate. T04 must validate
// common PartDef fields (including raw bus membership) first. No descriptor
// mutation on failure. Hashing/projection and input digests remain in T04.
// An unbused socket must appear in part.isolated_pins (array of stable IDs).
bool normalizeTemplate(Json& descriptor, ResourceIssues& issues, const std::string& pointer);

} // namespace pv
