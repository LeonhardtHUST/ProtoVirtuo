// ProtoVirtuo — T14C in-process operation recovery test.
//
// Exercises the document operation runtime without a GUI, bridge or network:
// idempotent replay (including a simulated lost response), same-key/different-
// payload rejection, fail-closed stale targets, cancellation before and during
// publication, the bounded background queue and its timeouts, durable receipts
// that survive a restart, the shared save adapter's stale completion, one
// checkpoint per apply_edit_operations commit, receipt-targeted undo refusal and
// the replacement receipt shape.
#include <atomic>
#include <chrono>
#include <unistd.h>
#include <fstream>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "commands/operation_registry.h"
#include "document_session.h"

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    } else {
        std::cout << "  ok  " << what << '\n';
    }
}

namespace fs = std::filesystem;
using namespace pv;

Document makeDoc() {
    Document doc;
    doc.addPart("resistor", {}, {100, 200});
    doc.addPart("led", {}, {500, 200});
    return doc;
}

CommandStamp stampOf(const DocumentTarget& target) {
    CommandStamp stamp;
    stamp.instanceId = target.instanceId;
    stamp.documentUid = target.documentUid;
    stamp.epoch = target.epoch;
    stamp.revision = target.revision;
    return stamp;
}

DocumentSessionOptions optionsFor(const fs::path& storeDir, std::size_t queueCapacity = 32, int snapshotDelayMs = 0,
                                  int jobTimeoutMs = 2000) {
    DocumentSessionOptions options;
    options.storeDir = storeDir;
    options.queueCapacity = queueCapacity;
    options.snapshotDelayMs = snapshotDelayMs;
    options.jobTimeoutMs = jobTimeoutMs;
    return options;
}

struct Harness {
    Document doc;
    DocumentOperationSession session;
    int checkpoints = 0;

    explicit Harness(const fs::path& storeDir = {}, std::size_t queueCapacity = 32, int snapshotDelayMs = 0,
                     int jobTimeoutMs = 2000)
        : doc(makeDoc()), session(doc, optionsFor(storeDir, queueCapacity, snapshotDelayMs, jobTimeoutMs)) {}

    DocumentTarget target() const { return session.currentTarget(); }

    ToolCallResult runAddPart(const std::string& type, const DocumentTarget& bound) {
        CommandService service(doc);
        CommandHooks hooks;
        hooks.before = [this] { ++checkpoints; };
        CommandReport report = service.apply(
            CommandKind::AddPart, stampOf(bound),
            [this, type](Document& candidate) {
                candidate.addPart(type, {}, {100.0f + 100.0f * static_cast<float>(candidate.parts.size()), 400});
            },
            hooks);
        ToolCallResult result;
        result.isError = !report.ok();
        result.text = std::string(report.command) + ":" + commandStateName(report.outcome);
        Json value = Json::object();
        value.set("outcome", commandStateName(report.outcome));
        value.set("after", static_cast<int64_t>(report.after));
        result.value = value;
        return result;
    }

    OperationCall addCall(const std::string& type, const std::string& opId,
                          const std::optional<DocumentTarget>& bound = std::nullopt) const {
        OperationCall call;
        call.toolName = "add_part";
        Json args = Json::object();
        args.set("type", type);
        call.arguments = args;
        call.operationId = opId;
        if (bound) call.target = *bound;
        return call;
    }

    OperationOutcome addPart(const std::string& type, const std::string& opId,
                             const std::optional<DocumentTarget>& bound = std::nullopt) {
        const OperationCall call = addCall(type, opId, bound);
        const DocumentTarget effective = bound.value_or(session.currentTarget());
        return session.executeOnDocumentThread(call, [this, type, effective]() { return runAddPart(type, effective); });
    }

    OperationOutcome addPartAdmitted(const OperationKey& key, const DocumentTarget& bound, const std::string& type) {
        return session.executeAdmitted(key, documentCommandId("add_part"), bound,
                                       [this, type, bound]() { return runAddPart(type, bound); });
    }

    OperationOutcome newDesign(const std::string& opId, const std::optional<DocumentTarget>& bound = std::nullopt) {
        const DocumentTarget effective = bound.value_or(session.currentTarget());
        OperationCall call;
        call.toolName = "new_design";
        call.arguments = Json::object();
        call.operationId = opId;
        call.target = effective;
        return session.executeOnDocumentThread(call, [this, effective]() {
            Document replacement;
            replacement.title = "Blank";
            CommandService service(doc);
            CommandHooks hooks;
            hooks.before = [this] { ++checkpoints; };
            CommandReport report =
                service.replace(CommandKind::NewDesign, stampOf(effective), std::move(replacement), hooks);
            ToolCallResult result;
            result.isError = !report.ok();
            result.text = "document.new_design";
            return result;
        });
    }
};

