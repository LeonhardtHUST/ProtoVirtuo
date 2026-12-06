#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "resources/resource_types.h"

namespace pv {

struct DocumentIdentity {
    std::string instanceId;
    std::string uid;
    std::string epoch;

    bool operator==(const DocumentIdentity& other) const {
        return instanceId == other.instanceId && uid == other.uid && epoch == other.epoch;
    }
};

struct DocumentStamp {
    DocumentIdentity identity;
    Revision revision = 0;

    bool operator==(const DocumentStamp& other) const {
        return identity == other.identity && revision == other.revision;
    }
};

// Metadata for the live session, not the mutable document itself.
struct DocumentSession {
    DocumentStamp stamp;
    std::optional<std::filesystem::path> filePath;
    bool dirty = false;
};

struct LibraryIdentity {
    std::string dataRootId;

    bool operator==(const LibraryIdentity& other) const { return dataRootId == other.dataRootId; }
};

// Identity is structural. The current revision lives in the command/plan,
// never in the stable operation lookup key. An unset scope is not usable.
using OperationScope = std::variant<std::monostate, DocumentIdentity, LibraryIdentity>;
struct OperationKey {
    OperationScope scope;
    std::string id;

    bool operator==(const OperationKey& other) const { return scope == other.scope && id == other.id; }
};

inline constexpr int kOperationDigestVersion = 1;
inline constexpr int kOperationReceiptVersion = 1;
inline constexpr char kLibraryCommitImportCommand[] = "library_commit_import";
using PlacedObjectId = std::int32_t;
inline constexpr PlacedObjectId kObjectIdExhausted = 2147483647;
constexpr bool isPlacedObjectId(std::int64_t id) { return id > 0 && id < kObjectIdExhausted; }

// Stable command fields, not a transport request or a resolved import plan.
// scope and operation ID are carried in the locator; only scope is hashed.
struct OperationRequest {
    OperationKey key;
    std::string command;
    Revision expectedRevision = 0;
    std::optional<std::string> planId;
    Json arguments = Json::object();
};

enum class CommitState { Unchanged, Queued, Running, Committed, Failed, Cancelled, Unknown };

struct Artifact {
    // Exactly one of path or uri is permitted; URI requires an implemented reader.
    std::optional<std::filesystem::path> path;
    std::optional<std::string> uri;
    std::uint64_t bytes = 0;
    std::string sha256;
};

struct OperationReceipt {
    OperationKey key;
    std::optional<std::string> requestDigest; // absent only with Unknown and no recorded request
    CommitState state = CommitState::Unknown;
    std::optional<Revision> before;
    std::optional<Revision> after;
    std::optional<DocumentStamp> replacementStamp; // open/new creates a new epoch
    bool changed = false;
    Json result = Json::object(); // typed handler's wire payload, after domain validation
    ValidationReport validation;
    std::vector<Artifact> artifacts;
};

} // namespace pv
