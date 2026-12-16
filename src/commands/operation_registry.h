// ProtoVirtuo — document operation registry (T14C).
//
// The registry is the durable half of a document command: a structural target
// binding `(server instance, document uid, epoch, revision)`, the operation
// locator `{scope, operation_id}`, request digest v1, the ledger of receipts and
// the admission rules that make replay idempotent:
//
//   * the same locator + the same request digest replays the recorded receipt
//     and never runs the command again;
//   * the same locator + a different digest is rejected with
//     `OPERATION_ID_REUSED` before any stale-revision or source check;
//   * a cancelled queued operation is terminal and the writer must not publish
//     a change for it afterwards;
//   * successful receipts are durable in the T05 native store root, so a receipt
//     can still be queried by its original locator after a restart.
//
// The registry owns no parser and no document mutation: it is a value/state
// machine that the command layer (CommandService) and the MCP/agent adapters
// drive. Header-only, like the T14A command service, because the shared CMake
// source list is not part of this task's lease.
#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "commands/command_types.h"
#include "json.h"
#include "resources/resource_validation.h"

#if defined(PV_NATIVE_STORAGE)
#include "storage/library_store.h"
#endif

namespace pv {

// ---------------------------------------------------------------------------
// Target binding and locators
// ---------------------------------------------------------------------------

// The explicit target a caller bound before a document command. It is never
// derived from GUI focus: a caller that lost its target fails instead of
// editing whatever the app happens to show now.
struct DocumentTarget {
    std::string instanceId;
    std::string documentUid;
    std::string epoch;
    Revision revision = 0;

