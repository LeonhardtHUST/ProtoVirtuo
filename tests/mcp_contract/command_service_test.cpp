// ProtoVirtuo — T14A in-process contract test.
//
// Exercises the typed document command service and the MCP session hooks without
// a GUI, bridge or network: an applied command, a no-op, a rejected edit, a stale
// binding, a throwing staging callback and a whole-document replacement.
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "commands/command_service.h"
#include "mcp.h"

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

}  // namespace

int main() {
    Document doc;
    doc.addPart("resistor", {}, {100, 200});  // id 1
    doc.addPart("led", {}, {500, 200});       // id 2

    McpSession session(&doc);
    bool error = false;
    std::string hooks;
    std::vector<pv::CommandEvent> events;
    session.beforeEdit = [&] { hooks += 'B'; };
    session.afterEdit = [&] {
        hooks += 'A';
        doc.touch();  // the legacy GUI cache counter, not the wire revision
    };
    session.onReplaced = [&] { hooks += 'R'; };
    session.onCommand = [&](const pv::CommandEvent& event) { events.push_back(event); };

    // 1. A successful edit commits once and fires the checkpoint/redraw hooks.
    const std::string beforeSnapshot = doc.snapshot();
    const auto beforeRevision = doc.liveRevision();
    hooks.clear();
    session.callTool("connect",
                     Json::parse(R"({"from_part":1,"from_pin":1,"to_part":2,"to_pin":"anode","views":["schematic"]})"),
                     error);
    check(!error && doc.wires.size() == 1, "connect is applied");
    check(hooks == "BA", "a successful edit fires begin/after exactly once");
    check(doc.liveRevision() == beforeRevision + 1, "an applied command advances the live revision once");
    check(events.size() == 1 && events.back().report.outcome == pv::CommandOutcome::Applied &&
              events.back().report.changed && events.back().report.before == beforeRevision &&
              events.back().report.after == beforeRevision + 1,
          "the observer sees one applied event with before/after revisions");
    check(doc.snapshot() != beforeSnapshot, "an applied command changed the document");

    // A batch is one checkpoint. Even a fault in a later pair cannot consume IDs.
    hooks.clear();
    events.clear();
    const auto previous = doc.snapshot();
    const int next = doc.nextId;
    session.callTool("connect", Json::parse(R"({"wires":[["1.pin0","2.cathode"],["2.bad","1.pin1"]]})"), error);
    check(error && hooks.empty() && events.empty() && doc.snapshot() == previous && doc.nextId == next,
          "a rejected batch has no side effects");
    session.callTool("connect", Json::parse(R"({"wires":[["1.pin0","2.cathode"],["1.pin1","2.anode"]]})"), error);
    check(!error && hooks == "BA" && doc.wires.size() == 3 && doc.liveRevision() == beforeRevision + 2 &&
          events.size() == 1 && events[0].report.command == "document.connect", "batch has one command and checkpoint");
    // contract.py checks persisted hand bends. Only the in-process observer
    // can verify hooks, revision counting and both connectivity partitions.
    Connectivity physical, logical;
    physical.buildForProject(doc);
    logical.build(doc);
    const auto beforeTidy = doc.liveRevision();
    hooks.clear();
    events.clear();
    session.callTool("tidy_wires", Json::object(), error);
    check(!error && hooks == "BA" && doc.liveRevision() == beforeTidy + 1 && events.size() == 1 &&
          events[0].report.command == "document.tidy_wires", "tidy has one command and checkpoint");
    hooks.clear();
    session.callTool("tidy_wires", Json::object(), error);
    check(!error && hooks.empty() && doc.liveRevision() == beforeTidy + 1, "repeat tidy is a no-op");

    Connectivity afterPhysical, afterLogical;
    afterPhysical.buildForProject(doc);
    afterLogical.build(doc);
    check(physical.breadboardOnly() && physical.samePartition(afterPhysical) && logical.samePartition(afterLogical),
          "tidy preserves physical and logical partitions independently");

    // 2. A no-op: moving to the same pose twice changes nothing and checkpoints nothing.
    const Json move = Json::parse(R"({"part":1,"view":"schematic","x":-110,"rotation":90})");
    hooks.clear();
    events.clear();
    session.callTool("move_part", move, error);
    check(!error && hooks == "BA", "the first move is applied");
    const std::string moved = doc.snapshot();
    const auto movedRevision = doc.liveRevision();
    const int legacyRevision = doc.revision;
    hooks.clear();
    events.clear();
    session.callTool("move_part", move, error);
    check(!error, "repeating the same move is a successful no-op");
    check(hooks.empty(), "a no-op does not checkpoint or redraw");
    check(doc.snapshot() == moved, "a no-op leaves the document unchanged");
    check(doc.liveRevision() == movedRevision && doc.revision == legacyRevision,
          "a no-op advances neither the wire revision nor the legacy cache counter");
    check(events.size() == 1 && events.back().report.outcome == pv::CommandOutcome::NoOp &&
              !events.back().report.changed,
          "the observer sees exactly one no-op event");

    // 3. A domain rejection never reaches the command service.
    const std::string rejected = doc.snapshot();
    const auto rejectedRevision = doc.liveRevision();
    hooks.clear();
    events.clear();
    session.callTool("move_part", Json::parse(R"({"part":1,"view":"schematic","x":110,"rotation":45})"), error);
    check(error, "an invalid rotation is rejected");
    check(hooks.empty() && events.empty(), "a rejected call never stages a command");
    check(doc.snapshot() == rejected && doc.liveRevision() == rejectedRevision,
          "a rejection leaves the document untouched");

    // 4. Stale binding: a command bound to an old revision is refused.
    pv::CommandService service(doc);
    std::vector<pv::CommandEvent> direct;
    service.setObserver([&](const pv::CommandEvent& event) { direct.push_back(event); });
    pv::CommandStamp stamp = service.stamp("mcp-contract-test");
    stamp.revision -= 1;
    const std::string staleSnapshot = doc.snapshot();
    pv::CommandReport stale = service.apply(pv::CommandKind::MovePart, stamp, [](Document&) {}, {});
    check(stale.outcome == pv::CommandOutcome::Stale && stale.code() == "STALE_DOCUMENT",
          "a stale epoch/revision binding is rejected");
    check(doc.snapshot() == staleSnapshot, "a stale command leaves the document untouched");
    check(direct.size() == 1 && direct.back().report.outcome == pv::CommandOutcome::Stale,
          "the observer sees the stale attempt");

    // 5. A throwing staging callback rejects before any hook or mutation.
    direct.clear();
    pv::CommandReport thrown = service.apply(pv::CommandKind::AddPart, service.stamp("mcp-contract-test"),
                                             [](Document&) { throw std::runtime_error("synthetic staging failure"); }, {});
    check(thrown.outcome == pv::CommandOutcome::Rejected && thrown.code() == "COMMAND_EXCEPTION",
          "a throwing edit is a rejection, not a commit");
    check(doc.snapshot() == staleSnapshot, "a rejected candidate leaves the document untouched");
    check(direct.size() == 1 && direct.back().report.outcome == pv::CommandOutcome::Rejected,
          "the observer sees the rejected attempt");
    check(direct.back().report.issues.size() == 1 &&
              direct.back().report.issues.front().message == "synthetic staging failure",
          "the rejection carries a structured issue with the original message");

    // 6. Replacement: a new epoch, revision restarts at 0, hooks are begin/after/replaced.
    const std::string oldEpoch = doc.epoch();
    hooks.clear();
    events.clear();
    session.callTool("new_design", Json::parse(R"({"title":"Contract replacement"})"), error);
    check(!error && hooks == "BAR", "replacement fires begin/after/replaced in order");
    check(doc.epoch() != oldEpoch && doc.liveRevision() == 0, "replacement starts a new epoch at revision 0");
    check(doc.title == "Contract replacement" && doc.parts.empty(), "the replacement was applied");
    check(events.size() == 1 && events.back().report.outcome == pv::CommandOutcome::Applied &&
              events.back().report.epoch == doc.epoch() && events.back().report.after == 0,
          "the observer sees the replacement stamp");

    // 7. A rejected replacement leaves the current document and epoch untouched.
    const std::string keptEpoch = doc.epoch();
    const std::string keptSnapshot = doc.snapshot();
    hooks.clear();
    events.clear();
    session.callTool("load_example", Json::parse(R"({"name":-1})"), error);
    check(error && hooks.empty() && events.empty(), "an invalid example rejects before replacing");
    check(doc.epoch() == keptEpoch && doc.snapshot() == keptSnapshot,
          "a rejected replacement leaves the document untouched");

    if (failures) return 1;
    std::cout << "PASS: applied/no-op/rejected/stale/throwing commands plus replacement stamp; "
                 "hooks, observer and revisions agree\n";
    return 0;
}
