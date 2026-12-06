#pragma once

#include "resource_types.h"
#include <functional>
#include <memory>
#include <string_view>

namespace pv {

std::string sha256(std::string_view bytes);
bool logicalId(std::string_view id);
std::string pointerChild(std::string_view base, std::string_view token);
std::string pointerChild(std::string_view base, std::size_t index);
Json definitionRefJson(const DefinitionRef& ref);
bool readDefinitionRef(const Json& json, DefinitionRef& out);

// Stream diagnostics into a bounded page, not an unbounded issue vector.
class ResourceIssues {
public:
    explicit ResourceIssues(std::size_t offset = 0, std::size_t limit = kDefaultIssueLimit)
        : offset_(offset), limit_(limit) {}
    void add(std::string code, std::string pointer, std::string message = {}, Severity = Severity::Error);
    const ValidationReport& report() const { return report_; }
private:
    std::size_t offset_, limit_;
    ValidationReport report_;
};

struct ResourceValidationOptions {
    bool allowLegacyComponent = false;
    // Reopening previously validated legacy projections in trusted storage or
    // an exact document snapshot, not for author-supplied alias registration.
    bool allowResolvedLegacy = false;
    // Optional trusted built-in type table; never derive this from a registry
    // of user imports. For an ID beginning with a digit, legacy-<type> is
    // reserved for recognized builtins; other illegal IDs fall back to SHA-256.
    std::function<bool(std::string_view)> knownBuiltinLegacyType;
    // T07: raw common PartDef fields are already checked. Validate template-only
    // fields and emit the translated descriptor, or report an error and return false.
    std::function<bool(Json& descriptor, ResourceIssues&, const std::string& pointer)> normalizeTemplate;
    // Classic v1/v2 wrapper containing ONLY a block. Return a resolved PartDef JSON
    // with frozen behavior and defaults. T04 validates its output before hashing.
    std::function<bool(const Json& wrapper, Json& resolvedPart, std::string& error)> resolveLegacyBlock;
    // Optional additional domain validation (e.g. assembly connectivity/electrical).
    std::function<void(ResourceKind, const Json&, ResourceIssues&, const std::string&)> validateDomain;
    // Document codec only. Never enables pinless bundle rows, library imports,
    // legacy .dezpart wrappers, or any type other than PCB substrate.
    bool allowDocumentPcbSubstrate = false;
};

class ValidatedResource;
using ResourceSnapshot = std::shared_ptr<const ValidatedResource>;

struct ValidatedInput {
    ResourceSnapshot root;
    // Ordered verified bundle closure; excludes root.
    std::vector<ResourceSnapshot> dependencies;
};

class ValidatedResource {
public:
    const DefinitionRef& ref() const { return ref_; }
    const Json& projection() const { return projection_; }
    const std::string& canonicalBytes() const { return canonical_; }
    bool requestsLegacyOverrideReview() const { return legacyOverride_; }
    bool documentOnly() const { return documentOnly_; }
private:
    ValidatedResource(DefinitionRef, Json, std::string, bool, bool documentOnly);
    DefinitionRef ref_;
    Json projection_;
    std::string canonical_;
    bool legacyOverride_;
    const bool documentOnly_;
    friend class ResourceValidator;
    friend ResourceSnapshot rewriteResourceIdentity(const ResourceSnapshot&, std::string,
                                                    const std::vector<ResourceSnapshot>&, ResourceIssues&);
};

// Reproject a validated descriptor; no decoding and no repeated geometry shift.
// For a bundle, replacements must correspond to its validated closure row order.
ResourceSnapshot rewriteResourceIdentity(const ResourceSnapshot&, std::string newId,
                                         const std::vector<ResourceSnapshot>& replacements, ResourceIssues&);

// Structured object boundary for closure rows, already strictly decoded by the
// caller. Direct external resource sources must go through strict byte decoding.
ValidatedInput validateResource(const Json& document, ResourceIssues& issues,
                                const ResourceValidationOptions& options = {},
                                const std::string& pointer = {});
// True only for a bundle marker/version pair (`"kind":"catalog"|"assembly"`).
// UI and MCP use this to route bundle closure rows through trusted options.
bool isBundleDocument(const Json& document);
// Common raw checks, without converting to PartDef. Explicit compatibility
// permits the historical implicit all-views default; coordinates remain required.
void validateRawPart(const Json& part, ResourceKind kind, bool legacy,
                     ResourceIssues& issues, const std::string& pointer);

// Classic .dez embedded board row. Old writers could retain generator defaults
// while copying the placed variant's outline, so validate both independently.
bool validateLegacyDocumentPcbSubstrate(const Json& part, ResourceIssues& issues,
                                        const std::string& pointer);

} // namespace pv
