// ProtoVirtuo — MCP tools as a library: used by `ProtoVirtuo --mcp`
// (stdio server) and by the in-app AI tab (the live design).
#pragma once
#include <functional>
#include <memory>
#include <string>

#include "commands/command_service.h"
#include "doc.h"

namespace pv::vep { struct Session; }
class Simulator;
struct SimResult;

class McpSession {
public:
    // live = nullptr: the session owns its own design (standalone server).
    explicit McpSession(Document* live = nullptr);
    ~McpSession();
    void bindVep(pv::vep::Session& session);
    void bindBench(Simulator& solver, const SimResult& frame, const bool& on,
                   const int& revision, std::function<void()> start);
    // Run one tool; returns its text result and whether it failed.
    std::string callTool(const std::string& name, const Json& args, bool& isError, Json* errorDetails = nullptr);
    // The picture the last call produced, as base64 PNG (`look`); empty otherwise.
    // The in-app bridge forwards it beside the text result.
    const std::string& lastImageB64() const;
    // Where `look` draws: the app sets this to its off-screen view renderer. A
    // session without one (a standalone stdio server) has no window to draw.
    std::function<bool(int view, std::string& png, std::string& err)> render;
    // Hooks for the app: before/after a tool that changes the design (undo, redraw),
    // and when the whole design was replaced (fit the view).
    std::function<void()> beforeEdit, afterEdit, onReplaced;
    // In-process command observer (tests): exactly one event per document command,
    // including no-op, rejected and stale attempts. Fires after the hooks.
    std::function<void(const pv::CommandEvent&)> onCommand;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// What a plain `--mcp` server does when it wasn't told where an app listens.
enum class McpAttach {
    kAuto,        // attach to the ProtoVirtuo window the user has open, if any
    kStandalone,  // always keep a private design (--standalone)
    kRequire,     // only work on the open window, refuse to start without one (--attach)
};

// stdio MCP server. With connectPort > 0 it forwards tool calls to the running
// app (the AI tab), which applies them to the open design. Without one, kAuto
// looks for the app's published bridge (see live.h) and attaches to that design.
int runMcpServer(int connectPort = 0, const std::string& token = "", McpAttach attach = McpAttach::kAuto);