    bool valid() const { return !instanceId.empty() && !documentUid.empty() && !epoch.empty(); }
    DocumentIdentity identity() const { return DocumentIdentity{instanceId, documentUid, epoch}; }
    bool operator==(const DocumentTarget& other) const {
        return instanceId == other.instanceId && documentUid == other.documentUid &&
               epoch == other.epoch && revision == other.revision;
    }
    bool operator!=(const DocumentTarget& other) const { return !(*this == other); }
};

namespace registry_detail {

inline bool validComponent(const std::string& s) {
    if (s.empty() || s.size() > 256) return false;
    for (unsigned char c : s)
        if (c < 0x20 || c == 0x7f || c == '"' || c == '\\') return false;
    return true;
}

inline Json wireNumber(Revision revision) { return Json(static_cast<int64_t>(revision)); }

inline Json optionalNumber(const std::optional<Revision>& revision) {
    return revision ? wireNumber(*revision) : Json();
}

inline std::optional<Revision> readRevision(const Json& value) {
    if (!value.isNumber() || !value.exactSafeInteger() || value.num() < 0) return std::nullopt;
    return static_cast<Revision>(value.num());
}

inline Json scopeJson(const DocumentIdentity& identity) {
    Json scope = Json::object();
    scope.set("domain", "document");
    scope.set("instance_id", identity.instanceId);
    scope.set("document_uid", identity.uid);
    scope.set("epoch", identity.epoch);
    return scope;
}

inline Json scopeJson(const LibraryIdentity& identity) {
    Json scope = Json::object();
    scope.set("domain", "library");
    scope.set("data_root_id", identity.dataRootId);
    return scope;
}

inline Json locatorJson(const OperationKey& key) {
    Json locator = Json::object();
    if (const auto* document = std::get_if<DocumentIdentity>(&key.scope)) locator.set("scope", scopeJson(*document));
    else if (const auto* library = std::get_if<LibraryIdentity>(&key.scope)) locator.set("scope", scopeJson(*library));
    locator.set("operation_id", key.id);
    return locator;
}

inline bool scopeFromJson(const Json& value, OperationScope& scope, std::string* error) {
    if (!value.isObject() || !value["domain"].isString()) {
        if (error) *error = "INVALID_OPERATION_LOCATOR";
        return false;
    }
    const std::string domain = value["domain"].str();
    if (domain == "document") {
        DocumentIdentity identity;
        identity.instanceId = value["instance_id"].str();
        identity.uid = value["document_uid"].str();
        identity.epoch = value["epoch"].str();
        if (!validComponent(identity.instanceId) || !validComponent(identity.uid) || !validComponent(identity.epoch)) {
            if (error) *error = "INVALID_OPERATION_LOCATOR";
            return false;
        }
        scope = identity;
        return true;
    }
    if (domain == "library") {
        LibraryIdentity identity;
        identity.dataRootId = value["data_root_id"].str();
        if (!validComponent(identity.dataRootId)) {
            if (error) *error = "INVALID_OPERATION_LOCATOR";
            return false;
        }
        scope = identity;
        return true;
    }
    if (error) *error = "INVALID_OPERATION_LOCATOR";
    return false;
}

inline bool keyFromJson(const Json& value, OperationKey& key, std::string* error) {
    if (!value.isObject()) {
        if (error) *error = "INVALID_OPERATION_LOCATOR";
        return false;
    }
    OperationScope scope;
    if (!scopeFromJson(value["scope"], scope, error)) return false;
    const std::string id = value["operation_id"].str();
    if (!validComponent(id)) {
        if (error) *error = "INVALID_OPERATION_LOCATOR";
        return false;
    }
    key.scope = std::move(scope);
    key.id = id;
    return true;
}

inline long long nowMs() {
    using namespace std::chrono;
    return static_cast<long long>(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

inline std::string randomId() {
    std::random_device random;
    static constexpr char hex[] = "0123456789abcdef";
    std::string id;
    id.reserve(32);
    for (int i = 0; i < 8; ++i) {
        const unsigned value = random();
        for (int shift = 0; shift < 16; shift += 4) id += hex[(value >> shift) & 15];
    }
    return id;
}

}  // namespace registry_detail

// Structural ordering for the ledger's in-memory map. The wire locator is never
// built by concatenation; this comparator only needs a strict weak order.
struct OperationKeyLess {
    static int domain(const OperationScope& scope) {
        if (std::holds_alternative<DocumentIdentity>(scope)) return 0;
        if (std::holds_alternative<LibraryIdentity>(scope)) return 1;
        return 2;
    }
    static int compare(const std::string& a, const std::string& b) { return a < b ? -1 : (a > b ? 1 : 0); }
    bool operator()(const OperationKey& a, const OperationKey& b) const {
        const int da = domain(a.scope), db = domain(b.scope);
        if (da != db) return da < db;
        if (const auto* x = std::get_if<DocumentIdentity>(&a.scope)) {
            const auto* y = std::get_if<DocumentIdentity>(&b.scope);
            if (const int c = compare(x->instanceId, y->instanceId)) return c < 0;
            if (const int c = compare(x->uid, y->uid)) return c < 0;
            if (const int c = compare(x->epoch, y->epoch)) return c < 0;
        } else if (const auto* x = std::get_if<LibraryIdentity>(&a.scope)) {
            const auto* y = std::get_if<LibraryIdentity>(&b.scope);
            if (const int c = compare(x->dataRootId, y->dataRootId)) return c < 0;
        }
        return a.id < b.id;
    }
};

// A fresh operation id for a caller that has no durable one (the bridge proxy
// reuses the same id when it retries a request whose response was lost).
inline std::string newOperationId() { return registry_detail::randomId(); }

inline Json documentTargetJson(const DocumentTarget& target) {
    Json value = Json::object();
    value.set("instance_id", target.instanceId);
    value.set("document_uid", target.documentUid);
    value.set("epoch", target.epoch);
    value.set("revision", registry_detail::wireNumber(target.revision));
    return value;
}

inline bool documentTargetFromJson(const Json& value, DocumentTarget& target, std::string* error) {
    if (!value.isObject()) {
        if (error) *error = "INVALID_TARGET";
        return false;
    }
    DocumentTarget parsed;
    parsed.instanceId = value["instance_id"].str();
    parsed.documentUid = value["document_uid"].str();
    parsed.epoch = value["epoch"].str();
    if (!parsed.valid() || !value["revision"].isNumber() || !value["revision"].exactSafeInteger() ||
        value["revision"].num() < 0) {
        if (error) *error = "INVALID_TARGET";
        return false;
    }
    parsed.revision = static_cast<Revision>(value["revision"].num());
    target = std::move(parsed);
    return true;
}

// Digest v1: lowercase SHA-256 of the RFC 8785 encoding of
// {digest_version,command,scope,expected_revision,plan_id,arguments}. It is
// computed from the original typed request only: no source is opened, no plan
// is dereferenced and no mutable default is injected.
inline std::optional<std::string> operationRequestDigest(const OperationRequest& request, std::string* error) {
    auto fail = [&](const char* code) -> std::optional<std::string> {
        if (error) *error = code;
        return std::nullopt;
    };
    if (!registry_detail::validComponent(request.key.id) || request.command.empty() ||
        request.command.size() > 128 || request.expectedRevision > kMaxWireInteger ||
        !request.arguments.isObject())
        return fail("INVALID_OPERATION_REQUEST");
    Json preimage = Json::object();
    preimage.set("digest_version", kOperationDigestVersion);
    preimage.set("command", request.command);
    if (const auto* document = std::get_if<DocumentIdentity>(&request.key.scope))
        preimage.set("scope", registry_detail::scopeJson(*document));
    else if (const auto* library = std::get_if<LibraryIdentity>(&request.key.scope))
        preimage.set("scope", registry_detail::scopeJson(*library));
    else
        return fail("INVALID_OPERATION_SCOPE");
    preimage.set("expected_revision", registry_detail::wireNumber(request.expectedRevision));
    if (request.planId) preimage.set("plan_id", *request.planId);
    else preimage.set("plan_id", Json());
    preimage.set("arguments", request.arguments);
    std::string bytes;
    if (!preimage.canonicalize(bytes)) return fail("INVALID_OPERATION_REQUEST");
    return sha256(bytes);
}

// ---------------------------------------------------------------------------
// Command identifiers
// ---------------------------------------------------------------------------

// Maps an MCP tool name to the stable CommandService command id that the request
// digest hashes. Read-only tools have no document command id: they never reach
// the registry. One table so the MCP server and the agent bridge agree.
inline const char* documentCommandId(const std::string& tool) {
    static const std::pair<const char*, const char*> kTable[] = {
        {"new_design", "document.new_design"},
        {"open_design", "document.open_design"},
        {"load_example", "document.load_example"},
        {"add_part", "document.add_part"},
        {"set_part_properties", "document.set_part_properties"},
        {"move_part", "document.move_part"},
        {"attach_probe", "document.attach_probe"},
        {"set_project_mode", "document.set_project_mode"},
        {"set_wire_style", "document.set_wire_style"},
        {"place_on_breadboard", "document.place_on_breadboard"},
        {"remove_part", "document.remove_part"},
        {"connect", "document.connect"},
        {"tidy_wires", "document.tidy_wires"},
        {"remove_wire", "document.remove_wire"},
        {"autoroute", "document.autoroute"},
        {"add_spec", "document.add_spec"},
        {"remove_spec", "document.remove_spec"},
        {"save_design", "document.save_design"},
    };
    for (const auto& row : kTable)
        if (tool == row.first) return row.second;
    return nullptr;
}

inline bool isDocumentCommandTool(const std::string& tool) { return documentCommandId(tool) != nullptr; }

// ---------------------------------------------------------------------------
// Receipts
// ---------------------------------------------------------------------------

// Registry-side record: the wire receipt from the contract plus evidence that is
// never exposed as part of the receipt (command id, snapshot digest, failure code).
struct DocumentOperationRecord {
    OperationKey key;
    std::string command;
    std::optional<std::string> requestDigest;
    CommitState state = CommitState::Unknown;
    bool changed = false;
    std::optional<Revision> before;
    std::optional<Revision> after;
    std::optional<DocumentTarget> replacementTarget;  // replacement_stamp for open/new
    std::optional<std::string> snapshotDigest;        // post-commit evidence, durable
    std::string code;                                 // failure code, not a receipt field
    // Original tool payload, replayable while this instance lives. Never
    // serialized: a result can name an absolute user path and the rules forbid
    // writing user data into evidence.
    std::string resultText;
    Json resultValue;
    long long recordedAtMs = 0;
    bool loadedFromJournal = false;                   // came from a previous process
    bool cancelRequested = false;                     // internal, never serialized
    // Save/export receipts are explicit filesystem writes: replayable while the
    // instance lives, but not promised durably (the artifact is the evidence).
    bool persistable = true;

    bool terminal() const {
        return state == CommitState::Committed || state == CommitState::Unchanged ||
               state == CommitState::Failed || state == CommitState::Cancelled ||
               state == CommitState::Unknown;
    }
    bool succeeded() const { return state == CommitState::Committed || state == CommitState::Unchanged; }
};

inline const char* commitStateName(CommitState state) {
    switch (state) {
        case CommitState::Unchanged: return "unchanged";
        case CommitState::Queued: return "queued";
        case CommitState::Running: return "running";
        case CommitState::Committed: return "committed";
        case CommitState::Failed: return "failed";
        case CommitState::Cancelled: return "cancelled";
        case CommitState::Unknown: return "unknown";
    }
    return "unknown";
}

inline std::optional<CommitState> commitStateFromName(const std::string& name) {
    if (name == "unchanged") return CommitState::Unchanged;
    if (name == "queued") return CommitState::Queued;
    if (name == "running") return CommitState::Running;
    if (name == "committed") return CommitState::Committed;
    if (name == "failed") return CommitState::Failed;
    if (name == "cancelled") return CommitState::Cancelled;
    if (name == "unknown") return CommitState::Unknown;
    return std::nullopt;
}

// Wire receipt exactly as the contract defines it: receipt_version, locator,
// request_digest, state, changed, before_revision, after_revision and, for a
// replacement, replacement_stamp.
inline Json receiptJson(const DocumentOperationRecord& record) {
    Json value = Json::object();
    value.set("receipt_version", kOperationReceiptVersion);
    value.set("locator", registry_detail::locatorJson(record.key));
    if (record.requestDigest) value.set("request_digest", *record.requestDigest);
    else value.set("request_digest", Json());
    value.set("state", commitStateName(record.state));
    value.set("changed", record.changed);
    value.set("before_revision", registry_detail::optionalNumber(record.before));
    value.set("after_revision", registry_detail::optionalNumber(record.after));
    if (record.replacementTarget) {
        Json stamp = Json::object();
        stamp.set("scope", registry_detail::scopeJson(record.replacementTarget->identity()));
        stamp.set("revision", 0);
        value.set("replacement_stamp", stamp);
    }
    return value;
}

// ---------------------------------------------------------------------------
// The ledger
// ---------------------------------------------------------------------------

// Thread-safe because the live bridge serves several connections: admission,
// query and cancel run on the connection thread, the commit and its receipt
// publication run on the GUI main thread.
class OperationLedger {
public:
    enum class AdmitStatus { Fresh, Replay, Reused, InFlight, Full };

    struct Admission {
        AdmitStatus status = AdmitStatus::Fresh;
        DocumentOperationRecord record;
        std::string error;  // OPERATION_ID_REUSED / OPERATION_LOCATOR_FULL / invalid request
        bool ok() const { return status == AdmitStatus::Fresh || status == AdmitStatus::Replay; }
    };

    struct Options {
        // Absolute T05 data-root directory for durable receipts; empty = memory only.
        std::filesystem::path storeDir;
        // Admitted locators kept by this server instance (contract: cap admission,
        // never silently evict a known locator).
        std::size_t capacity = 4096;
    };

    struct CancelResult {
        enum class Status { Cancelled, Requested, AlreadyTerminal, NotFound } status = Status::NotFound;
        DocumentOperationRecord record;
    };

    static std::shared_ptr<OperationLedger> open(Options options, std::string* error) {
        auto ledger = std::shared_ptr<OperationLedger>(new OperationLedger(std::move(options)));
        ledger->load(error);
        return ledger;
    }

    const std::string& instanceId() const { return instanceId_; }
    const std::string& storeDir() const { return storeDir_; }
    std::string loadError() const { return loadError_; }

    // Admission compares the digest with the stored one BEFORE any stale
    // revision, source revalidation or plan-expiry check.
    Admission admit(const OperationRequest& request) {
        Admission admission;
        std::string digestError;
        auto digest = operationRequestDigest(request, &digestError);
        if (!digest) {
            admission.status = AdmitStatus::Full;
            admission.error = digestError.empty() ? "INVALID_OPERATION_REQUEST" : digestError;
            return admission;
        }
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = records_.find(request.key);
        if (found != records_.end()) {
            const DocumentOperationRecord& existing = found->second;
            admission.record = existing;
            if (existing.requestDigest && *existing.requestDigest != *digest) {
                admission.status = AdmitStatus::Reused;
                admission.error = "OPERATION_ID_REUSED";
                return admission;
            }
            if (!existing.terminal()) {
                admission.status = AdmitStatus::InFlight;
                return admission;
            }
            admission.status = AdmitStatus::Replay;
            return admission;
        }
        if (records_.size() >= options_.capacity) {
            admission.status = AdmitStatus::Full;
            admission.error = "OPERATION_LOCATOR_FULL";
            return admission;
        }
        DocumentOperationRecord record;
        record.key = request.key;
        record.command = request.command;
        record.requestDigest = *digest;
        record.state = CommitState::Queued;
        record.before = request.expectedRevision;
        record.recordedAtMs = registry_detail::nowMs();
        records_.emplace(record.key, record);
        admission.status = AdmitStatus::Fresh;
        admission.record = record;
        return admission;
    }

    // The writer marks the operation running immediately before it may publish.
    // A cancellation that won the race makes this fail, so no late write happens.
    bool begin(const OperationKey& key, std::optional<Revision> before) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto found = records_.find(key);
        if (found == records_.end()) return false;
        if (found->second.cancelRequested || found->second.state == CommitState::Cancelled) return false;
        found->second.state = CommitState::Running;
        if (before) found->second.before = before;
        return true;
    }

    bool cancelRequested(const OperationKey& key) const {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = records_.find(key);
        return found != records_.end() && found->second.cancelRequested;
    }

    // Terminal publication. Returns the recorded receipt (exactly what a replay of
    // the same locator+digest returns). A duplicate publication cannot replace an
    // already recorded terminal success.
    DocumentOperationRecord complete(DocumentOperationRecord record) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto found = records_.find(record.key);
            if (found != records_.end() && found->second.succeeded() && !found->second.loadedFromJournal) {
                record = found->second;
                condition_.notify_all();
                return record;
            }
            if (record.recordedAtMs == 0) record.recordedAtMs = registry_detail::nowMs();
            records_[record.key] = record;
            if (record.succeeded() && record.persistable) dirty_ = true;
        }
        condition_.notify_all();
        return record;
    }