fs::path tempDir(const char* name) {
    const fs::path base = fs::temp_directory_path() / (std::string("pv-t14c-") + name + "-" +
                                                       std::to_string(static_cast<long long>(::getpid())));
    fs::remove_all(base);
    fs::create_directories(base);
    return base;
}

// 1. The same locator + payload replays the recorded receipt exactly once.
void replayIsExactlyOnce() {
    std::cout << "== replay is exactly once\n";
    Harness h;
    const DocumentTarget t0 = h.target();
    const OperationOutcome first = h.addPart("led", "op-replay-1", t0);
    check(first.status == OperationOutcome::Status::Applied, "first request commits");
    check(first.receipt.state == CommitState::Committed && first.receipt.changed, "receipt committed/changed");
    check(first.receipt.before && *first.receipt.before == 0 && first.receipt.after && *first.receipt.after == 1,
          "receipt revisions 0 -> 1");
    check(h.checkpoints == 1, "one checkpoint");
    const std::size_t parts = h.doc.parts.size();
    // A lost response: the caller never saw the answer and retries the same
    // locator and the same bound target (same digest).
    const OperationOutcome replay = h.addPart("led", "op-replay-1", t0);
    check(replay.status == OperationOutcome::Status::Replayed, "retry replays");
    check(replay.receipt.after && *replay.receipt.after == 1, "replayed receipt is the recorded one");
    check(h.doc.parts.size() == parts, "replay added no part");
    check(h.checkpoints == 1, "replay did not checkpoint");
    check(replay.text == first.text, "replay returns the recorded tool payload");
}

// 2. Same locator + different payload is rejected before any stale check.
void differentPayloadIsRejected() {
    std::cout << "== same key, different payload\n";
    Harness h;
    const DocumentTarget t0 = h.target();
    h.addPart("led", "op-reuse-1", t0);
    const std::size_t parts = h.doc.parts.size();
    const OperationOutcome reused = h.addPart("resistor", "op-reuse-1", t0);
    check(reused.status == OperationOutcome::Status::Reused, "different payload is OPERATION_ID_REUSED");
    check(reused.error == "OPERATION_ID_REUSED", "stable code");
    check(h.doc.parts.size() == parts, "rejected reuse wrote nothing");
    check(h.checkpoints == 1, "rejected reuse did not checkpoint");
}

// 3. A stale bound target fails closed; nothing is written.
void staleTargetFailsClosed() {
    std::cout << "== stale target fails closed\n";
    Harness h;
    const DocumentTarget t0 = h.target();
    check(h.addPart("led", "op-stale-1", t0).status == OperationOutcome::Status::Applied, "first commit");
    const DocumentTarget t1 = h.target();
    check(t1.revision == t0.revision + 1, "target moved");
    check(h.addPart("resistor", "op-stale-2", t1).status == OperationOutcome::Status::Applied, "second commit");
    const std::size_t parts = h.doc.parts.size();
    const int checkpoints = h.checkpoints;
    const OperationOutcome stale = h.addPart("resistor", "op-stale-3", t0);
    check(stale.status == OperationOutcome::Status::Stale, "stale target refused");
    check(stale.error == "STALE_DOCUMENT", "stable code");
    check(stale.receipt.state == CommitState::Failed && !stale.receipt.changed, "failed receipt, not committed");
    check(h.doc.parts.size() == parts, "stale target wrote nothing");
    check(h.checkpoints == checkpoints, "stale target did not checkpoint");
}

