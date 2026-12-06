#pragma once

#include <stdexcept>

#include "commands/command_types.h"
#include "resources/resource_service.h"

namespace pv {

// Native durability boundaries. Optional failpoint is for isolated tests; true
// simulates failure immediately before the indicated filesystem operation.
enum class StoreIoStep { WriteBlob, SyncBlob, InstallBlob, SyncBlobDirectory,
                         WriteIndex, SyncIndex, ReplaceIndex, SyncIndexDirectory };
using StoreFault = std::function<bool(StoreIoStep)>;

struct LibraryStoreOptions {
    std::vector<ResourceSnapshot> builtins; // trusted validated snapshots; never unpacked
    ResourceValidationOptions recoveryValidation; // same domain callbacks as ResourceService
    StoreFault fault;
};

struct LibraryStamp {
    LibraryVersion version;
    Revision generation = 0; // storage generation; not the business CAS revision
};

struct LibraryView {
    LibraryVersion version;
    Revision generation = 0;
    ResourceRegistry registry;
    std::map<DefinitionRef, std::vector<DefinitionRef>> bundleDependencies;
    LibraryStamp stamp() const { return {version, generation}; }
};

// Digest from the original request only, independently of batch/source access.
std::optional<std::string> libraryRequestDigest(const OperationRequest&, ResourceIssues&);

class LibraryStore {
public:
    static std::unique_ptr<LibraryStore> open(const std::filesystem::path& absoluteRoot,
                                             LibraryStoreOptions, ResourceIssues&);
    const std::filesystem::path& root() const { return root_; }
    const std::string& rootId() const { return rootId_; }
    std::optional<LibraryView> read(ResourceIssues&) const;

    // Query returns Unknown if absent, nullopt for IO or binding errors.
    // Commit returns nullopt + admission issues if no valid digest can be
    // formed. It repeats lookup under lock and accepts a null pin for retry.
    std::optional<OperationReceipt> lookup(const OperationKey&, ResourceIssues&) const;
    std::optional<OperationReceipt> commitImport(const OperationRequest&, const PinnedBatch&, ResourceIssues& admission) const;

    // Settings bootstrap only. Finalize a reviewed cutover with no intervening
    // generation publication. finalize must not reenter this store.
    bool finalizeCutover(const LibraryStamp&, const std::function<void()>& finalize, ResourceIssues&) const;

    // Startup-only legacy batch publication, no remote locator; strict insert
    // or exact reuse, never changes an existing logical ID's active selection.
    bool migratePrepared(const LibraryVersion&, const std::vector<PinnedBatch>&, ResourceIssues&) const;

private:
    LibraryStore(std::filesystem::path root, LibraryStoreOptions options)
        : root_(std::move(root)), options_(std::move(options)) {}
    std::filesystem::path root_;
    void verifyRoot() const;
    std::string rootId_;
    std::string directoryId_;
    LibraryStoreOptions options_;
};

// Shared implementation details for the separate settings write domain.
namespace storage_detail {
namespace fs = std::filesystem;
struct IoError : std::runtime_error { using std::runtime_error::runtime_error; };
struct OutcomeUnknown : IoError { using IoError::IoError; };
class DirectoryLock {
public:
    explicit DirectoryLock(const fs::path& lockFile);
    ~DirectoryLock();
    DirectoryLock(const DirectoryLock&) = delete;
    DirectoryLock& operator=(const DirectoryLock&) = delete;
private:
    struct Native;
    std::unique_ptr<Native> native_;
};
bool usableAbsolutePath(const fs::path&);
void ensureDirectory(const fs::path&);
void syncDirectory(const fs::path&);
std::optional<std::string> readRegular(const fs::path&, std::size_t maxBytes);
void replaceFile(const fs::path&, std::string_view, const StoreFault& = {});
} // namespace storage_detail

} // namespace pv