    // Cancellation. A queued operation becomes terminal at once: the writer will
    // never publish for it. A running operation has already crossed the admission
    // boundary, so cancellation is only a request; the writer checks it under its
    // publication lock and, if it already published, the caller gets that
    // terminal receipt instead.
    CancelResult cancel(const OperationKey& key) {
        CancelResult result;
        std::unique_lock<std::mutex> lock(mutex_);
        auto found = records_.find(key);
        if (found == records_.end()) return result;
        DocumentOperationRecord& record = found->second;
        if (record.terminal()) {
            result.status = CancelResult::Status::AlreadyTerminal;
            result.record = record;
            return result;
        }
        record.cancelRequested = true;
        record.state = CommitState::Cancelled;
        record.changed = false;
        record.recordedAtMs = registry_detail::nowMs();
        result.status = CancelResult::Status::Cancelled;
        result.record = record;
        lock.unlock();
        condition_.notify_all();
        return result;
    }

    // Post-commit evidence (the canonical snapshot digest) is attached to an
    // already recorded receipt; it never changes the receipt state.
    void annotateSnapshot(const OperationKey& key, std::string digest) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto found = records_.find(key);
        if (found == records_.end() || !found->second.succeeded()) return;
        if (found->second.snapshotDigest) return;
        found->second.snapshotDigest = std::move(digest);
        if (found->second.persistable) dirty_ = true;
    }

    // Bounded wait for a terminal receipt (a duplicate request that arrived while
    // the first one was still running). A timeout is not a failure: the caller
    // reports the still-running state and queries the original locator again.
    std::optional<DocumentOperationRecord> waitForTerminal(const OperationKey& key, int timeoutMs) const {
        std::unique_lock<std::mutex> lock(mutex_);
        condition_.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&] {
            const auto found = records_.find(key);
            return found == records_.end() || found->second.terminal();
        });
        const auto found = records_.find(key);
        if (found == records_.end()) return std::nullopt;
        return found->second;
    }

    std::optional<DocumentOperationRecord> query(const OperationKey& key) const {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = records_.find(key);
        if (found == records_.end()) return std::nullopt;
        return found->second;
    }

    std::size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return records_.size();
    }

    std::size_t durableCount() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::size_t count = 0;
        for (const auto& row : records_)
            if (row.second.succeeded()) ++count;
        return count;
    }

    bool dirty() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return dirty_;
    }

    // Atomic, coalescing publication of the durable receipts. Re-reads the journal
    // under the cross-process lock and merges: two processes sharing one T05 data
    // root must not erase each other's committed receipts.
    bool persist(std::string* error) {
        if (error) error->clear();
#if defined(PV_NATIVE_STORAGE)
        if (storeDir_.empty()) return true;
        try {
            storage_detail::ensureDirectory(storeDir_);
            storage_detail::DirectoryLock lock(std::filesystem::path(storeDir_) / ".lock");
            std::string journalError;
            auto merged = loadJournalFiles(&journalError);
            if (!journalError.empty()) throw std::runtime_error(journalError);
            {
                std::lock_guard<std::mutex> guard(mutex_);
                for (const auto& row : records_) {
                    const auto& record = row.second;
                    if (!record.succeeded() || !record.persistable) continue;
                    auto existing = merged.find(row.first);
                    if (existing == merged.end() || existing->second.recordedAtMs <= record.recordedAtMs)
                        merged[row.first] = record;
                    dirty_ = false;
                }
                dirty_ = false;
            }
            writeJournal(merged);
            return true;
        } catch (const std::exception& e) {
            if (error) *error = e.what();
            return false;
        }
#else
        (void)error;
        return true;
#endif
    }

    // Test/diagnostic: forget every in-memory receipt (durable journal untouched).
    void clearMemory() {
        std::lock_guard<std::mutex> lock(mutex_);
        records_.clear();
        dirty_ = false;
    }

    std::map<OperationKey, DocumentOperationRecord, OperationKeyLess> records() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return records_;
    }