// 4. A queued operation cancelled before commit must not write later.
void cancelledQueuedOperationDoesNotWrite() {
    std::cout << "== queued cancellation\n";
    Harness h;
    const DocumentTarget t0 = h.target();
    const OperationCall call = h.addCall("led", "op-cancel-1", t0);
    auto admission = h.session.admit(call);
    check(admission.status == OperationLedger::AdmitStatus::Fresh, "admitted while queued");
    check(admission.record.state == CommitState::Queued, "queued state");
    const auto cancelled = h.session.cancel(admission.record.key, 100);
    check(cancelled.has_value(), "cancel found the queued operation");
    check(cancelled->status == OperationLedger::CancelResult::Status::Cancelled, "cancellation won");
    check(cancelled->record.state == CommitState::Cancelled, "terminal cancelled receipt");
    const OperationOutcome late = h.addPartAdmitted(admission.record.key, t0, "led");
    check(late.status == OperationOutcome::Status::Cancelled, "late writer reports cancelled");
    check(h.doc.parts.size() == 2, "cancelled operation wrote nothing");
    check(h.checkpoints == 0, "cancelled operation did not checkpoint");
    check(h.doc.liveRevision() == 0, "revision did not advance");
}

// 5. Cancellation is serialized against publication: a running operation that
//    already holds the publication lock reports its terminal result instead.
void cancellationLosesToPublication() {
    std::cout << "== cancellation vs publication\n";
    Harness h;
    const DocumentTarget t0 = h.target();
    OperationCall call = h.addCall("led", "op-cancel-2", t0);
    auto admission = h.session.admit(call);
    check(admission.status == OperationLedger::AdmitStatus::Fresh, "admitted");
    std::atomic<bool> started{false};
    std::atomic<bool> release{false};
    OperationOutcome outcome;
    std::thread writer([&] {
        outcome = h.session.executeAdmitted(admission.record.key, documentCommandId("add_part"), t0, [&] {
            started = true;
            while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(2));
            return h.runAddPart("led", t0);
        });
    });
    while (!started) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const auto blocked = h.session.cancel(admission.record.key, 20);
    check(!blocked.has_value(), "cancel waits for the publishing writer");
    release = true;
    writer.join();
    check(outcome.status == OperationOutcome::Status::Applied, "writer committed");
    const auto terminal = h.session.cancel(admission.record.key, 100);
    check(terminal.has_value() && terminal->status == OperationLedger::CancelResult::Status::AlreadyTerminal,
          "cancel then reports the terminal receipt");
    check(terminal->record.state == CommitState::Committed, "terminal state is committed");
}

// 6. Ledger query/cancel by locator, receipt shape.
void ledgerQueryAndReceiptShape() {
    std::cout << "== ledger query and receipt shape\n";
    Harness h;
    const DocumentTarget t0 = h.target();
    const OperationOutcome applied = h.addPart("led", "op-query-1", t0);
    const OperationKey key = h.session.keyFor(t0, "op-query-1");
    const auto record = h.session.query(key);
    check(record.has_value() && record->state == CommitState::Committed, "query finds the committed receipt");
    const Json receipt = receiptJson(*record);
    check(receipt["receipt_version"].i() == kOperationReceiptVersion, "receipt_version 1");
    check(receipt["state"].str() == "committed", "state committed");
    check(receipt["changed"].boolean(), "changed true");
    check(receipt["locator"]["scope"]["domain"].str() == "document", "document scope");
    check(receipt["locator"]["scope"]["instance_id"].str() == t0.instanceId, "instance in locator");
    check(receipt["locator"]["operation_id"].str() == "op-query-1", "operation id in locator");
    check(receipt["request_digest"].str().size() == 64, "request digest is a sha256");
    check(receipt["before_revision"].i() == 0 && receipt["after_revision"].i() == 1, "revisions in receipt");
    check(!receipt.has("result") && !receipt.has("command"), "no internal fields leak into the receipt");
    const OperationKey unknown{t0.identity(), "op-unknown"};
    check(!h.session.query(unknown).has_value(), "unknown locator resolves to nothing");
    // Digest excludes the operation id and the RPC/transport identity.
    OperationRequest request;
    request.key = key;
    request.command = documentCommandId("add_part");
    request.expectedRevision = t0.revision;
    request.arguments = h.addCall("led", "op-query-1", t0).arguments;
    std::string error;
    const auto digestA = operationRequestDigest(request, &error);
    request.key.id = "op-other";
    const auto digestB = operationRequestDigest(request, &error);
    check(digestA && digestB && *digestA == *digestB, "operation id is not part of the digest");
    request.arguments = h.addCall("resistor", "op-other", t0).arguments;
    const auto digestC = operationRequestDigest(request, &error);
    check(digestC && *digestC != *digestA, "arguments change the digest");
}

