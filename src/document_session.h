// ProtoVirtuo — the shared document session runtime (T14C).
//
// One object owns what every GUI/live-MCP/standalone-MCP caller must agree on:
//
//   * the explicit document target `(server instance, uid, epoch, revision)` and
//     the fail-closed check against it, so a caller whose target moved gets
//     `STALE_DOCUMENT` instead of editing whatever is focused now;
//   * the operation ledger and the idempotent admission rules from
//     operation_registry.h (replay, reuse rejection, cancel, query);
//   * the commit path: a short commit on the document thread plus bounded
//     background work (post-commit snapshot digest and durable receipt write);
//   * a save adapter whose completion only clears dirty state when the document
//     still matches the snapshot that was written;
//   * `applyEditOperations`, a batch that carries the same binding and commits
//     through the T14A CommandService exactly once (one checkpoint).
//
// Header-only for the same reason as the registry: CMakeLists.txt is outside this
// task's write lease.
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "commands/command_service.h"
#include "commands/operation_registry.h"
#include "doc.h"

namespace pv {

// ---------------------------------------------------------------------------
// Bounded background work
// ---------------------------------------------------------------------------

// A single worker with a bounded queue: admission waits for a free slot but never
// grows without limit, so a slow snapshot/receipt writer cannot stall the GUI
// thread for longer than the caller's timeout. A job that times out is reported
// to the caller, which degrades to the in-memory receipt (no data loss, less
// evidence) instead of blocking the commit.
class DocumentWorkQueue {
public:
    explicit DocumentWorkQueue(std::size_t capacity) : capacity_(capacity == 0 ? 1 : capacity) {
        worker_ = std::thread([this] { run(); });
    }
    ~DocumentWorkQueue() { stop(); }
    DocumentWorkQueue(const DocumentWorkQueue&) = delete;
    DocumentWorkQueue& operator=(const DocumentWorkQueue&) = delete;

    // Returns false when no slot became free within `timeoutMs`.
    bool submit(std::function<void()> job, int timeoutMs) {
        std::unique_lock<std::mutex> lock(mutex_);
        if (stopping_) return false;
        if (jobs_.size() >= capacity_) {
            if (!space_.wait_for(lock, std::chrono::milliseconds(timeoutMs <= 0 ? 1 : timeoutMs),
                                 [&] { return stopping_ || jobs_.size() < capacity_; })) {
                rejected_.fetch_add(1);
                return false;
            }
            if (stopping_) return false;
        }
        jobs_.push_back(std::move(job));
        lock.unlock();
        ready_.notify_one();
        return true;
    }

    // Waits until every submitted job has been executed (or the timeout expires).
    bool drain(int timeoutMs) {
        std::unique_lock<std::mutex> lock(mutex_);
        return idle_.wait_for(lock, std::chrono::milliseconds(timeoutMs <= 0 ? 1 : timeoutMs),
                              [&] { return jobs_.empty() && !running_; });
    }

    void stop() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (stopping_) return;
            stopping_ = true;
        }
        ready_.notify_one();
        space_.notify_all();
        if (worker_.joinable()) worker_.join();
    }

    std::size_t pending() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return jobs_.size();
    }
    std::size_t capacity() const { return capacity_; }
    std::size_t executed() const { return executed_.load(); }
    std::size_t rejected() const { return rejected_.load(); }

private:
    void run() {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                ready_.wait(lock, [&] { return stopping_ || !jobs_.empty(); });
                if (jobs_.empty()) {
                    if (stopping_) return;
                    continue;
                }
                job = std::move(jobs_.front());
                jobs_.pop_front();
                running_ = true;
            }
            try {
                job();
            } catch (...) {
                // A snapshot/receipt job must never take the process down.
            }
            {
                std::lock_guard<std::mutex> lock(mutex_);
                running_ = false;
                ++executed_;
            }
            space_.notify_one();
            idle_.notify_all();
        }
    }

    std::size_t capacity_;
    mutable std::mutex mutex_;
    std::condition_variable ready_, space_, idle_;
    std::deque<std::function<void()>> jobs_;
    std::thread worker_;
    bool stopping_ = false, running_ = false;
    std::atomic<std::size_t> executed_{0}, rejected_{0};
};