private:
    explicit OperationLedger(Options options) : options_(std::move(options)) {
        storeDir_ = options_.storeDir.empty() ? std::string() : options_.storeDir.u8string();
    }

    void load(std::string* error) {
        if (error) error->clear();
        instanceId_ = registry_detail::randomId();
        if (storeDir_.empty()) return;
#if defined(PV_NATIVE_STORAGE)
        try {
            storage_detail::ensureDirectory(storeDir_);
            storage_detail::DirectoryLock lock(std::filesystem::path(storeDir_) / ".lock");
            // A durable server-instance id keeps the locator stable across a
            // restart, so a retried operation replays instead of applying twice.
            const auto instancePath = std::filesystem::path(storeDir_) / "instance.v1.json";
            if (const auto bytes = storage_detail::readRegular(instancePath, 64 * 1024)) {
                Json doc;
                StrictJsonError strict;
                const bool parsed = Json::parseStrict(*bytes, doc, strict, 64 * 1024);
                const std::string id = parsed ? doc["instance_id"].str() : std::string();
                if (!registry_detail::validComponent(id))
                    throw std::runtime_error("Invalid document operation instance record");
                instanceId_ = id;
            } else {
                Json doc = Json::object();
                doc.set("format", "protovirtuo-document-operations-instance");
                doc.set("version", 1);
                doc.set("instance_id", instanceId_);
                std::string encoded;
                if (!doc.canonicalize(encoded)) throw std::runtime_error("Invalid document operation instance record");
                storage_detail::replaceFile(instancePath, encoded);
            }
            std::string journalError;
            auto loaded = loadJournalFiles(&journalError);
            if (!journalError.empty()) throw std::runtime_error(journalError);
            std::lock_guard<std::mutex> guard(mutex_);
            for (auto& row : loaded) records_.emplace(row.first, std::move(row.second));
            dirty_ = false;
        } catch (const std::exception& e) {
            loadError_ = e.what();
            if (error) *error = loadError_;
        }
#endif
    }