// 7. Replacement (open/new) carries a replacement stamp and never compares
//    revisions across epochs.
void replacementReceipt() {
    std::cout << "== replacement receipt\n";
    Harness h;
    h.addPart("led", "op-replace-1");
    const DocumentTarget before = h.target();
    const OperationOutcome replaced = h.newDesign("op-replace-2", before);
    check(replaced.status == OperationOutcome::Status::Applied, "replacement committed");
    check(replaced.receipt.changed && replaced.receipt.state == CommitState::Committed, "replacement changed");
    check(replaced.receipt.after && *replaced.receipt.after == 0, "after_revision is 0 in the new epoch");
    check(replaced.receipt.replacementTarget && replaced.receipt.replacementTarget->epoch != before.epoch,
          "replacement stamp names the new epoch");
    const Json receipt = receiptJson(replaced.receipt);
    check(receipt.has("replacement_stamp"), "wire receipt has replacement_stamp");
    check(receipt["replacement_stamp"]["revision"].i() == 0, "replacement stamp revision 0");
    check(h.doc.epoch() == replaced.receipt.replacementTarget->epoch, "live epoch is the replacement epoch");
}

// 8. Bounded background queue: the commit stays short, the queue rejects rather
//    than growing, and flush() reports its timeout.
void boundedBackgroundQueue() {
    std::cout << "== bounded background queue\n";
    const fs::path dir = tempDir("queue");
    Harness h(dir / "document-operations", 1, 250, 40);
    check(h.session.work().capacity() == 1, "queue capacity 1");
    long long worstMainThreadMs = 0;
    for (int i = 0; i < 3; ++i) {
        const auto started = std::chrono::steady_clock::now();
        const OperationOutcome outcome = h.addPart("led", "op-queue-" + std::to_string(i));
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 std::chrono::steady_clock::now() - started)
                                 .count();
        worstMainThreadMs = std::max<long long>(worstMainThreadMs, elapsed);
        check(outcome.status == OperationOutcome::Status::Applied, "commit still applies while snapshots lag");
    }
    check(h.session.degradedSnapshots() >= 1, "bounded queue rejected snapshot work instead of growing");
    check(worstMainThreadMs < 200, "commit on the document thread stays short");
    check(!h.session.flush(5), "flush reports the pending-job timeout");
    check(h.session.flush(10000), "flush drains once the worker catches up");
    check(h.session.ledger().durableCount() == 3, "all three receipts are durable");
}

// 9. Durable receipts survive a restart; replay and reuse are still enforced.
void restartReplayAndDurability() {
    std::cout << "== restart replay and durability\n";
    const fs::path dir = tempDir("restart");
    const fs::path storeDir = dir / "document-operations";
    std::string instanceId;
    DocumentTarget t0;
    {
        Harness h(storeDir);
        instanceId = h.session.instanceId();
        t0 = h.target();
        check(h.addPart("led", "op-restart-1", t0).status == OperationOutcome::Status::Applied, "committed before restart");
        check(h.session.flush(5000), "receipts flushed");
    }
    check(fs::exists(storeDir / "document-operations.v1.json"), "journal exists");
    check(fs::exists(storeDir / "instance.v1.json"), "durable instance identity exists");
    Harness h2(storeDir);
    check(h2.session.instanceId() == instanceId, "server instance identity survives the restart");
    const OperationKey key = h2.session.keyFor(t0, "op-restart-1");
    const auto record = h2.session.query(key);
    check(record.has_value() && record->state == CommitState::Committed, "receipt is queryable after restart");
    check(record && record->after && *record->after == 1, "recorded after revision survives");
    check(record && record->loadedFromJournal, "record was loaded from the journal");
    Harness& h = h2;
    const auto admission = h.session.admit(h.addCall("led", "op-restart-1", t0));
    check(admission.status == OperationLedger::AdmitStatus::Replay, "same key+payload replays after restart");
    const std::size_t parts = h.doc.parts.size();
    const auto reused = h.session.admit(h.addCall("resistor", "op-restart-1", t0));
    check(reused.status == OperationLedger::AdmitStatus::Reused, "different payload is rejected after restart");
    check(h.doc.parts.size() == parts, "no write happened during replay admission");
    check(h.checkpoints == 0, "replay did not checkpoint");
    // A save receipt is an explicit filesystem write: not promised durably.
    const DocumentTarget now = h.target();
    OperationCall saveCall;
    saveCall.toolName = "save_design";
    saveCall.arguments = Json::object();
    saveCall.operationId = "op-save-1";
    saveCall.target = now;
    const OperationOutcome saved = h.session.executeOnDocumentThread(saveCall, [&]() {
        ToolCallResult result;
        result.text = "document.save_design:applied";
        return result;
    });
    check(saved.receipt.state != CommitState::Unknown, "save receipt recorded in memory");
    h.session.flush(5000);
    {
        Harness h3(storeDir);
        check(!h3.session.query(h3.session.keyFor(now, "op-save-1")).has_value(),
              "save receipt is not published as a durable locator");
    }
}