// ---------------------------------------------------------------------------
// Save adapter
// ---------------------------------------------------------------------------

// A save is an explicit filesystem write, not a content-edit checkpoint. The
// shared adapter exists so the GUI and MCP agree on when a completion may clear
// dirty state: only while the document still matches the snapshot written.
class DocumentSaveAdapter {
public:
    struct Snapshot {
        std::string text;
        std::uint64_t bytes = 0;
        std::string sha256;
        DocumentTarget stamp;

        bool valid() const { return !sha256.empty(); }
    };
    struct Publication {
        enum class Status { Clean, Stale } status = Status::Stale;
        DocumentTarget written;
        DocumentTarget current;
        bool dirtyCleared() const { return status == Status::Clean; }
    };

    explicit DocumentSaveAdapter(Document& document) : doc_(document) {}

    // Short: serializes the current document exactly once and binds the snapshot
    // to the target it was taken at. The caller writes the bytes.
    Snapshot prepare() const {
        Snapshot snapshot;
        snapshot.text = doc_.snapshot();
        snapshot.bytes = snapshot.text.size();
        snapshot.sha256 = sha256(snapshot.text);
        snapshot.stamp.instanceId = instanceId_;
        snapshot.stamp.documentUid = doc_.uid;
        snapshot.stamp.epoch = doc_.epoch();
        snapshot.stamp.revision = doc_.liveRevision();
        return snapshot;
    }

    // Called on the document thread when the write completed (successfully or
    // not). A stale completion never clears dirty state: the caller keeps its
    // dirty flag and reports that the file holds an older revision.
    Publication publish(const Snapshot& snapshot) const {
        Publication publication;
        publication.written = snapshot.stamp;
        publication.current.instanceId = instanceId_;
        publication.current.documentUid = doc_.uid;
        publication.current.epoch = doc_.epoch();
        publication.current.revision = doc_.liveRevision();
        const bool sameTarget = snapshot.stamp.instanceId == publication.current.instanceId &&
                                snapshot.stamp.documentUid == publication.current.documentUid &&
                                snapshot.stamp.epoch == publication.current.epoch &&
                                snapshot.stamp.revision == publication.current.revision;
        if (sameTarget && snapshot.valid() && sha256(doc_.snapshot()) == snapshot.sha256)
            publication.status = Publication::Status::Clean;
        return publication;
    }

    void bindInstance(std::string instanceId) { instanceId_ = std::move(instanceId); }

private:
    Document& doc_;
    std::string instanceId_;
};

// ---------------------------------------------------------------------------
// The session
// ---------------------------------------------------------------------------

struct ToolCallResult {
    std::string text;      // legacy MCP text payload, unchanged
    bool isError = false;
    Json value;            // structured value when the caller has one
};

struct OperationCall {
    std::string toolName;
    Json arguments = Json::object();
    // The bound target. Absent only for a legacy caller that has not adopted the
    // target yet; the first command then binds to the document it finds and the
    // response hands that target back.
    std::optional<DocumentTarget> target;
    std::string operationId;  // empty = the session allocates one
};

struct OperationOutcome {
    enum class Status {
        Applied,     // committed, revision advanced
        NoOp,        // unchanged, terminal success
        Replayed,    // same locator + digest: the recorded receipt, not re-executed
        Reused,      // same locator + different digest
        Stale,       // the bound target moved: nothing was written
        Cancelled,   // cancelled before publication: nothing was written
        Rejected,    // the tool rejected the command
        LedgerFull,  // admission cap reached, nothing was written
        Invalid,     // malformed request/locator
        InFlight,    // a duplicate arrived while the first one is still running
    };
    Status status = Status::Rejected;
    bool isError = false;
    std::string text;
    Json value;
    DocumentOperationRecord receipt;
    DocumentTarget target;  // target after the call (live for Ok)
    std::string error;      // stable code