#if defined(PV_NATIVE_STORAGE)
    std::map<OperationKey, DocumentOperationRecord, OperationKeyLess> loadJournalFiles(std::string* error) const {
        std::map<OperationKey, DocumentOperationRecord, OperationKeyLess> out;
        const auto path = std::filesystem::path(storeDir_) / "document-operations.v1.json";
        const auto bytes = storage_detail::readRegular(path, 64 * 1024 * 1024);
        if (!bytes) return out;
        Json doc;
        StrictJsonError strict;
        if (!Json::parseStrict(*bytes, doc, strict, 64 * 1024 * 1024) || !doc.isObject() ||
            doc["format"].str() != "protovirtuo-document-operations" || doc["version"].num() != 1 ||
            !doc["receipts"].isArray()) {
            if (error) *error = "INVALID_DOCUMENT_OPERATION_JOURNAL";
            return out;
        }
        for (const auto& row : doc["receipts"].items()) {
            DocumentOperationRecord record;
            std::string issue;
            if (!recordFromJournalRow(row, record, &issue)) {
                if (error) *error = "INVALID_DOCUMENT_OPERATION_JOURNAL: " + issue;
                out.clear();
                return out;
            }
            out.emplace(record.key, std::move(record));
        }
        return out;
    }

    static bool recordFromJournalRow(const Json& row, DocumentOperationRecord& record, std::string* issue) {
        auto fail = [&](const char* code) {
            if (issue) *issue = code;
            return false;
        };
        if (!row.isObject() || !row["scope"].isObject() || !row["operation_id"].isString() ||
            !row["command"].isString() || !row["request_digest"].isString() ||
            !row["state"].isString() || row["changed"].type() != Json::Bool)
            return fail("shape");
        OperationKey key;
        if (!registry_detail::scopeFromJson(row["scope"], key.scope, issue)) return fail("scope");
        key.id = row["operation_id"].str();
        if (!registry_detail::validComponent(key.id)) return fail("operation_id");
        const auto state = commitStateFromName(row["state"].str());
        if (!state || !(*state == CommitState::Committed || *state == CommitState::Unchanged))
            return fail("state");
        record.key = std::move(key);
        record.command = row["command"].str();
        record.requestDigest = row["request_digest"].str();
        record.state = *state;
        record.changed = row["changed"].boolean();
        record.before = registry_detail::readRevision(row["before_revision"]);
        record.after = registry_detail::readRevision(row["after_revision"]);
        if (row.has("snapshot_digest") && row["snapshot_digest"].isString())
            record.snapshotDigest = row["snapshot_digest"].str();
        if (row.has("replacement_stamp")) {
            const Json& stamp = row["replacement_stamp"];
            DocumentTarget target;
            std::string targetError;
            if (!stamp.isObject() || !stamp["scope"].isObject() ||
                !documentTargetFromJson(scopeWithRevision(stamp["scope"]), target, &targetError))
                return fail("replacement_stamp");
            target.revision = 0;
            record.replacementTarget = target;
        }
        if (row.has("recorded_at") && row["recorded_at"].isNumber())
            record.recordedAtMs = static_cast<long long>(row["recorded_at"].num());
        record.loadedFromJournal = true;
        return true;
    }

    // Builds the target JSON shape from a stored scope plus the replacement
    // revision (0): revision is the only field a replacement stamp adds.
    static Json scopeWithRevision(const Json& scope) {
        Json value = Json::object();
        value.set("instance_id", scope["instance_id"].str());
        value.set("document_uid", scope["document_uid"].str());
        value.set("epoch", scope["epoch"].str());
        value.set("revision", 0);
        return value;
    }

    void writeJournal(const std::map<OperationKey, DocumentOperationRecord, OperationKeyLess>& rows) const {
        Json receipts = Json::array();
        for (const auto& row : rows) {
            const auto& record = row.second;
            Json value = Json::object();
            value.set("scope", registry_detail::locatorJson(record.key)["scope"]);
            value.set("operation_id", record.key.id);
            value.set("command", record.command);
            value.set("request_digest", record.requestDigest ? *record.requestDigest : std::string());
            value.set("state", commitStateName(record.state));
            value.set("changed", record.changed);
            value.set("before_revision", registry_detail::optionalNumber(record.before));
            value.set("after_revision", registry_detail::optionalNumber(record.after));
            if (record.snapshotDigest) value.set("snapshot_digest", *record.snapshotDigest);
            if (record.replacementTarget) {
                Json stamp = Json::object();
                stamp.set("scope", registry_detail::scopeJson(record.replacementTarget->identity()));
                stamp.set("revision", 0);
                value.set("replacement_stamp", stamp);
            }
            value.set("recorded_at", static_cast<int64_t>(record.recordedAtMs));
            receipts.push(value);
        }
        Json doc = Json::object();
        doc.set("format", "protovirtuo-document-operations");
        doc.set("version", 1);
        doc.set("instance_id", instanceId_);
        doc.set("receipts", std::move(receipts));
        std::string bytes;
        if (!doc.canonicalize(bytes)) throw std::runtime_error("Invalid document operation journal");
        storage_detail::replaceFile(std::filesystem::path(storeDir_) / "document-operations.v1.json", bytes);
    }
#endif

    Options options_;
    std::string storeDir_;
    std::string instanceId_;
    std::string loadError_;
    mutable std::mutex mutex_;
    mutable std::condition_variable condition_;
    std::map<OperationKey, DocumentOperationRecord, OperationKeyLess> records_;
    bool dirty_ = false;
};

}  // namespace pv
