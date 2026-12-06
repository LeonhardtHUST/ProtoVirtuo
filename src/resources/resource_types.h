#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "json.h"

namespace pv {

inline constexpr char kContractVersion[] = "1.0";
inline constexpr char kProjectFormat[] = "ProtoVirtuo";
inline constexpr int kProjectVersionMin = 4;
inline constexpr int kProjectVersionMax = 5;  // 5: derived components / imported MESH artwork
inline constexpr int kProjectVersion = kProjectVersionMax;
inline constexpr char kLegacyProjectFormat[] = "designElectronics";
inline constexpr int kLegacyProjectMinVersion = 1;
inline constexpr int kLegacyProjectMaxVersion = 4; // 0.9.0 adds netLabels.
inline constexpr char kTemplateFormat[] = "protovirtuo-template";
inline constexpr int kTemplateVersion = 1;
inline constexpr char kComponentFormat[] = "ProtoVirtuo-part";
inline constexpr int kComponentVersion = 3;
inline constexpr char kBundleFormat[] = "protovirtuo-bundle";
inline constexpr int kBundleVersion = 1;
inline constexpr std::size_t kMaxResourceBytes = 16 * 1024 * 1024;
inline constexpr int kMaxJsonDepth = 64;
inline constexpr std::size_t kMaxTemplatePins = 10000;
inline constexpr std::size_t kMaxBundleDefinitions = 1000;
inline constexpr std::size_t kMaxBundleInstances = 5000;
inline constexpr std::size_t kDefaultIssueLimit = 20;
inline constexpr double kTemplatePitchMil = 100;
inline constexpr double kTemplateGridToleranceMil = 0.01;
// Json stores binary64. Revisions carried in JSON must stay lossless.
inline constexpr std::uint64_t kMaxWireInteger = 9007199254740991ULL;
using Revision = std::uint64_t;
constexpr bool canAdvanceRevision(Revision revision) { return revision < kMaxWireInteger; }

// Wire discriminators are explicit strings, never underlying enum values.
// Invalid is an in-memory sentinel and does not have a wire representation.
enum class ResourceKind { Invalid, Template, Component, CatalogBundle, AssemblyBundle };
enum class ResourceOrigin { Builtin, User, Document, Bundle };
enum class Severity { Error, Warning, Info };

struct DefinitionRef {
    ResourceKind kind = ResourceKind::Invalid;
    std::string id;
    std::string contentHash;
    std::string variant = "default";

    bool operator==(const DefinitionRef& other) const {
        return key() == other.key();
    }
    bool operator<(const DefinitionRef& other) const {
        return key() < other.key();
    }

private:
    std::tuple<ResourceKind, const std::string&, const std::string&, const std::string&> key() const {
        return {kind, id, contentHash, variant};
    }
};

struct ValidationIssue {
    std::string code;
    Severity severity = Severity::Error;
    std::string jsonPointer;
    std::string resourceId;
    std::string pinId;
    Json expected;
    Json actual;
    std::string message;
    std::string repairHint;
};

struct ValidationReport {
    std::size_t errorCount = 0;
    std::size_t totalIssues = 0;
    std::vector<ValidationIssue> issues;
    std::optional<std::string> nextCursor;

    bool ok() const { return errorCount == 0; }
};

// Resolved once at startup; pendingDataRoot does not redirect an existing session.
struct AppPaths {
    std::filesystem::path appRoot;
    std::filesystem::path effectiveDataRoot;
    std::optional<std::filesystem::path> pendingDataRoot;
    std::filesystem::path templatesDir;
    std::filesystem::path partsDir;
    std::filesystem::path bundlesDir;
    std::filesystem::path historyDir;
    std::filesystem::path liveDir;
    std::filesystem::path settingsFile;
    std::filesystem::path autosaveFile;
    std::string dataRootId;
};

struct LibraryVersion {
    std::string dataRootId;
    Revision revision = 0;
};

enum class ImportDecision { Reject, KeepExisting, InstallInactive, SetActive, CopyAsNewId };

struct ImportChoice {
    DefinitionRef incoming;
    ImportDecision decision = ImportDecision::Reject;
    std::optional<DefinitionRef> activeBefore;
    std::optional<DefinitionRef> resultingRef;
};

// A plan is a value/preview, not a lock or a permission to commit stale input.
struct ImportPlan {
    std::string id;
    LibraryVersion expected;
    std::string inputDigest;
    std::string normalizedDigest;
    std::vector<DefinitionRef> dependencyClosure;
    std::vector<ImportChoice> choices;
    ValidationReport validation;
};

} // namespace pv