    bool ok() const {
        return status == Status::Applied || status == Status::NoOp || status == Status::Replayed;
    }
};

// One typed edit in a batch. `command` is the stable CommandService command id
// and `arguments` is its semantic payload; the applier is the same handler that
// the MCP tool uses, so no parser or commit logic is duplicated.
struct EditOperation {
    std::string command;
    Json arguments = Json::object();
};

using EditOperationApplier = std::function<void(Document& candidate, const EditOperation& operation)>;
using EditOperationHooks = CommandHooks;

struct EditBatchOutcome {
    enum class Status { Applied, NoOp, Replayed, Reused, Stale, Cancelled, Rejected, LedgerFull, Invalid, InFlight };
    Status status = Status::Rejected;
    DocumentOperationRecord receipt;
    DocumentTarget target;
    CommandReport report;
    std::string error;
    bool ok() const { return status == Status::Applied || status == Status::NoOp || status == Status::Replayed; }
};

inline constexpr char kApplyEditOperationsCommand[] = "document.apply_edit_operations";

struct DocumentSessionOptions {
    // Durable server instance identity + receipts live under this T05 data root
    // subdirectory (e.g. <dataRoot>/document-operations). Empty = memory only.
    std::filesystem::path storeDir;
    std::size_t ledgerCapacity = 4096;
    std::size_t queueCapacity = 32;
    int jobTimeoutMs = 2000;
    int admissionWaitMs = 3000;  // duplicate in-flight wait before reporting running
    // Test-only: makes the background snapshot job slow so a test can saturate the
    // bounded queue and observe the timeout path deterministically.
    int snapshotDelayMs = 0;
    bool snapshotEvidence = true;
};

class DocumentOperationSession {
public:
    using Options = DocumentSessionOptions;
    DocumentOperationSession(Document& document, Options options = {})
        : doc_(document), options_(std::move(options)), queue_(options_.queueCapacity), save_(doc_) {
        OperationLedger::Options ledgerOptions;
        ledgerOptions.storeDir = options_.storeDir;
        ledgerOptions.capacity = options_.ledgerCapacity;
        std::string error;
        ledger_ = OperationLedger::open(ledgerOptions, &error);
        ledgerLoadError_ = error;
        save_.bindInstance(ledger_->instanceId());
    }
    ~DocumentOperationSession() {
        flush(options_.jobTimeoutMs);
        queue_.stop();
    }
    DocumentOperationSession(const DocumentOperationSession&) = delete;
    DocumentOperationSession& operator=(const DocumentOperationSession&) = delete;

    Document& document() { return doc_; }
    const Document& document() const { return doc_; }
    OperationLedger& ledger() { return *ledger_; }
    const std::string& instanceId() const { return ledger_->instanceId(); }
    const std::string& ledgerLoadError() const { return ledgerLoadError_; }
    DocumentSaveAdapter& saveAdapter() { return save_; }
    DocumentWorkQueue& work() { return queue_; }

    // Target of the live document. Call on the document thread only.
    DocumentTarget currentTarget() const {
        DocumentTarget target;
        target.instanceId = instanceId();
        target.documentUid = doc_.uid;
        target.epoch = doc_.epoch();
        target.revision = doc_.liveRevision();
        return target;
    }

    OperationKey keyFor(const DocumentTarget& target, const std::string& operationId) const {
        return OperationKey{target.identity(), operationId};
    }

    // Admission without touching the document (safe on a connection thread). Use
    // it when the caller already has an explicit target, so a replay is answered
    // without posting work to the GUI thread. The effective operation id is on
    // the returned record (`record.key.id`); the caller must use that id when it
    // later executes the fresh admission.
    OperationLedger::Admission admit(OperationCall call) {
        if (call.operationId.empty()) call.operationId = newOperationId();
        std::string error;
        const auto request = requestFor(call, call.target.value_or(DocumentTarget{}), &error);
        OperationLedger::Admission admission;
        if (!request) {
            admission.status = OperationLedger::AdmitStatus::Full;
            admission.error = error;
            return admission;
        }
        return ledger_->admit(*request);
    }

