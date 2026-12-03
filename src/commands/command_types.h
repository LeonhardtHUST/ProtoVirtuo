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
    std::string requestDigest;
    CommitState state = CommitState::Unknown;
    std::optional<Revision> before;
    std::optional<Revision> after;
    bool changed = false;
    Json result = Json::object(); // typed handler's wire payload, after domain validation
    ValidationReport validation;
    std::vector<Artifact> artifacts;
};

} // namespace pv
