// ProtoVirtuo — typed document command service (T14A).
//
// One transaction boundary for every document edit: the caller stages a candidate
// `Document`, this service compares it with the live document and commits it via
// `Document::commitEdit` under the bound (epoch, revision) stamp. A candidate that
// is byte-identical to the live snapshot is a no-op: no hook, no checkpoint and no
// revision advance. A candidate that fails validation is rejected before any hook
// runs, and the live document is left untouched.
//
// Command ids are stable `document.*` identifiers; the kind is a typed enum rather
// than a string built ad hoc by each caller. Reports carry before/after revisions,
// the outcome and structured issues. Observers (GUI/MCP in-process tests) see every
// outcome, including rejected and no-op attempts, exactly once.
#pragma once

#include <cstdint>
#include <exception>
#include <functional>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "doc.h"
#include "resources/resource_types.h"

namespace pv {

enum class CommandKind {
    NewDesign,
    OpenDesign,
    LoadExample,
    AddPart,
    SetPartProperties,
    MovePart,
    PlaceOnBreadboard,
    RemovePart,
    Connect,
    RemoveWire,
    Autoroute,
    AddSpec,
    RemoveSpec,
    SaveDesign,
    AttachProbe,
    SetProjectMode,
    SetWireStyle,
    TidyWires,
};

// A command outcome. Applied/NoOp are successful; the rest are failures.
enum class CommandOutcome { Applied, NoOp, Rejected, Stale, RevisionExhausted };

inline const char* commandName(CommandKind kind) noexcept {
    switch (kind) {
        case CommandKind::NewDesign: return "document.new_design";
        case CommandKind::OpenDesign: return "document.open_design";
        case CommandKind::LoadExample: return "document.load_example";
        case CommandKind::AddPart: return "document.add_part";
        case CommandKind::SetPartProperties: return "document.set_part_properties";
        case CommandKind::MovePart: return "document.move_part";
        case CommandKind::AttachProbe: return "document.attach_probe";
        case CommandKind::SetProjectMode: return "document.set_project_mode";
        case CommandKind::SetWireStyle: return "document.set_wire_style";
        case CommandKind::PlaceOnBreadboard: return "document.place_on_breadboard";
        case CommandKind::RemovePart: return "document.remove_part";
        case CommandKind::Connect: return "document.connect";
        case CommandKind::TidyWires: return "document.tidy_wires";
        case CommandKind::RemoveWire: return "document.remove_wire";
        case CommandKind::Autoroute: return "document.autoroute";
        case CommandKind::AddSpec: return "document.add_spec";
        case CommandKind::RemoveSpec: return "document.remove_spec";
        case CommandKind::SaveDesign: return "document.save_design";
    }
    return "document.unknown";
}

inline const char* commandStateName(CommandOutcome outcome) {
    switch (outcome) {
        case CommandOutcome::Applied: return "applied";
        case CommandOutcome::NoOp: return "no_op";
        case CommandOutcome::Rejected: return "rejected";
        case CommandOutcome::Stale: return "stale";
        case CommandOutcome::RevisionExhausted: return "revision_exhausted";
    }
    return "unknown";
}

// Bound document target: the same structural identity the operation locator uses,
// plus the CAS precondition. Carried by every command, never derived from GUI focus.
struct CommandStamp {
    std::string instanceId;
    std::string documentUid;
    std::string epoch;
    Revision revision = 0;

    bool operator==(const CommandStamp& other) const {
        return instanceId == other.instanceId && documentUid == other.documentUid && epoch == other.epoch &&
               revision == other.revision;
    }
    bool operator!=(const CommandStamp& other) const { return !(*this == other); }
};

struct CommandIssue {
    std::string code;
    std::string pointer;
    std::string message;
    Severity severity = Severity::Error;
};

struct CommandReport {
    CommandKind kind = CommandKind::NewDesign;
    std::string command;  // stable id, e.g. "document.add_part"
    CommandOutcome outcome = CommandOutcome::Rejected;
    bool changed = false;
    Revision before = 0;
    Revision after = 0;
    std::string documentUid;
    std::string epoch;  // live epoch after the command (a new one for a replacement)
    std::vector<CommandIssue> issues;