    // Waits for an in-flight duplicate. A timeout is not a failure: the caller
    // reports the still-running state and queries the original locator again.
    std::optional<DocumentOperationRecord> waitForTerminal(const OperationKey& key, int timeoutMs) const {
        return ledger_->waitForTerminal(key, timeoutMs);
    }

    std::optional<DocumentOperationRecord> query(const OperationKey& key) const { return ledger_->query(key); }

    // Cancellation is serialized against publication: the writer holds the
    // publication lock across [cancel check -> commit -> receipt], so a
    // cancellation either wins before the write (no late write) or reports the
    // terminal result. Returns nullopt when the writer is busy for longer than
    // `timeoutMs` (the caller then reports the running state and queries later).
    std::optional<OperationLedger::CancelResult> cancel(const OperationKey& key, int timeoutMs = 50) {
        std::unique_lock<std::timed_mutex> lock(publication_, std::defer_lock);
        if (!lock.try_lock_for(std::chrono::milliseconds(timeoutMs <= 0 ? 1 : timeoutMs))) return std::nullopt;
        return ledger_->cancel(key);
    }

    // Admit + execute on the document thread. This is the entry point used by the
    // live bridge (inside runOnMain) and by the in-process MCP server.
    OperationOutcome executeOnDocumentThread(const OperationCall& call, const std::function<ToolCallResult()>& run) {
        const DocumentTarget bound = call.target.value_or(currentTarget());
        OperationCall effective = call;
        if (effective.operationId.empty()) effective.operationId = newOperationId();
        std::string error;
        const auto request = requestFor(effective, bound, &error);
        if (!request) {
            OperationOutcome outcome;
            outcome.status = OperationOutcome::Status::Invalid;
            outcome.isError = true;
            outcome.error = error.empty() ? "INVALID_OPERATION_REQUEST" : error;
            outcome.text = "Error: " + outcome.error;
            outcome.target = bound;
            return outcome;
        }
        auto admission = ledger_->admit(*request);
        switch (admission.status) {
            case OperationLedger::AdmitStatus::Reused:
                return rejectedOutcome(OperationOutcome::Status::Reused, "OPERATION_ID_REUSED",
                                       "Error: OPERATION_ID_REUSED (the operation id was already used with a different request)",
                                       admission.record, bound);
            case OperationLedger::AdmitStatus::Replay:
                return replayOutcome(admission.record);
            case OperationLedger::AdmitStatus::InFlight: {
                if (auto terminal = ledger_->waitForTerminal(request->key, options_.admissionWaitMs);
                    terminal && terminal->terminal())
                    return replayOutcome(*terminal);
                return rejectedOutcome(OperationOutcome::Status::InFlight, "OPERATION_IN_FLIGHT",
                                       "Error: the operation is still running; query its locator instead of retrying",
                                       admission.record, bound);
            }
            case OperationLedger::AdmitStatus::Full:
                return rejectedOutcome(OperationOutcome::Status::LedgerFull,
                                       admission.error.empty() ? "OPERATION_LOCATOR_FULL" : admission.error,
                                       "Error: " + (admission.error.empty() ? std::string("OPERATION_LOCATOR_FULL")
                                                                            : admission.error),
                                       admission.record, bound);
            case OperationLedger::AdmitStatus::Fresh:
                break;
        }
        return executeAdmitted(request->key, request->command, bound, run);
    }