// 10. A damaged journal is reported, never silently treated as valid receipts.
void corruptJournalIsReported() {
    std::cout << "== damaged journal\n";
    const fs::path dir = tempDir("corrupt");
    const fs::path storeDir = dir / "document-operations";
    fs::create_directories(storeDir);
    {
        std::ofstream out(storeDir / "document-operations.v1.json", std::ios::binary);
        out << "{ this is not the journal";
    }
    Harness h(storeDir);
    check(!h.session.ledgerLoadError().empty(), "open reports the damaged journal");
    check(h.session.ledger().durableCount() == 0, "no fabricated receipts");
}

// 11. The shared save adapter never clears dirty state on a stale completion.
void saveAdapterNeverClearsStaleDirty() {
    std::cout << "== save adapter\n";
    Document doc = makeDoc();
    DocumentSaveAdapter adapter(doc);
    bool dirty = true;
    DocumentSaveAdapter::Snapshot snapshot = adapter.prepare();
    check(snapshot.valid() && snapshot.stamp.revision == 0, "snapshot bound to the current target");
    {
        CommandService service(doc);
        CommandStamp stamp;
        stamp.instanceId = "inst";
        stamp.documentUid = doc.uid;
        stamp.epoch = doc.epoch();
        stamp.revision = doc.liveRevision();
        CommandReport report = service.apply(CommandKind::AddPart, stamp, [&](Document& candidate) {
            candidate.addPart("led", {}, {900, 200});
        });
        check(report.applied(), "a later edit committed while the save was in flight");
    }
    const DocumentSaveAdapter::Publication stale = adapter.publish(snapshot);
    check(stale.status == DocumentSaveAdapter::Publication::Status::Stale, "stale completion");
    check(!stale.dirtyCleared(), "dirty state stays set");
    check(dirty, "dirty flag still set (simulated GUI state)");
    const DocumentSaveAdapter::Snapshot current = adapter.prepare();
    const DocumentSaveAdapter::Publication clean = adapter.publish(current);
    check(clean.status == DocumentSaveAdapter::Publication::Status::Clean, "matching completion is clean");
    check(clean.dirtyCleared(), "matching completion may clear dirty state");
}

// 12. apply_edit_operations: one checkpoint per commit, carry epoch/revision,
//     replay and reuse rules.
void editOperationsBatch() {
    std::cout << "== apply_edit_operations\n";
    Harness h;
    const DocumentTarget t0 = h.target();
    int batches = 0;
    EditOperationHooks hooks;
    hooks.before = [&] { ++batches; };
    std::vector<EditOperation> operations;
    for (const char* type : {"resistor", "led", "capacitor_ceramic"}) {
        EditOperation operation;
        operation.command = std::string("test.add_") + type;
        Json args = Json::object();
        args.set("type", type);
        operation.arguments = args;
        operations.push_back(operation);
    }
    auto applier = [](Document& candidate, const EditOperation& operation) {
        const std::string type = operation.arguments["type"].str();
        candidate.addPart(type, {}, {200.0f * static_cast<float>(candidate.parts.size() + 1), 700});
    };
    const EditBatchOutcome applied = h.session.applyEditOperations(operations, t0, applier, hooks, "op-batch-1");
    check(applied.ok() && applied.status == EditBatchOutcome::Status::Applied, "batch applied");
    check(batches == 1, "exactly one checkpoint for the whole batch");
    check(h.doc.liveRevision() == t0.revision + 1, "exactly one revision bump");
    check(applied.report.command == kApplyEditOperationsCommand, "stable batch command id on the report");
    check(applied.receipt.command == kApplyEditOperationsCommand, "receipt command id");
    check(applied.receipt.before && *applied.receipt.before == t0.revision && applied.receipt.after &&
              *applied.receipt.after == t0.revision + 1,
          "receipt carries epoch/revision");
    const std::size_t parts = h.doc.parts.size();
    const EditBatchOutcome replay = h.session.applyEditOperations(operations, t0, applier, hooks, "op-batch-1");
    check(replay.status == EditBatchOutcome::Status::Replayed, "batch replay");
    check(batches == 1 && h.doc.parts.size() == parts, "batch replay wrote nothing");
    std::vector<EditOperation> different = operations;
    different[0].arguments = Json::object();
    const EditBatchOutcome reused = h.session.applyEditOperations(different, t0, applier, hooks, "op-batch-1");
    check(reused.status == EditBatchOutcome::Status::Reused, "batch same key different payload rejected");
    const DocumentTarget stale = t0;
    const EditBatchOutcome refused = h.session.applyEditOperations(operations, stale, applier, hooks, "op-batch-2");
    check(refused.status == EditBatchOutcome::Status::Stale, "batch stale target refused");
    check(h.doc.parts.size() == parts, "stale batch wrote nothing");
}

