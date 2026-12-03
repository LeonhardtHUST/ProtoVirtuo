#include "library_store.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <limits>
#include <random>
#include <set>
#include <system_error>

#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace pv {
namespace storage_detail {
namespace {
std::string uniqueId() {
    static std::atomic<std::uint64_t> seq{0};
    std::random_device rd;
    std::string entropy = std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count());
    entropy += ":" + std::to_string(++seq);
    for (int i = 0; i < 8; ++i) entropy += ":" + std::to_string(rd());
    return sha256(entropy);
}

void inject(const StoreFault& fault, StoreIoStep step) {
    if (fault && fault(step)) throw IoError("Injected filesystem failure");
}

#if defined(_WIN32)
[[noreturn]] void fail(const char* operation) {
    throw IoError(std::string(operation) + ": Win32 error " + std::to_string(GetLastError()));
}
struct File {
    HANDLE h = INVALID_HANDLE_VALUE;
    ~File() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
};
void requireRegular(const File& file) {
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileType(file.h) != FILE_TYPE_DISK || !GetFileInformationByHandle(file.h, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        throw IoError("Expected a regular store file");
}
void flush(const File& file) { if (!FlushFileBuffers(file.h)) fail("FlushFileBuffers"); }
#elif !defined(__EMSCRIPTEN__)
[[noreturn]] void fail(const char* operation) {
    const auto code = errno;
    throw IoError(std::string(operation) + ": " + std::generic_category().message(code));
}
struct File {
    int fd = -1;
    ~File() { if (fd >= 0) close(fd); }
};
void requireRegular(const File& file) {
    struct stat st{};
    if (fstat(file.fd, &st) || !S_ISREG(st.st_mode)) throw IoError("Expected a regular store file");
}
void flush(const File& file) {
    int rc;
    do { rc = fsync(file.fd); } while (rc && errno == EINTR);
    if (rc) fail("fsync");
}
#endif

class Stage {
public:
    explicit Stage(const fs::path& parent) : path(parent / (".pv-stage-" + uniqueId())) {}
    ~Stage() { if (owned) { std::error_code ec; fs::remove(path, ec); } }
    fs::path path;
    bool owned = false;
};

void writeStage(Stage& stage, std::string_view bytes, const StoreFault& fault, bool blob) {
#if defined(__EMSCRIPTEN__)
    throw IoError("Native durable storage is unavailable on this platform");
#else
    File file;
#if defined(_WIN32)
    file.h = CreateFileW(stage.path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file.h == INVALID_HANDLE_VALUE) fail("CreateFileW staging file");
#else
    file.fd = open(stage.path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (file.fd < 0) fail("open staging file");
#endif
    stage.owned = true;
    inject(fault, blob ? StoreIoStep::WriteBlob : StoreIoStep::WriteIndex);
    while (!bytes.empty()) {
        const auto count = std::min<std::size_t>(bytes.size(), 64 * 1024);
#if defined(_WIN32)
        DWORD n = 0;
        if (!WriteFile(file.h, bytes.data(), static_cast<DWORD>(count), &n, nullptr)) fail("WriteFile");
#else
        const auto n = write(file.fd, bytes.data(), count);
        if (n < 0) { if (errno == EINTR) continue; fail("write"); }
#endif
        if (!n) throw IoError("Short filesystem write");
        bytes.remove_prefix(static_cast<std::size_t>(n));
    }
    inject(fault, blob ? StoreIoStep::SyncBlob : StoreIoStep::SyncIndex);
    flush(file);
#if defined(_WIN32)
    const auto h = std::exchange(file.h, INVALID_HANDLE_VALUE);
    if (!CloseHandle(h)) fail("CloseHandle");
#else
    const auto fd = std::exchange(file.fd, -1);
    if (close(fd)) fail("close");
#endif
#endif
}

void installBlob(const fs::path& dest, std::string_view bytes, const StoreFault& fault) {
    const auto existing = readRegular(dest, bytes.size());
    if (existing) {
        if (*existing != bytes) throw IoError("Immutable blob does not match validated bytes");
        // An orphan can come from a prior interrupted publication; its bytes
        // were flushed before it received this name, but the name may not be.
    } else {
        Stage stage(dest.parent_path());
        writeStage(stage, bytes, fault, true);
        inject(fault, StoreIoStep::InstallBlob);
#if defined(_WIN32)
        if (!MoveFileExW(stage.path.c_str(), dest.c_str(), MOVEFILE_WRITE_THROUGH)) fail("MoveFileExW blob");
        stage.owned = false;
#elif !defined(__EMSCRIPTEN__)
        // No replace, even if a file appears outside the cooperative lock.
        if (link(stage.path.c_str(), dest.c_str())) fail("link immutable blob");
#endif
    }
    inject(fault, StoreIoStep::SyncBlobDirectory);
    syncDirectory(dest.parent_path());
}
} // namespace

struct DirectoryLock::Native {
#if !defined(__EMSCRIPTEN__)
    File file;
#endif
};

DirectoryLock::DirectoryLock(const fs::path& lockFile) : native_(std::make_unique<Native>()) {
#if defined(_WIN32)
    auto& file = native_->file;
    file.h = CreateFileW(lockFile.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                         nullptr, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file.h == INVALID_HANDLE_VALUE) fail("CreateFileW lock");
    requireRegular(file);
    OVERLAPPED range{};
    if (!LockFileEx(file.h, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &range)) fail("LockFileEx");
#elif !defined(__EMSCRIPTEN__)
    auto& file = native_->file;
    file.fd = open(lockFile.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (file.fd < 0) fail("open lock");
    requireRegular(file);
    int rc;
    do { rc = flock(file.fd, LOCK_EX); } while (rc && errno == EINTR);
    if (rc) fail("flock");
#else
    throw IoError("Native durable storage is unavailable on this platform");
#endif
}
DirectoryLock::~DirectoryLock() = default;

bool usableAbsolutePath(const fs::path& path) {
    return path.is_absolute() && path.native().find(fs::path::value_type{}) == fs::path::string_type::npos;
}

void syncDirectory(const fs::path& path) {
#if defined(_WIN32)
    // Win32 has no equivalent directory fsync API for general unprivileged
    // callers. Every publication uses same-directory MOVEFILE_WRITE_THROUGH.
    (void)path;
#elif !defined(__EMSCRIPTEN__)
    const File file{open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
    if (file.fd < 0) fail("open directory to sync");
    flush(file);
#else
    throw IoError("Native durable storage is unavailable on this platform");
#endif
}

void ensureDirectory(const fs::path& path) {
    if (fs::is_directory(fs::symlink_status(path))) {
        // Another opener may have created this entry but not synced its parent
        // yet. Adoption must not assume that the directory name is durable.
        if (path != path.parent_path()) syncDirectory(path.parent_path());
        return;
    }
    if (fs::exists(fs::symlink_status(path)) || path == path.parent_path())
        throw IoError("Expected a directory, not a file or symlink");
    ensureDirectory(path.parent_path());
    fs::create_directory(path); // false is fine if a concurrent opener made it
    if (!fs::is_directory(fs::symlink_status(path))) throw IoError("Expected a directory");
    syncDirectory(path.parent_path());
}

std::optional<std::string> readRegular(const fs::path& path, std::size_t maxBytes) {
#if defined(__EMSCRIPTEN__)
    throw IoError("Native durable storage is unavailable on this platform");
#else
    File file;
#if defined(_WIN32)
    file.h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                         nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (file.h == INVALID_HANDLE_VALUE) {
        if (GetLastError() == ERROR_FILE_NOT_FOUND) return std::nullopt;
        fail("CreateFileW read");
    }
#else
    file.fd = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (file.fd < 0) { if (errno == ENOENT) return std::nullopt; fail("open store file"); }
#endif
    requireRegular(file);
    std::string bytes;
    std::array<char, 8192> buffer{};
    for (;;) {
#if defined(_WIN32)
        DWORD n = 0;
        if (!ReadFile(file.h, buffer.data(), static_cast<DWORD>(buffer.size()), &n, nullptr)) fail("ReadFile");
#else
        const auto n = read(file.fd, buffer.data(), buffer.size());
        if (n < 0) { if (errno == EINTR) continue; fail("read"); }
#endif
        if (!n) return bytes;
        if (static_cast<std::size_t>(n) > maxBytes - bytes.size()) throw IoError("Store file exceeds its size limit");
        bytes.append(buffer.data(), static_cast<std::size_t>(n));
    }
#endif
}

void replaceFile(const fs::path& dest, std::string_view bytes, const StoreFault& fault) {
    Stage stage(dest.parent_path());
    writeStage(stage, bytes, fault, false);
    inject(fault, StoreIoStep::ReplaceIndex);
#if defined(_WIN32)
    if (!MoveFileExW(stage.path.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        fail("MoveFileExW replace");
#elif !defined(__EMSCRIPTEN__)
    if (rename(stage.path.c_str(), dest.c_str())) fail("rename index");
#endif
    stage.owned = false;
    try {
        inject(fault, StoreIoStep::SyncIndexDirectory);
        syncDirectory(dest.parent_path());
    } catch (const std::exception& e) {
        // Do not report a definite failure after crossing the publish point.
        throw OutcomeUnknown(e.what());
    }
}
} // namespace storage_detail

namespace {
using namespace storage_detail;
constexpr const char* kIndex = "index.v1.json";
constexpr const char* kLock = ".pv-library.lock";
constexpr auto kInternalBytes = std::numeric_limits<std::size_t>::max();

// Detect accidental live replacement of the root directory object itself.
// This is not a defence against a process rewriting our private tree while
// ignoring the lock or racing a path lookup.
std::string directoryIdentity(const fs::path& root) {
#if defined(_WIN32)
    const File file{CreateFileW(root.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    BY_HANDLE_FILE_INFORMATION info{};
    if (file.h == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(file.h, &info) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        throw IoError("Library root is no longer a real directory");
    return std::to_string(info.dwVolumeSerialNumber) + ":" + std::to_string(info.nFileIndexHigh) + ":" + std::to_string(info.nFileIndexLow);
#elif !defined(__EMSCRIPTEN__)
    struct stat st{};
    if (lstat(root.c_str(), &st) || !S_ISDIR(st.st_mode)) throw IoError("Library root is no longer a real directory");
    return std::to_string(st.st_dev) + ":" + std::to_string(st.st_ino);
#else
    throw IoError("Native durable storage is unavailable on this platform");
#endif
}

struct IndexError : std::runtime_error { using std::runtime_error::runtime_error; };
void requireIndex(bool cond, const char* message = "Malformed library index") {
    if (!cond) throw IndexError(message);
}
bool isDigest(std::string_view s) {
    return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}
bool isBundle(ResourceKind kind) {
    return kind == ResourceKind::CatalogBundle || kind == ResourceKind::AssemblyBundle;
}
const char* directory(ResourceKind kind) {
    if (kind == ResourceKind::Template) return "templates";
    if (kind == ResourceKind::Component) return "parts";
    return "bundles";
}
fs::path blobPath(const fs::path& root, const DefinitionRef& ref) {
    return root / directory(ref.kind) / (ref.contentHash + ".json");
}

Json wireNumber(Revision n) { return Json(static_cast<std::int64_t>(n)); }
Revision readNumber(const Json& value) {
    requireIndex(value.exactSafeInteger() && value.num() >= 0);
    return static_cast<Revision>(value.num());
}
DefinitionRef readRef(const Json& value) {
    DefinitionRef ref;
    requireIndex(readDefinitionRef(value, ref));
    return ref;
}
Json makeScope(const LibraryIdentity& scope) {
    Json value = Json::object();
    value.set("domain", "library");
    value.set("data_root_id", scope.dataRootId);
    return value;
}
Json makeLocator(const OperationKey& key) {
    Json value = Json::object();
    value.set("scope", makeScope(std::get<LibraryIdentity>(key.scope)));
    value.set("operation_id", key.id);
    return value;
}
bool validKey(const OperationKey& key) {
    const auto* scope = std::get_if<LibraryIdentity>(&key.scope);
    std::string wire;
    return scope && !scope->dataRootId.empty() && !key.id.empty() && makeLocator(key).canonicalize(wire);
}
Json makeReceipt(const OperationReceipt& receipt) {
    Json value = Json::object();
    value.set("receipt_version", kOperationReceiptVersion);
    value.set("locator", makeLocator(receipt.key));
    value.set("request_digest", *receipt.requestDigest);
    value.set("state", receipt.changed ? "committed" : "unchanged");
    value.set("changed", receipt.changed);
    value.set("before_revision", wireNumber(*receipt.before));
    value.set("after_revision", wireNumber(*receipt.after));
    value.set("result", receipt.result);
    return value;
}
OperationReceipt readReceipt(const Json& value, const LibraryVersion& version) {
    OperationReceipt receipt;
    const auto& locator = value["locator"];
    const auto& scope = locator["scope"];
    requireIndex(readNumber(value["receipt_version"]) == kOperationReceiptVersion && locator.size() == 2 &&
                 scope.size() == 2 && scope["domain"].str() == "library" && scope["data_root_id"].str() == version.dataRootId);
    receipt.key = {LibraryIdentity{version.dataRootId}, locator["operation_id"].str()};
    requireIndex(validKey(receipt.key) && isDigest(value["request_digest"].str()) && value["changed"].type() == Json::Bool);
    receipt.requestDigest = value["request_digest"].str();
    receipt.changed = value["changed"].boolean();
    receipt.state = receipt.changed ? CommitState::Committed : CommitState::Unchanged;
    receipt.before = readNumber(value["before_revision"]);
    receipt.after = readNumber(value["after_revision"]);
    requireIndex(value["state"].str() == (receipt.changed ? "committed" : "unchanged") &&
                 *receipt.after <= version.revision && *receipt.after == *receipt.before + (receipt.changed ? 1 : 0) &&
                 value["result"].isObject());
    receipt.result = value["result"];
    return receipt;
}

struct Index {
    LibraryVersion version;
    Revision generation = 0;
    std::map<DefinitionRef, ResourceOrigin> registrations;
    ActiveSelections selections;
    std::map<DefinitionRef, std::vector<DefinitionRef>> bundles;
    // Scope is the index's root ID; no cross-root sharing of this map.
    std::map<std::string, OperationReceipt> receipts;
};

std::optional<Index> loadIndex(const fs::path& root, const std::string& id = {}) {
    auto bytes = readRegular(root / kIndex, kInternalBytes);
    if (!bytes) {
        requireIndex(id.empty(), "The current library index disappeared");
        return std::nullopt;
    }
    Json doc;
    StrictJsonError error;
    requireIndex(Json::parseStrict(*bytes, doc, error, kInternalBytes));
    Index index;
    index.version.dataRootId = doc["data_root_id"].str();
    requireIndex(readNumber(doc["index_version"]) == 1 && isDigest(index.version.dataRootId));
    requireIndex(doc["bound_root"].str() == root.u8string(), "Library index belongs to a different directory; use an explicit import or offline recovery");
    requireIndex(id.empty() || id == index.version.dataRootId, "Library root identity changed while in use");
    index.generation = readNumber(doc["generation"]);
    index.version.revision = readNumber(doc["revision"]);
    requireIndex(index.generation >= index.version.revision);
    for (const char* key : {"registrations", "active", "bundle_dependencies", "receipts"}) requireIndex(doc[key].isArray());
    for (const auto& row : doc["registrations"].items()) {
        auto ref = readRef(row["ref"]);
        const auto& origin = row["origin"].str();
        requireIndex(origin == "user" || (origin == "bundle" && !isBundle(ref.kind)));
        requireIndex(index.registrations.emplace(std::move(ref), origin == "user" ? ResourceOrigin::User : ResourceOrigin::Bundle).second);
    }
    for (const auto& row : doc["active"].items()) {
        Json key = Json::object();
        key.set("kind", row["kind"]);
        key.set("id", row["id"]);
        key.set("variant", "default");
        key.set("content_hash", std::string(64, '0'));
        auto logical = logicalResource(readRef(key));
        requireIndex(row.has("ref"));
        std::optional<DefinitionRef> selection;
        if (!row["ref"].isNull()) {
            selection = readRef(row["ref"]);
            requireIndex(logicalResource(*selection) == logical);
        }
        requireIndex(index.selections.emplace(std::move(logical), std::move(selection)).second);
    }
    for (const auto& row : doc["bundle_dependencies"].items()) {
        auto owner = readRef(row["owner"]);
        requireIndex(isBundle(owner.kind) && index.registrations.count(owner) && row["refs"].isArray());
        std::vector<DefinitionRef> refs;
        for (const auto& ref : row["refs"].items()) {
            refs.push_back(readRef(ref));
            requireIndex(!isBundle(refs.back().kind));
        }
        requireIndex(index.bundles.emplace(std::move(owner), std::move(refs)).second);
    }
    for (const auto& row : doc["receipts"].items()) {
        auto receipt = readReceipt(row, index.version);
        auto key = receipt.key.id;
        requireIndex(index.receipts.emplace(std::move(key), std::move(receipt)).second);
    }
    return index;
}

void saveIndex(const fs::path& root, const Index& index, const StoreFault& fault) {
    Json doc = Json::object(), registrations = Json::array(), active = Json::array(), bundles = Json::array(), receipts = Json::array();
    doc.set("index_version", 1);
    doc.set("bound_root", root.u8string());
    doc.set("data_root_id", index.version.dataRootId);
    doc.set("generation", wireNumber(index.generation));
    doc.set("revision", wireNumber(index.version.revision));
    for (const auto& entry : index.registrations) {
        Json row = Json::object();
        row.set("ref", definitionRefJson(entry.first));
        row.set("origin", entry.second == ResourceOrigin::User ? "user" : "bundle");
        registrations.push(std::move(row));
    }
    for (const auto& entry : index.selections) {
        Json row = Json::object();
        auto logical = definitionRefJson({entry.first.first, entry.first.second, {}, "default"});
        row.set("kind", logical["kind"]);
        row.set("id", logical["id"]);
        row.set("ref", entry.second ? definitionRefJson(*entry.second) : Json());
        active.push(std::move(row));
    }
    for (const auto& entry : index.bundles) {
        Json row = Json::object(), refs = Json::array();
        row.set("owner", definitionRefJson(entry.first));
        for (const auto& ref : entry.second) refs.push(definitionRefJson(ref));
        row.set("refs", std::move(refs));
        bundles.push(std::move(row));
    }
    for (const auto& entry : index.receipts) receipts.push(makeReceipt(entry.second));
    doc.set("registrations", std::move(registrations));
    doc.set("active", std::move(active));
    doc.set("bundle_dependencies", std::move(bundles));
    doc.set("receipts", std::move(receipts));
    std::string bytes;
    requireIndex(doc.canonicalize(bytes));
    replaceFile(root / kIndex, bytes, fault);
}

using Staged = std::map<DefinitionRef, ResourceSnapshot>;

LibraryView recoverView(const fs::path& root, const Index& index, const LibraryStoreOptions& options, ResourceIssues& issues,
                        const Staged* candidate = nullptr) {
    LibraryView view{index.version, index.generation, {}, index.bundles};
    std::vector<RegistryEntry> entries;
    for (const auto& builtin : options.builtins) {
        requireIndex(bool(builtin), "Missing validated builtin snapshot");
        entries.push_back({builtin, ResourceOrigin::Builtin});
    }
    auto validation = options.recoveryValidation;
    validation.allowResolvedLegacy = true;
    validation.allowLegacyComponent = false;
    for (const auto& entry : index.registrations) {
        const auto& ref = entry.first;
        // Test staged projections as if read from the index on restart. This
        // uses T04's validator and never decodes the original import again.
        std::optional<std::string> installedBytes;
        std::string_view bytes;
        const auto staged = candidate ? candidate->find(ref) : Staged::const_iterator{};
        if (candidate && staged != candidate->end()) bytes = staged->second->canonicalBytes();
        else {
            requireIndex(fs::is_directory(fs::symlink_status(root / directory(ref.kind))), "Missing store blob directory");
            installedBytes = readRegular(blobPath(root, ref), kInternalBytes);
            requireIndex(installedBytes.has_value(), "Missing immutable blob");
            bytes = *installedBytes;
        }
        requireIndex(sha256(bytes) == ref.contentHash, "Damaged immutable blob");
        Json doc;
        StrictJsonError error;
        requireIndex(Json::parseStrict(bytes, doc, error, kInternalBytes), "Invalid immutable blob JSON");
        ResourceIssues check;
        const auto validated = validateResource(doc, check, validation);
        requireIndex(check.report().ok() && validated.root && validated.root->ref() == ref && validated.root->canonicalBytes() == bytes,
                     "Indexed blob fails the resource validator");
        if (isBundle(ref.kind)) {
            auto deps = index.bundles.find(ref);
            requireIndex(deps != index.bundles.end() && deps->second.size() == validated.dependencies.size(), "Missing bundle ownership");
            for (std::size_t i = 0; i != validated.dependencies.size(); ++i)
                requireIndex(deps->second[i] == validated.dependencies[i]->ref(), "Incorrect bundle ownership");
        }
        entries.push_back({validated.root, entry.second});
    }
    requireIndex(view.registry.scan(entries, index.selections, issues), "Invalid registry in library index");
    std::set<DefinitionRef> owned;
    for (const auto& bundle : index.bundles) for (const auto& dep : bundle.second) {
        requireIndex(bool(view.registry.exact(dep)), "Indexed dependency is missing");
        owned.insert(dep);
    }
    for (const auto& entry : index.registrations)
        if (entry.second == ResourceOrigin::Bundle) requireIndex(owned.count(entry.first) != 0, "Unowned bundle dependency");
    for (const auto& selection : index.selections)
        if (selection.second) requireIndex(bool(view.registry.exact(*selection.second)), "Indexed active ref is missing");
    return view;
}

void reportError(ResourceIssues& issues, const std::exception& error) {
    const auto* code = dynamic_cast<const OutcomeUnknown*>(&error) ? "LIBRARY_OUTCOME_UNKNOWN" :
                       dynamic_cast<const IndexError*>(&error) ? "LIBRARY_INDEX_INVALID" : "LIBRARY_IO";
    issues.add(code, "", error.what());
}

bool recoverableCandidate(const fs::path& root, const Index& index, const Staged& staged,
                          const LibraryStoreOptions& options, ResourceIssues& issues) {
    try {
        (void)recoverView(root, index, options, issues, &staged);
        return true;
    } catch (const IndexError& e) {
        issues.add("CANDIDATE_NOT_RECOVERABLE", "", e.what());
        return false;
    }
}

void publish(const fs::path& root, Index& index, const Staged& staged, const StoreFault& fault) {
    for (const auto& entry : staged) {
        const auto path = blobPath(root, entry.first);
        ensureDirectory(path.parent_path());
        installBlob(path, entry.second->canonicalBytes(), fault);
    }
    ++index.generation;
    saveIndex(root, index, fault);
}

OperationReceipt unknown(const OperationKey& key) {
    OperationReceipt r;
    r.key = key;
    return r;
}
} // namespace

std::optional<std::string> libraryRequestDigest(const OperationRequest& request, ResourceIssues& issues) {
    if (!validKey(request.key) || request.command != kLibraryCommitImportCommand || request.expectedRevision > kMaxWireInteger ||
        !request.planId || request.planId->empty() || !request.arguments.isObject() || request.arguments.size() != 0) {
        issues.add("INVALID_LIBRARY_REQUEST", "");
        return std::nullopt;
    }
    Json preimage = Json::object();
    preimage.set("digest_version", kOperationDigestVersion);
    preimage.set("command", request.command);
    preimage.set("scope", makeScope(std::get<LibraryIdentity>(request.key.scope)));
    preimage.set("expected_revision", wireNumber(request.expectedRevision));
    preimage.set("plan_id", *request.planId);
    preimage.set("arguments", request.arguments);
    std::string bytes;
    if (!preimage.canonicalize(bytes)) {
        issues.add("INVALID_LIBRARY_REQUEST", "");
        return std::nullopt;
    }
    return sha256(bytes);
}

std::unique_ptr<LibraryStore> LibraryStore::open(const fs::path& absoluteRoot, LibraryStoreOptions options, ResourceIssues& issues) {
    if (!usableAbsolutePath(absoluteRoot)) {
        issues.add("DATA_ROOT_NOT_ABSOLUTE", "");
        return {};
    }
    try {
        auto root = fs::weakly_canonical(absoluteRoot);
        if (root.filename().empty() && root != root.root_path()) root = root.parent_path();
        std::string unused;
        if (!Json(root.u8string()).canonicalize(unused)) throw IoError("Library root path is not UTF-8");
        ensureDirectory(root);
        const auto dirId = directoryIdentity(root);
        DirectoryLock lock(root / kLock);
        if (directoryIdentity(root) != dirId) throw IoError("Library directory replaced during open");
        syncDirectory(root);
        auto index = loadIndex(root);
        if (!index) {
            // Our initial index is published before any immutable data. Refuse
            // to silently reinitialize a store whose authoritative index is lost.
            for (const char* dir : {"parts", "templates", "bundles"}) {
                const auto path = root / dir;
                if (fs::exists(fs::symlink_status(path)) &&
                    (!fs::is_directory(fs::symlink_status(path)) || !fs::is_empty(path)))
                    throw IndexError("Resource directories are not empty but the library index is missing");
            }
            index.emplace();
            index->version.dataRootId = uniqueId();
            (void)recoverView(root, *index, options, issues);
            saveIndex(root, *index, options.fault);
        } else {
            (void)recoverView(root, *index, options, issues);
        }
        auto store = std::unique_ptr<LibraryStore>(new LibraryStore(std::move(root), std::move(options)));
        store->rootId_ = index->version.dataRootId;
        store->directoryId_ = dirId;
        return store;
    } catch (const std::exception& e) { reportError(issues, e); }
    return {};
}

void LibraryStore::verifyRoot() const {
    if (directoryIdentity(root_) != directoryId_) throw IoError("Library directory replaced while open");
}

std::optional<LibraryView> LibraryStore::read(ResourceIssues& issues) const {
    try {
        verifyRoot();
        DirectoryLock lock(root_ / kLock);
        verifyRoot();
        syncDirectory(root_);
        return recoverView(root_, *loadIndex(root_, rootId_), options_, issues);
    } catch (const std::exception& e) { reportError(issues, e); }
    return std::nullopt;
}

std::optional<OperationReceipt> LibraryStore::lookup(const OperationKey& key, ResourceIssues& issues) const {
    if (!validKey(key) || std::get<LibraryIdentity>(key.scope).dataRootId != rootId_) {
        issues.add("STALE_LIBRARY_BINDING", "/locator/scope");
        return std::nullopt;
    }
    try {
        verifyRoot();
        DirectoryLock lock(root_ / kLock);
        verifyRoot();
        // Also finishes a pending post-replace directory sync before returning a
        // durable success after a prior uncertain outcome.
        syncDirectory(root_);
        auto index = loadIndex(root_, rootId_);
        const auto entry = index->receipts.find(key.id);
        if (entry != index->receipts.end()) return entry->second;
        return unknown(key);
    } catch (const std::exception& e) { reportError(issues, e); }
    return std::nullopt;
}

bool LibraryStore::finalizeCutover(const LibraryStamp& reviewed, const std::function<void()>& finalize,
                                   ResourceIssues& issues) const {
    std::optional<DirectoryLock> lock;
    try {
        verifyRoot();
        lock.emplace(root_ / kLock);
        verifyRoot();
        syncDirectory(root_);
        const auto index = loadIndex(root_, rootId_);
        if (reviewed.version.dataRootId != index->version.dataRootId || reviewed.version.revision != index->version.revision ||
            reviewed.generation != index->generation) {
            issues.add("PENDING_DATA_ROOT_CHANGED", "/pending_data_root"); return false;
        }
        (void)recoverView(root_, *index, options_, issues);
        verifyRoot();
    } catch (const std::exception& e) { reportError(issues, e); return false; }
    // The callback publishes the separate settings file. Let its distinction
    // between a failure and a post-replace uncertain outcome reach bootstrap.
    finalize();
    return true;
}

std::optional<OperationReceipt> LibraryStore::commitImport(const OperationRequest& request, const PinnedBatch& batch,
                                                           ResourceIssues& admission) const {
    ResourceIssues issues;
    OperationReceipt receipt = unknown(request.key);
    auto reject = [&](bool uncertain = false) {
        receipt.state = uncertain ? CommitState::Unknown : CommitState::Failed;
        receipt.changed = false;
        receipt.before.reset();
        receipt.after.reset();
        receipt.result = Json::object();
        receipt.validation = issues.report();
        return receipt;
    };
    receipt.requestDigest = libraryRequestDigest(request, admission);
    if (!receipt.requestDigest) return std::nullopt;
    bool replayChecked = false;
    try {
        verifyRoot();
        DirectoryLock lock(root_ / kLock);
        verifyRoot();
        syncDirectory(root_);
        auto index = std::move(*loadIndex(root_, rootId_));
        if (std::get<LibraryIdentity>(request.key.scope).dataRootId != index.version.dataRootId) {
            issues.add("STALE_LIBRARY_BINDING", "/locator/scope"); return reject();
        }
        // This must precede all fresh CAS, plan, and source checks. In particular
        // an intervening no-op can have published a receipt without changing CAS.
        const auto replay = index.receipts.find(request.key.id);
        replayChecked = true;
        if (replay != index.receipts.end()) {
            if (replay->second.requestDigest == receipt.requestDigest) return replay->second;
            issues.add("OPERATION_ID_REUSED", "/locator/operation_id"); return reject();
        }
        if (request.expectedRevision != index.version.revision) {
            issues.add("STALE_LIBRARY_BINDING", "/expected_revision"); return reject();
        }
        if (!batch || *request.planId != batch->plan.id) {
            issues.add("PLAN_EXPIRED", "/plan_id"); return reject();
        }
        if (!recheckPreparedBatch(*batch, index.version, issues)) return reject();
        const auto current = recoverView(root_, index, options_, issues);
        for (const auto& choice : batch->plan.choices) {
            if (!(choice.activeBefore == current.registry.active(logicalResource(choice.incoming)))) {
                issues.add("ACTIVE_REF_CHANGED", "/choices"); return reject();
            }
        }
        if (batch->plan.choices.empty() || !batch->plan.choices.back().resultingRef) {
            issues.add("PREPARED_BATCH_MISMATCH", "/plan_id"); return reject();
        }
        const auto& rootRef = batch->descriptors.root->ref();
        const auto& installedRef = *batch->plan.choices.back().resultingRef;
        const bool installsRoot = installedRef == rootRef;
        const auto beforeRegistrations = index.registrations;
        const auto beforeSelections = index.selections;
        const auto beforeBundles = index.bundles;
        Staged staged;
        for (const auto& registration : batch->changes.registrations) {
            const auto& snapshot = registration.snapshot;
            const auto& ref = snapshot->ref();
            if (const auto exact = current.registry.exact(ref)) {
                if (exact->canonicalBytes() != snapshot->canonicalBytes()) {
                    issues.add("HASH_COLLISION", ""); return reject();
                }
                continue;
            }
            const auto origin = ref == rootRef ? ResourceOrigin::User : ResourceOrigin::Bundle;
            index.registrations.emplace(ref, origin);
            staged.emplace(ref, snapshot);
        }
        const auto resolves = [&](const DefinitionRef& ref) { return current.registry.exact(ref) || staged.count(ref); };
        if (!resolves(installedRef)) {
            issues.add("PREPARED_BATCH_MISMATCH", "/plan_id"); return reject();
        }
        // An explicit standalone import makes the resource user-owned even if
        // the blob already existed solely as a dependency of a catalog.
        if (installsRoot) {
            if (auto it = index.registrations.find(rootRef); it != index.registrations.end()) it->second = ResourceOrigin::User;
            if (isBundle(rootRef.kind) && index.registrations.count(rootRef)) {
                for (const auto& dep : batch->plan.dependencyClosure) if (!resolves(dep)) {
                    issues.add("PREPARED_BATCH_MISMATCH", "/dependency_closure"); return reject();
                }
                index.bundles[rootRef] = batch->plan.dependencyClosure;
            }
        }
        for (const auto& choice : batch->changes.selections) {
            if (current.registry.hasBuiltin(choice.first) && !(choice.second == current.registry.active(choice.first))) {
                issues.add("BUILTIN_ACTIVE_PROTECTED", "/choices"); return reject();
            }
            if (choice.second && !resolves(*choice.second)) {
                issues.add("PREPARED_BATCH_MISMATCH", "/choices"); return reject();
            }
            index.selections[choice.first] = choice.second;
        }
        // Compare persistent registration/ownership/intent, not the number of
        // disk writes. An exact but newly user-owned dependency is a change.
        const bool changed = index.registrations != beforeRegistrations || index.selections != beforeSelections || index.bundles != beforeBundles;
        if (changed && !canAdvanceRevision(index.version.revision)) {
            issues.add("REVISION_EXHAUSTED", "/expected_revision"); return reject();
        }
        if (!canAdvanceRevision(index.generation)) {
            issues.add("LIBRARY_GENERATION_EXHAUSTED", ""); return reject();
        }
        if (!recoverableCandidate(root_, index, staged, options_, issues)) return reject();
        verifyRoot();
        receipt.changed = changed;
        receipt.state = changed ? CommitState::Committed : CommitState::Unchanged;
        receipt.before = index.version.revision;
        if (changed) ++index.version.revision;
        receipt.after = index.version.revision;
        receipt.result.set("ref", definitionRefJson(installedRef));
        receipt.result.set("input_digest", batch->plan.inputDigest);
        receipt.result.set("normalized_digest", batch->plan.normalizedDigest);
        index.receipts.emplace(request.key.id, receipt);
        publish(root_, index, staged, options_.fault);
        return receipt;
    } catch (const std::exception& e) {
        reportError(issues, e);
        return reject(!replayChecked || dynamic_cast<const OutcomeUnknown*>(&e) != nullptr);
    }
}

bool LibraryStore::migratePrepared(const LibraryVersion& expected, const std::vector<PinnedBatch>& batches, ResourceIssues& issues) const {
    try {
        verifyRoot();
        DirectoryLock lock(root_ / kLock);
        verifyRoot();
        syncDirectory(root_);
        auto index = std::move(*loadIndex(root_, rootId_));
        if (expected.dataRootId != index.version.dataRootId || expected.revision != index.version.revision) {
            issues.add("STALE_LIBRARY_BINDING", "/expected"); return false;
        }
        const auto current = recoverView(root_, index, options_, issues);
        Staged staged;
        std::map<LogicalResource, DefinitionRef> newLogical;
        for (const auto& batch : batches) {
            if (!batch || !std::holds_alternative<PathResource>(batch->source)) {
                issues.add("INVALID_LEGACY_MIGRATION_BATCH", "/source"); return false;
            }
            if (!recheckPreparedBatch(*batch, index.version, issues)) return false;
            const auto& snapshot = batch->descriptors.root;
            const auto& ref = snapshot->ref();
            if (ref.kind != ResourceKind::Component || batch->plan.choices.size() != 1 ||
                !(batch->plan.choices.front().incoming == ref) ||
                !(batch->plan.choices.front().resultingRef == std::optional<DefinitionRef>(ref)) ||
                snapshot->projection()["compatibility"]["legacy_type"].str().empty()) {
                issues.add("INVALID_LEGACY_MIGRATION_BATCH", "/plan_id"); return false;
            }
            if (const auto exact = current.registry.exact(ref)) {
                if (exact->canonicalBytes() != snapshot->canonicalBytes()) {
                    issues.add("HASH_COLLISION", ""); return false;
                }
                continue;
            }
            const auto logical = logicalResource(ref);
            const auto inserted = newLogical.emplace(logical, ref);
            if (snapshot->requestsLegacyOverrideReview() || current.registry.occupied(logical) ||
                (!inserted.second && !(inserted.first->second == ref))) {
                issues.add("LEGACY_MIGRATION_CONFLICT", "/source", ref.id); return false;
            }
            if (!inserted.second && staged.at(ref)->canonicalBytes() != snapshot->canonicalBytes()) {
                issues.add("HASH_COLLISION", ""); return false;
            }
            staged.emplace(ref, snapshot);
            index.registrations.emplace(ref, ResourceOrigin::User);
            // Never replace an explicit inactive decision, even if the ID has
            // no installed candidates yet.
            index.selections.emplace(logical, ref);
        }
        if (staged.empty()) return true;
        if (!canAdvanceRevision(index.version.revision) || !canAdvanceRevision(index.generation)) {
            issues.add("REVISION_EXHAUSTED", "/expected_revision"); return false;
        }
        if (!recoverableCandidate(root_, index, staged, options_, issues)) return false;
        verifyRoot();
        ++index.version.revision;
        publish(root_, index, staged, options_.fault);
        return true;
    } catch (const std::exception& e) { reportError(issues, e); }
    return false;
}

} // namespace pv