    // Executes a request whose admission already happened on another thread.
    OperationOutcome executeAdmitted(const OperationKey& key, const std::string& command,
                                     const DocumentTarget& bound, const std::function<ToolCallResult()>& run) {
        const DocumentTarget live = currentTarget();
        const auto admitted = ledger_->query(key);
        if (admitted && admitted->terminal()) {
            if (admitted->state == CommitState::Cancelled)
                return rejectedOutcome(OperationOutcome::Status::Cancelled, "OPERATION_CANCELLED",
                                       "Error: the operation was cancelled before it could write", *admitted, live);
            if (admitted->state == CommitState::Failed && !admitted->succeeded())
                return rejectedOutcome(OperationOutcome::Status::Rejected,
                                       admitted->code.empty() ? "OPERATION_NOT_COMMITTED" : admitted->code,
                                       admitted->resultText.empty()
                                           ? "Error: " + (admitted->code.empty() ? std::string("OPERATION_NOT_COMMITTED")
                                                                                 : admitted->code)
                                           : admitted->resultText,
                                       *admitted, live);
            return replayOutcome(*admitted);
        }
        // The writer holds the publication lock from the cancellation check to the
        // receipt publication; a cancel that wins means no write happens.
        std::unique_lock<std::timed_mutex> publication(publication_, std::defer_lock);
        publication.lock();
        if (!ledger_->begin(key, bound.revision)) {
            const auto record = ledger_->query(key);
            return rejectedOutcome(OperationOutcome::Status::Cancelled, "OPERATION_CANCELLED",
                                   "Error: the operation was cancelled before it could write",
                                   record.value_or(DocumentOperationRecord{}), live);
        }
        // Fail closed: the target the caller bound is the only document this
        // command may edit. Admission already returned a replay above, so a stale
        // target here is a fresh request that must not write.
        if (bound.instanceId != live.instanceId || bound.documentUid != live.documentUid ||
            bound.epoch != live.epoch || bound.revision != live.revision) {
            DocumentOperationRecord record = staleRecord(key, command, bound, live);
            record.requestDigest = admitted ? admitted->requestDigest : std::nullopt;
            return rejectedOutcome(OperationOutcome::Status::Stale, "STALE_DOCUMENT",
                                   "Error: STALE_DOCUMENT (the bound document target moved; rebind before editing)",
                                   ledger_->complete(record), live);
        }
        ToolCallResult result;
        try {
            result = run();
        } catch (const std::exception& e) {
            result.isError = true;
            result.text = std::string("Error: ") + e.what();
        } catch (...) {
            result.isError = true;
            result.text = "Error: the command was aborted";
        }
        const DocumentTarget after = currentTarget();
        DocumentOperationRecord record;
        record.key = key;
        record.command = command;
        record.requestDigest = admitted ? admitted->requestDigest : std::nullopt;
        record.before = bound.revision;
        record.resultText = result.text;
        record.resultValue = result.value;
        OperationOutcome outcome;
        outcome.value = result.value;
        outcome.target = after;
        if (result.isError) {
            record.state = CommitState::Failed;
            record.changed = false;
            record.after = after.revision;
            record.code = "TOOL_REJECTED";
            outcome.status = OperationOutcome::Status::Rejected;
            outcome.isError = true;
            outcome.text = result.text;
        } else if (after.epoch != bound.epoch) {
            // open/new: a replacement starts a new epoch at revision 0; the old
            // and new revisions are never compared numerically across epochs.
            record.state = CommitState::Committed;
            record.changed = true;
            record.before = bound.revision;
            record.after = 0;
            record.replacementTarget = after;
            record.persistable = false;  // replacement receipts are not library-style durable locators
            outcome.status = OperationOutcome::Status::Applied;
            outcome.text = result.text;
        } else if (after.revision > bound.revision) {
            record.state = CommitState::Committed;
            record.changed = true;
            record.after = after.revision;
            outcome.status = OperationOutcome::Status::Applied;
            outcome.text = result.text;
        } else {
            record.state = CommitState::Unchanged;
            record.changed = false;
            record.after = bound.revision;
            outcome.status = OperationOutcome::Status::NoOp;
            outcome.text = result.text;
        }
        record.recordedAtMs = registry_detail::nowMs();
        if (command == "document.save_design") record.persistable = false;
        outcome.receipt = ledger_->complete(record);
        if (outcome.receipt.succeeded() && outcome.receipt.persistable) scheduleReceiptEvidence(key);
        return outcome;
    }