// 13. Receipt-targeted undo refuses when the document moved since the receipt.
void receiptTargetedUndo() {
    std::cout << "== receipt-targeted undo\n";
    Harness h;
    const std::string before = h.doc.snapshot();
    const DocumentTarget t0 = h.target();
    const OperationOutcome applied = h.addPart("led", "op-undo-1", t0);
    check(applied.status == OperationOutcome::Status::Applied, "edit for undo");
    const OperationKey key = h.session.keyFor(t0, "op-undo-1");
    bool restored = false;
    auto restore = [&](const DocumentOperationRecord&, std::string* error) {
        std::string failure;
        if (!h.doc.restoreSnapshot(before, &failure)) {
            if (error) *error = failure;
            return false;
        }
        restored = true;
        return true;
    };
    // The GUI changed the document after the receipt: the targeted undo refuses.
    const OperationOutcome later = h.addPart("resistor", "op-undo-2");
    check(later.status == OperationOutcome::Status::Applied, "a later edit moved the document");
    const auto refused = h.session.undoTargeted(key, restore);
    check(refused.status == DocumentOperationSession::UndoOutcome::Status::Refused, "undo refused");
    check(refused.error == "STALE_DOCUMENT", "stable refusal code");
    check(!restored, "restore callback was not called");
    check(refused.bound.revision < refused.current.revision, "bound target is older");
    // The receipt at the current boundary may be undone.
    const OperationKey currentKey = h.session.keyFor(t0, "op-undo-2");
    const auto allowed = h.session.undoTargeted(currentKey, restore);
    check(allowed.status == DocumentOperationSession::UndoOutcome::Status::Restored, "undo at the boundary allowed");
    check(restored, "restore callback ran");
}

// 14. Target binding is structural: JSON round trip and rejection of bad shapes.
void targetBindingValues() {
    std::cout << "== target binding values\n";
    DocumentTarget target;
    target.instanceId = "inst-1";
    target.documentUid = "uid-1";
    target.epoch = "epoch-1";
    target.revision = 7;
    const Json wire = documentTargetJson(target);
    DocumentTarget parsed;
    std::string error;
    check(documentTargetFromJson(wire, parsed, &error), "target round trips");
    check(parsed == target, "parsed target is equal");
    Json missing = wire;
    missing.erase("epoch");
    check(!documentTargetFromJson(missing, parsed, &error), "missing epoch is rejected");
    Json numbered = wire;
    numbered.set("revision", -1);
    check(!documentTargetFromJson(numbered, parsed, &error), "negative revision is rejected");
    // The locator is structural, never concatenated.
    const OperationKey key{target.identity(), "op-1"};
    const Json locator = registry_detail::locatorJson(key);
    check(locator["scope"]["domain"].str() == "document", "locator scope domain");
    check(locator["scope"]["instance_id"].str() == "inst-1" && locator["operation_id"].str() == "op-1",
          "locator fields");
}

}  // namespace

int main() {
    replayIsExactlyOnce();
    differentPayloadIsRejected();
    staleTargetFailsClosed();
    cancelledQueuedOperationDoesNotWrite();
    cancellationLosesToPublication();
    ledgerQueryAndReceiptShape();
    replacementReceipt();
    boundedBackgroundQueue();
    restartReplayAndDurability();
    corruptJournalIsReported();
    saveAdapterNeverClearsStaleDirty();
    editOperationsBatch();
    receiptTargetedUndo();
    targetBindingValues();
    if (failures) {
        std::cerr << failures << " check(s) FAILED\n";
        return 1;
    }
    std::cout << "PASS: T14C operation recovery (replay, reuse, cancel, stale, queue, restart, save, batch, undo)\n";
    return 0;
}