    bool ok() const { return outcome == CommandOutcome::Applied || outcome == CommandOutcome::NoOp; }
    bool applied() const { return outcome == CommandOutcome::Applied; }
    std::string message() const { return issues.empty() ? std::string() : issues.front().message; }
    std::string code() const { return issues.empty() ? std::string() : issues.front().code; }
};

// One in-process observation of one command attempt. `report` is final.
struct CommandEvent {
    CommandKind kind = CommandKind::NewDesign;
    CommandReport report;
};

// GUI/MCP presentation hooks. `before` is only called for a command that will
// actually change the document (checkpoint), so no-op and rejected commands never
// dirty the undo stack.
struct CommandHooks {
    std::function<void()> before;
    std::function<void()> after;
    std::function<void()> replaced;
};

namespace detail {
// "CODE at /pointer" (strict parser/resource errors) -> code and pointer.
inline void splitFailure(const std::string& err, std::string& code, std::string& pointer) {
    pointer.clear();
    code = err;
    const std::string at = " at ";
    const auto pos = err.find(at);
    if (pos == std::string::npos) return;
    code = err.substr(0, pos);
    pointer = err.substr(pos + at.size());
}
}  // namespace detail

class CommandService {
public:
    explicit CommandService(Document& document) : doc_(document) {}

    Document& document() { return doc_; }
    const Document& document() const { return doc_; }

    // Binding for the current live document; callers keep it with the request.
    CommandStamp stamp(const std::string& instanceId) const {
        return CommandStamp{instanceId, doc_.uid, doc_.epoch(), doc_.liveRevision()};
    }
    const std::string& epoch() const { return doc_.epoch(); }
    Revision revision() const { return doc_.liveRevision(); }

    using Observer = std::function<void(const CommandEvent&)>;
    void setObserver(Observer observer) { observer_ = std::move(observer); }

    // A staged callback may throw a domain type owned by a caller layer (for
    // example the MCP ToolError). Translate it instead of flattening it into
    // COMMAND_EXCEPTION so the caller keeps its typed code and message.
    struct DomainRejection {
        std::string code;
        std::string message;
        std::string pointer;
    };
    using ExceptionTranslator = std::function<std::optional<DomainRejection>(std::exception_ptr)>;
    void setExceptionTranslator(ExceptionTranslator translator) { translator_ = std::move(translator); }

    // Stage `edit(candidate)` on a copy and commit it atomically. The edit callback
    // must not observe the live document; any exception rejects the command.
    template <class Edit>
    CommandReport apply(CommandKind kind, const CommandStamp& expected, Edit edit, CommandHooks hooks = {}) {
        CommandReport report;
        start(report, kind);
        report.before = doc_.liveRevision();
        if (expected.documentUid != doc_.uid || expected.epoch != doc_.epoch() ||
            expected.revision != doc_.liveRevision())
            return finish(report, CommandOutcome::Stale, "STALE_DOCUMENT", "", "the bound document epoch or revision changed");

        std::string before;
        try {
            before = doc_.snapshot();
        } catch (const std::exception& e) {
            return finish(report, CommandOutcome::Rejected, "DOCUMENT_SNAPSHOT_FAILED", "", e.what());
        }

        Document candidate = doc_;
        try {
            edit(candidate);
        } catch (const std::exception& e) {
            if (auto domain = translate(std::current_exception()))
                return finish(report, CommandOutcome::Rejected, domain->code, domain->pointer, domain->message);
            return finish(report, CommandOutcome::Rejected, "COMMAND_EXCEPTION", "", e.what());
        } catch (...) {
            if (auto domain = translate(std::current_exception()))
                return finish(report, CommandOutcome::Rejected, domain->code, domain->pointer, domain->message);
            return finish(report, CommandOutcome::Rejected, "COMMAND_EXCEPTION", "", "the command was aborted before commit");
        }

        std::string text;
        try {
            text = candidate.snapshot();
        } catch (const std::exception& e) {
            return finish(report, CommandOutcome::Rejected, "CANDIDATE_REJECTED", "", e.what());
        }
        if (text == before) return finish(report, CommandOutcome::NoOp, "", "", "");

        if (!canAdvanceRevision(doc_.liveRevision()))
            return finish(report, CommandOutcome::RevisionExhausted, "REVISION_EXHAUSTED", "",
                          "the document revision cannot advance further");
        // Validate before any hook/checkpoint runs: a rejected candidate must not
        // leave a checkpoint or dirty state behind.
        std::string error;
        {
            Document checked;
            if (!checked.deserialize(text, &error)) return rejectValidation(report, error);
        }

        if (hooks.before) hooks.before();
        if (!doc_.commitEdit(std::move(candidate), doc_.epoch(), doc_.liveRevision(), &error)) {
            // The candidate was validated above, so this is an internal failure.
            return rejectValidation(report, error);
        }
        report.after = doc_.liveRevision();
        report.documentUid = doc_.uid;
        report.epoch = doc_.epoch();
        if (report.after == report.before) return finish(report, CommandOutcome::NoOp, "", "", "");
        report.changed = true;
        if (hooks.after) hooks.after();
        return finish(report, CommandOutcome::Applied, "", "", "");
    }