    // Receipt-targeted undo: refuses when the GUI changed the document since the
    // named receipt, instead of restoring an older snapshot over newer work.
    struct UndoOutcome {
        enum class Status { Restored, Refused, NotFound, RestoreFailed } status = Status::NotFound;
        DocumentTarget bound, current;
        std::string error;
    };
    using UndoRestore = std::function<bool(const DocumentOperationRecord&, std::string*)>;
    UndoOutcome undoTargeted(const OperationKey& key, const UndoRestore& restore) {
        UndoOutcome outcome;
        outcome.current = currentTarget();
        const auto record = ledger_->query(key);
        if (!record || !record->succeeded()) return outcome;
        DocumentTarget bound;
        bound.instanceId = instanceId();
        if (const auto* identity = std::get_if<DocumentIdentity>(&record->key.scope)) {
            bound.instanceId = identity->instanceId;
            bound.documentUid = identity->uid;
            bound.epoch = identity->epoch;
        }
        if (!record->after) return outcome;
        bound.revision = *record->after;
        outcome.bound = bound;
        if (bound.instanceId != outcome.current.instanceId || bound.documentUid != outcome.current.documentUid ||
            bound.epoch != outcome.current.epoch || bound.revision != outcome.current.revision) {
            outcome.status = UndoOutcome::Status::Refused;
            outcome.error = "STALE_DOCUMENT";
            return outcome;
        }
        std::string error;
        const bool restored = restore && restore(*record, &error);
        outcome.status = restored ? UndoOutcome::Status::Restored : UndoOutcome::Status::RestoreFailed;
        outcome.error = error;
        return outcome;
    }

    // Batch edit: one binding, one admission, one CommandService commit, one
    // checkpoint for the whole batch. The applier reuses the caller's typed
    // handlers; nothing is parsed twice.
    EditBatchOutcome applyEditOperations(const std::vector<EditOperation>& operations, const DocumentTarget& target,
                                         const EditOperationApplier& applier, EditOperationHooks hooks = {},
                                         const std::string& operationId = {}) {
        EditBatchOutcome outcome;
        outcome.target = target;
        std::string error;
        if (!validBatch(operations, &error)) {
            outcome.status = EditBatchOutcome::Status::Invalid;
            outcome.error = error;
            return outcome;
        }
        OperationRequest request;
        request.key = keyFor(target, operationId.empty() ? newOperationId() : operationId);
        request.command = kApplyEditOperationsCommand;
        request.expectedRevision = target.revision;
        Json list = Json::array();
        for (const auto& operation : operations) {
            Json row = Json::object();
            row.set("command", operation.command);
            row.set("arguments", operation.arguments);
            list.push(row);
        }
        Json arguments = Json::object();
        arguments.set("operations", std::move(list));
        request.arguments = std::move(arguments);
        const auto admission = ledger_->admit(request);
        switch (admission.status) {
            case OperationLedger::AdmitStatus::Reused:
                outcome.status = EditBatchOutcome::Status::Reused;
                outcome.error = "OPERATION_ID_REUSED";
                outcome.receipt = admission.record;
                return outcome;
            case OperationLedger::AdmitStatus::Replay:
                outcome.status = EditBatchOutcome::Status::Replayed;
                outcome.receipt = admission.record;
                if (const auto* identity = std::get_if<DocumentIdentity>(&admission.record.key.scope)) {
                    outcome.target.instanceId = identity->instanceId;
                    outcome.target.documentUid = identity->uid;
                    outcome.target.epoch = identity->epoch;
                }
                outcome.target.revision = admission.record.after.value_or(target.revision);
                return outcome;
            case OperationLedger::AdmitStatus::InFlight:
                outcome.status = EditBatchOutcome::Status::InFlight;
                outcome.error = "OPERATION_IN_FLIGHT";
                outcome.receipt = admission.record;
                return outcome;
            case OperationLedger::AdmitStatus::Full:
                outcome.status = EditBatchOutcome::Status::LedgerFull;
                outcome.error = admission.error.empty() ? "OPERATION_LOCATOR_FULL" : admission.error;
                return outcome;
            case OperationLedger::AdmitStatus::Fresh:
                break;
        }
        const DocumentTarget live = currentTarget();
        if (target != live) {
            DocumentOperationRecord record = staleRecord(request.key, request.command, target, live);
            record.requestDigest = admission.record.requestDigest;
            outcome.status = EditBatchOutcome::Status::Stale;
            outcome.error = "STALE_DOCUMENT";
            outcome.receipt = ledger_->complete(record);
            return outcome;
        }
        std::unique_lock<std::timed_mutex> publication(publication_, std::defer_lock);
        publication.lock();
        if (!ledger_->begin(request.key, target.revision)) {
            const auto record = ledger_->query(request.key);
            outcome.status = EditBatchOutcome::Status::Cancelled;
            outcome.error = "OPERATION_CANCELLED";
            if (record) outcome.receipt = *record;
            return outcome;
        }
        CommandService service(doc_);
        CommandStamp stamp;
        stamp.instanceId = target.instanceId;
        stamp.documentUid = target.documentUid;
        stamp.epoch = target.epoch;
        stamp.revision = target.revision;
        const std::vector<EditOperation> batch = operations;
        CommandReport report = service.apply(
            CommandKind::AddPart, stamp,
            [&](Document& candidate) {
                for (const auto& operation : batch) applier(candidate, operation);
            },
            hooks);
        report.command = kApplyEditOperationsCommand;
        outcome.report = report;
        DocumentOperationRecord record;
        record.key = request.key;
        record.command = kApplyEditOperationsCommand;
        record.requestDigest = admission.record.requestDigest;
        record.before = target.revision;
        if (report.ok()) {
            const DocumentTarget now = currentTarget();
            const bool advanced = now.revision > target.revision;
            record.state = advanced ? CommitState::Committed : CommitState::Unchanged;
            record.changed = advanced;
            record.after = advanced ? now.revision : target.revision;
            record.resultText = report.command;
            outcome.status = advanced ? EditBatchOutcome::Status::Applied : EditBatchOutcome::Status::NoOp;
        } else {
            record.state = CommitState::Failed;
            record.changed = false;
            record.after = currentTarget().revision;
            record.code = report.code().empty() ? "COMMAND_REJECTED" : report.code();
            outcome.status = EditBatchOutcome::Status::Rejected;
            outcome.error = record.code;
        }
        record.recordedAtMs = registry_detail::nowMs();
        record.persistable = false;  // a batch is in-memory replayable unless a later task makes it durable
        outcome.receipt = ledger_->complete(record);
        outcome.target = currentTarget();
        if (outcome.receipt.succeeded()) scheduleReceiptEvidence(request.key);
        return outcome;
    }

