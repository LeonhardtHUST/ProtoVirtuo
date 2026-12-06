// Test the public MCP session in-process: a synthetic Document and fake hooks,
// with no GUI, bridge, or network connection.
#include "mcp.h"

#include <iostream>

int main(int argc, char** argv) {
    if (argc != 4) return 2;  // missing path followed by two complete synthetic designs
    int failures = 0;
    auto check = [&](bool ok, const char* what) {
        if (!ok) { std::cerr << "FAIL: " << what << '\n'; ++failures; }
    };

    Document doc;
    doc.addPart("resistor", {}, {100, 200});
    doc.addPart("led", {}, {500, 200});
    McpSession session(&doc);
    bool error = false;
    session.callTool("connect", Json::parse(R"({"from_part":1,"from_pin":1,"to_part":2,"to_pin":"anode","views":["schematic"]})"), error);
    if (error || doc.wires.size() != 1) return 2;
    doc.wires[0].pts.front().x -= 10;  // save must not normalize this on an I/O failure

    std::string events, checkpoint, after;
    session.beforeEdit = [&] { events += 'B'; checkpoint = doc.snapshot(); };
    session.afterEdit = [&] { events += 'A'; doc.touch(); after = doc.snapshot(); };
    session.onReplaced = [&] { events += 'R'; };

    auto unchanged = [&](const char* name, const Json& args, bool shouldError = true) {
        auto before = doc.snapshot();
        auto revision = doc.revision;
        events.clear();
        auto response = session.callTool(name, args, error);
        if (error != shouldError || !events.empty() || doc.snapshot() != before || doc.revision != revision) {
            std::cerr << "FAIL: " << name << ": error=" << error << ", hooks=" << events
                      << ", snapshot changed=" << (doc.snapshot() != before)
                      << ", revision changed=" << (doc.revision != revision) << '\n';
            ++failures;
        }
    };

    unchanged("set_part_properties", Json::parse(R"({"part":1,"properties":{"resistance":"47k","code":"test"},"label":"changed","hidden_in":["pcb","none"]})"));
    unchanged("move_part", Json::parse(R"({"part":1,"view":"schematic","x":110,"rotation":45})"));
    unchanged("new_design", Json::array());
    unchanged("unknown_test_tool", Json::object());
    unchanged("load_example", Json::parse(R"({"name":-1})"));
    unchanged("load_example", Json::object(), false);
    unchanged("autoroute", Json::object());
    Json io = Json::object();
    io.set("path", argv[1]);
    unchanged("open_design", io);
    unchanged("save_design", io);

    auto before = doc.snapshot();
    events.clear();
    session.callTool("move_part", Json::parse(R"({"part":1,"view":"schematic","x":-110,"rotation":90})"), error);
    check(!error && events == "BA", "successful move fires begin/after exactly once");
    check(checkpoint == before && after == doc.snapshot() && after != before, "checkpoint precedes mutation");
    check(doc.parts[0].place[SCH].pos.x == -110 && doc.parts[0].place[SCH].rot == 1, "move applied");

    before = doc.snapshot();
    events.clear();
    session.callTool("new_design", Json::parse(R"({"title":"Synthetic replacement"})"), error);
    check(!error && events == "BAR", "successful replacement fires begin/after/replaced in order");
    check(checkpoint == before && after == doc.snapshot() && doc.parts.empty(), "replacement checkpoint retains prior design");

    for (int i = 2; i < argc; ++i) {
        io.set("path", argv[i]);
        before = doc.snapshot();
        const int oldRevision = doc.revision;
        events.clear();
        session.callTool("open_design", io, error);
        check(!error && events == "BAR", "successful open fires begin/after/replaced in order");
        check(checkpoint == before && after == doc.snapshot() && after != before,
              "open checkpoints the old document before replacement");
        check(doc.revision > oldRevision, "successive opens invalidate a revision-keyed GUI cache");
        check(doc.title == (i == 2 ? "First replacement" : "Second replacement"), "open loaded the intended design");
    }

    before = doc.snapshot();
    events.clear();
    session.callTool("load_example", Json::parse(R"({"name":0})"), error);
    check(!error && events == "BAR" && !doc.parts.empty(), "load_example fires replacement hooks and supplies parts");
    check(checkpoint == before && after == doc.snapshot() && after != before,
          "example replacement checkpoints the old document");

    if (failures) return 1;
    std::cout << "PASS: 8 rejected calls, 1 read-only query, 5 successful edits; document, revision, and hook assertions\n";
}