    // Replace the live document (open/new/example): a new epoch starts, the live
    // revision restarts at 0 and the legacy GUI-cache counter still advances once.
    CommandReport replace(CommandKind kind, const CommandStamp& expected, Document replacement,
                          CommandHooks hooks = {}) {
        CommandReport report;
        start(report, kind);
        report.before = doc_.liveRevision();
        if (expected.documentUid != doc_.uid || expected.epoch != doc_.epoch() ||
            expected.revision != doc_.liveRevision())
            return finish(report, CommandOutcome::Stale, "STALE_DOCUMENT", "", "the bound document epoch or revision changed");
        if (doc_.revision >= std::numeric_limits<int>::max() - 1)
            return finish(report, CommandOutcome::Rejected, "REVISION_OUT_OF_RANGE", "", "design revision out of range");

        std::string text;
        try {
            text = replacement.snapshot();
        } catch (const std::exception& e) {
            return finish(report, CommandOutcome::Rejected, "CANDIDATE_REJECTED", "", e.what());
        }
        Document validated;
        std::string error;
        if (!validated.deserialize(text, &error)) return rejectValidation(report, error);

        const int legacyRevision = doc_.revision + 1;
        validated.revision = legacyRevision;
        if (hooks.before) hooks.before();
        doc_ = std::move(validated);
        report.after = doc_.liveRevision();
        report.changed = true;
        report.documentUid = doc_.uid;
        report.epoch = doc_.epoch();
        if (hooks.after) hooks.after();
        if (hooks.replaced) hooks.replaced();
        return finish(report, CommandOutcome::Applied, "", "", "");
    }

private:
    std::optional<DomainRejection> translate(std::exception_ptr error) const {
        if (!translator_ || !error) return std::nullopt;
        try {
            return translator_(error);
        } catch (...) {
            return std::nullopt;
        }
    }

    void start(CommandReport& report, CommandKind kind) const {
        report.kind = kind;
        report.command = commandName(kind);
        report.documentUid = doc_.uid;
        report.epoch = doc_.epoch();
    }

    CommandReport rejectValidation(CommandReport& report, const std::string& error) {
        std::string code, pointer;
        detail::splitFailure(error, code, pointer);
        if (code.empty()) code = "COMMAND_REJECTED";
        return finish(report, CommandOutcome::Rejected, code, pointer, error);
    }

    CommandReport finish(CommandReport& report, CommandOutcome outcome, const std::string& code,
                         const std::string& pointer, const std::string& message) {
        report.outcome = outcome;
        report.changed = outcome == CommandOutcome::Applied;
        if (outcome == CommandOutcome::Applied || outcome == CommandOutcome::NoOp) {
            report.documentUid = doc_.uid;
            report.epoch = doc_.epoch();
            if (outcome == CommandOutcome::NoOp) report.after = report.before;
        } else {
            report.after = report.before;
        }
        if (!code.empty() && outcome != CommandOutcome::Applied && outcome != CommandOutcome::NoOp) {
            CommandIssue issue;
            issue.code = code;
            issue.pointer = pointer;
            issue.message = message.empty() ? code : message;
            report.issues.push_back(std::move(issue));
        }
        if (observer_) observer_(CommandEvent{report.kind, report});
        return report;
    }

    Document& doc_;
    Observer observer_;
    ExceptionTranslator translator_;
};

}  // namespace pv