    // Drain background work and flush the durable receipts. Returns false when a
    // bound was hit (queue drain or journal write); the caller reports it.
    bool flush(int timeoutMs) {
        const bool drained = queue_.drain(timeoutMs);
        persistCoalesced();
        return drained && persistFailures_.load() == 0 && lastPersistError_.empty();
    }

    const std::string& lastPersistError() const { return lastPersistError_; }
    std::size_t persistFailures() const { return persistFailures_.load(); }
    std::size_t degradedSnapshots() const { return degradedSnapshots_.load(); }

private:
    std::optional<OperationRequest> requestFor(const OperationCall& call, const DocumentTarget& target,
                                               std::string* error) const {
        if (!target.valid()) {
            if (error) *error = "INVALID_TARGET";
            return std::nullopt;
        }
        const char* command = documentCommandId(call.toolName);
        if (!command) {
            if (error) *error = "NOT_A_DOCUMENT_COMMAND";
            return std::nullopt;
        }
        OperationRequest request;
        request.key = OperationKey{target.identity(), call.operationId};
        request.command = command;
        request.expectedRevision = target.revision;
        request.arguments = call.arguments;
        if (!operationRequestDigest(request, error)) return std::nullopt;
        return request;
    }

    static bool validBatch(const std::vector<EditOperation>& operations, std::string* error) {
        if (operations.empty() || operations.size() > 64) {
            if (error) *error = "INVALID_EDIT_OPERATIONS";
            return false;
        }
        for (const auto& operation : operations) {
            if (operation.command.empty() || operation.command.size() > 128 || !operation.arguments.isObject()) {
                if (error) *error = "INVALID_EDIT_OPERATIONS";
                return false;
            }
        }
        return true;
    }

    DocumentOperationRecord staleRecord(const OperationKey& key, const std::string& command,
                                        const DocumentTarget& bound, const DocumentTarget& now) {
        DocumentOperationRecord record;
        record.key = key;
        record.command = command;
        OperationRequest request;
        request.key = key;
        request.command = command;
        request.expectedRevision = bound.revision;
        std::string error;
        record.requestDigest = operationRequestDigest(request, &error);
        record.state = CommitState::Failed;
        record.changed = false;
        record.before = bound.revision;
        record.after = now.revision;
        record.code = "STALE_DOCUMENT";
        record.recordedAtMs = registry_detail::nowMs();
        record.persistable = false;
        return record;
    }

    OperationOutcome replayOutcome(const DocumentOperationRecord& record) {
        OperationOutcome outcome;
        outcome.status = OperationOutcome::Status::Replayed;
        if (record.state == CommitState::Cancelled) outcome.status = OperationOutcome::Status::Cancelled;
        else if (record.state == CommitState::Failed) outcome.status = OperationOutcome::Status::Rejected;
        outcome.receipt = record;
        if (const auto* identity = std::get_if<DocumentIdentity>(&record.key.scope)) {
            outcome.target.instanceId = identity->instanceId;
            outcome.target.documentUid = identity->uid;
            outcome.target.epoch = identity->epoch;
        }
        const DocumentTarget now = currentTarget();
        outcome.target.revision = record.after.value_or(now.revision);
        if (record.replacementTarget) outcome.target = *record.replacementTarget;
        outcome.isError = !record.succeeded();
        if (record.succeeded()) {
            outcome.text = record.resultText;
            outcome.value = record.resultValue;
        } else {
            outcome.error = record.code.empty() ? "OPERATION_NOT_COMMITTED" : record.code;
            outcome.text = "Error: " + outcome.error;
        }
        return outcome;
    }

    OperationOutcome rejectedOutcome(OperationOutcome::Status status, const std::string& error,
                                     const std::string& text, DocumentOperationRecord record,
                                     const DocumentTarget& target) {
        OperationOutcome outcome;
        outcome.status = status;
        outcome.isError = true;
        outcome.error = error;
        outcome.text = text;
        outcome.receipt = std::move(record);
        outcome.target = target;
        return outcome;
    }

    void scheduleReceiptEvidence(const OperationKey& key) {
        if (!options_.snapshotEvidence) return;
        Document copy = doc_;  // copy on the document thread; serialization runs on the worker
        const int delay = options_.snapshotDelayMs;
        const bool submitted = queue_.submit(
            [this, key, copy = std::move(copy), delay]() {
                if (delay > 0) std::this_thread::sleep_for(std::chrono::milliseconds(delay));
                std::string text;
                try {
                    text = copy.snapshot();
                } catch (...) {
                    return;
                }
                ledger_->annotateSnapshot(key, sha256(text));
                persistCoalesced();
            },
            options_.jobTimeoutMs);
        if (!submitted) {
            // Bounded queue: keep the receipt, lose only the evidence digest.
            ++degradedSnapshots_;
            persistCoalesced();
        }
    }

    void persistCoalesced() {
        std::lock_guard<std::mutex> lock(persistMutex_);
        if (!ledger_->dirty()) return;
        std::string error;
        if (!ledger_->persist(&error)) {
            ++persistFailures_;
            lastPersistError_ = error;
        }
    }

    Document& doc_;
    Options options_;
    DocumentWorkQueue queue_;
    std::shared_ptr<OperationLedger> ledger_;
    DocumentSaveAdapter save_;
    std::string ledgerLoadError_;
    std::timed_mutex publication_;  // serializes cancellation against publication
    std::mutex persistMutex_;
    std::string lastPersistError_;
    std::atomic<std::size_t> persistFailures_{0};
    std::atomic<std::size_t> degradedSnapshots_{0};
};

}  // namespace pv
