// ProtoVirtuo — the AI tab's engine: run a command-line AI agent the user already
// has (Claude Code, Codex CLI, Gemini CLI or a custom command) with the ProtoVirtuo
// MCP tools, connected live to the open design.
//
//   app  ──listens on 127.0.0.1:port──▶  `ProtoVirtuo --mcp --connect port --token t`
//    ▲                                         ▲  stdio MCP
//    └─ applies tool calls to the live doc     └── started by the agent (claude -p …)
//
// The same bridge serves AI clients the user sets up by hand (`--mcp` only): the
// app publishes port and token under <pref>/agent/instances and those clients
// attach to it, so they edit the design on screen instead of an empty one.
//
// The launch settings and available tools depend on the selected provider.
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <random>
#include <thread>

#include "app.h"
#include "agent_launch.h"
#include "appdata.h"
#include "document_session.h"
#include "i18n.h"
#include "live.h"
#include "mcp.h"
#include "mcp/guidance.h"
#include "net.h"

namespace {

std::string prefDirAgent() { return appdata::prefRoot() + "agent"; }

std::string selfExe() {
    // path of this executable (inside the .app bundle on macOS)
    const char* base = SDL_GetBasePath();
    std::string b = base ? base : "";
#ifdef _WIN32
    return b + "ProtoVirtuo.exe";
#elif defined(SDL_PLATFORM_MACOS)
    if (b.find(".app/Contents/Resources") != std::string::npos) return b.substr(0, b.find("Resources")) + "MacOS/ProtoVirtuo";
    return b + "ProtoVirtuo";
#else
    return b + "ProtoVirtuo";
#endif
}

// One request handled on a bridge connection thread, waiting for the GUI thread.
struct MainStage {
    std::mutex m;
    std::condition_variable cv;
    bool done = false;
    void finish() {
        {
            std::lock_guard<std::mutex> lk(m);
            done = true;
        }
        cv.notify_all();
    }
    bool wait(int timeoutMs) {
        std::unique_lock<std::mutex> lk(m);
        return cv.wait_for(lk, std::chrono::milliseconds(timeoutMs), [&] { return done; });
    }
};

Json bridgeTargetJson(const pv::DocumentTarget& target) { return pv::documentTargetJson(target); }

// Fills the response envelope from a terminal receipt (replay path).
Json bridgeReceiptJson(const pv::DocumentOperationRecord& record) {
    const bool ok = record.succeeded();
    Json resp = Json::object();
    resp.set("isError", !ok);
    if (!ok && record.resultValue.has("issues")) resp.set("structuredContent", record.resultValue);
    if (!ok && !record.code.empty()) resp.set("code", record.code);
    resp.set("text", ok ? record.resultText
                        : std::string("Error: ") + (record.code.empty() ? "OPERATION_NOT_COMMITTED" : record.code));
    Json target = Json::object();
    if (const auto* identity = std::get_if<pv::DocumentIdentity>(&record.key.scope)) {
        target.set("instance_id", identity->instanceId);
        target.set("document_uid", identity->uid);
        target.set("epoch", identity->epoch);
        target.set("revision", (int64_t)record.after.value_or(0));
    }
    if (record.replacementTarget) target = bridgeTargetJson(*record.replacementTarget);
    resp.set("target", target);
    resp.set("receipt", pv::receiptJson(record));
    return resp;
}

Json bridgeOutcomeJson(const pv::OperationOutcome& outcome) {
    Json resp = Json::object();
    resp.set("isError", outcome.isError);
    resp.set("text", outcome.text);
    if (outcome.isError && outcome.value.has("issues")) resp.set("structuredContent", outcome.value);
    if (outcome.target.valid()) resp.set("target", bridgeTargetJson(outcome.target));
    resp.set("receipt", pv::receiptJson(outcome.receipt));
    if (!outcome.error.empty()) resp.set("code", outcome.error);
    return resp;
}


std::string jsonStr(const std::string& s) { return Json(s).dump(-1); }

// What an agent did, in words ("Adding a led", "Wiring R1.pin1 → LED1.anode")
std::string describeTool(std::string name, const Json& in) {
    // The MCP server key follows the product name; a session started by a 0.x app
    // (or by a hand-written config) still prefixes the legacy key.
    for (const char* pre : {"mcp__ProtoVirtuo__", "mcp__designElectronics__"})
        if (name.rfind(pre, 0) == 0) { name = name.substr(std::strlen(pre)); break; }
    auto S = [&](const char* k) { return in[k].isString() ? in[k].str() : in[k].isNull() ? std::string() : in[k].dump(-1); };
    if (name == "add_part") return trf("agent.adding", {S("type")});
    if (name == "connect" && in["wires"].isArray()) return trf("agent.batch", {std::to_string(in["wires"].size())});
    if (name == "tidy_wires") return tr("agent.tidy");
    if (name == "look") return tr("agent.look");
    if (name == "measure") return tr("agent.measure");
    if (name == "add_spec") return tr("agent.add_spec");
    if (name == "remove_spec") return tr("agent.remove_spec");
    if (name == "check_specs") return tr(in["tolerances"].boolean() ? "agent.stress" : "agent.check_specs");
    if (name == "connect") return trf("agent.wiring", {S("from_part"), S("from_pin"), S("to_part"), S("to_pin")});
    if (name == "place_on_breadboard") return trf("agent.plugging", {S("part"), S("hole")});
    if (name == "set_part_properties") return in["properties"].has("code") ? trf("agent.writing_program", {S("part")}) : trf("agent.updating", {S("part")});
    if (name == "simulate") return tr("agent.running_simulation");
    if (name == "get_design") return tr("agent.looking_at_design");
    if (name == "list_parts") return S("query").empty() ? tr("agent.searching_parts") : trf("agent.searching_parts_for", {S("query")});
    if (name == "get_part_info") return trf("agent.reading_pinout", {S("type")});
    if (name == "autoroute") return tr("agent.routing");
    if (name == "run_drc") return tr("agent.checking_rules");
    if (name == "move_part") return trf("agent.moving", {S("part")});
    if (name == "remove_part") return trf("agent.removing", {S("part")});
    if (name == "load_example") return tr("agent.loading_example");
    if (name == "new_design") return tr("agent.new_design");
    if (name == "export") return trf("agent.exporting", {S("format")});
    if (name == "save_design") return tr("agent.saving");
    return name;
}

const std::string kSystemPrompt = std::string(pv::mcp::workflow) +
    " You are inside the live app. Use the real module from list_parts so it simulates. "
    "Check reported holes for shorts and include current limiting for LEDs. "
    "Use set_part_properties with nested properties.code for Arduino sketches, then check Serial in simulate. "
    "The interpreter simulates digital/analog I/O, Serial, bit-banged protocols and SSD1306/SH1106 drawing. "
    "Other library calls may be skipped. Keep replies short.";

}  // namespace

// ---------------------------------------------------------------------------
struct App::AgentState {
    std::mutex m;
    std::vector<ChatMsg> messages;
    bool running = false;
    std::string sessionId;          // Claude Code: continue the same conversation
    SDL_Process* process = nullptr;
    // detection
    bool detecting = false, detected = false;
    std::map<std::string, std::string> paths;  // agent id -> executable
    std::string loginPath;
    // bridge
    std::unique_ptr<McpSession> session;  // main thread only
    // Target binding, operation ledger and save adapter shared by every bridge
    // connection (T14C). Constructed on the main thread; the ledger itself is
    // thread-safe because queries/cancels arrive on connection threads.
    std::shared_ptr<pv::DocumentOperationSession> operations;
    std::atomic<bool> stopBridge{false};
    std::atomic<bool> accepting{false};  // the accept loop is running
    std::atomic<int> clients{0};         // requests being served right now
    int port = 0;
    std::string token;
    long long listener = -1;
    std::string record;  // the live-design record MCP clients find us through
    void add(ChatMsg::Role r, const std::string& t) {
        std::lock_guard<std::mutex> lk(m);
        if (r == ChatMsg::R_ASSISTANT && !messages.empty() && messages.back().role == ChatMsg::R_ASSISTANT && messages.back().streaming) {
            messages.back().text += t;
            return;
        }
        messages.push_back({r, t, false});
    }
};

bool App::agentsSupported() const {
#if defined(DE_HAVE_NET) && !defined(SDL_PLATFORM_IOS) && !defined(SDL_PLATFORM_ANDROID)
    return true;
#else
    return false;
#endif
}

// ---- find installed agents (through the login shell, so PATH matches the terminal) ----
void App::detectAgents() {
    if (!agent) agent = std::make_shared<AgentState>();
    auto st = agent;
    if (st->detecting) return;
    st->detecting = true;
#if defined(DE_HAVE_NET)
    std::thread([st]() {
        std::vector<std::string> args;
#ifdef _WIN32
        args = {"cmd", "/c", "echo PATH=%PATH% & where claude & where codex & where gemini"};
#else
        const char* sh = SDL_getenv("SHELL");
        std::string shell = sh && *sh ? sh : "/bin/zsh";
        args = {shell, "-lc", "echo PATH=$PATH; command -v claude; command -v codex; command -v gemini; true"};
#endif
        std::vector<const char*> argv;
        for (auto& a : args) argv.push_back(a.c_str());
        argv.push_back(nullptr);
        std::string out;
        if (SDL_Process* p = SDL_CreateProcess(argv.data(), true)) {
            size_t n = 0;
            int code = 0;
            if (void* data = SDL_ReadProcess(p, &n, &code)) { out.assign((const char*)data, n); SDL_free(data); }
            SDL_DestroyProcess(p);
        }
        std::map<std::string, std::string> found;
        std::string pathVar;
        std::vector<std::string> whereLines;
        size_t a = 0;
        while (a < out.size()) {
            size_t e = out.find('\n', a);
            if (e == std::string::npos) e = out.size();
            std::string line = out.substr(a, e - a);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            a = e + 1;
            if (line.rfind("PATH=", 0) == 0) { pathVar = line.substr(5); continue; }
#ifdef _WIN32
            whereLines.push_back(line);
#else
            for (const char* id : {"claude", "codex", "gemini"}) {
                std::string base = line.substr(line.find_last_of("/\\") + 1);
                if (base == id || base == std::string(id) + ".exe" || base == std::string(id) + ".cmd") found.emplace(id, line);
            }
#endif
        }
#ifdef _WIN32
        found = pv::agent_launch::chooseWindowsAgents(whereLines);
#endif
        // common install locations (in case the shell profile didn't load)
        const char* home = SDL_getenv("HOME");
        std::string h = home ? home : "";
        for (const std::string& c : {h + "/.local/bin/claude", h + "/.claude/local/claude", std::string("/opt/homebrew/bin/claude"), std::string("/usr/local/bin/claude")}) {
            SDL_PathInfo info;
            if (!found.count("claude") && SDL_GetPathInfo(c.c_str(), &info)) found["claude"] = c;
        }
        std::lock_guard<std::mutex> lk(st->m);
        st->paths = found;
        st->loginPath = pathVar;
        st->detecting = false;
        st->detected = true;
    }).detach();
#else
    st->detecting = false;
    st->detected = true;
#endif
}

// ---- bridge: the agent's MCP process forwards tool calls here ----
void App::ensureAgentBridge() {
#if defined(DE_HAVE_NET)
    // The AI tab needs the bridge in screenshots and recordings too (--ai demos),
    // so only read-only viewers stay without it.
    if (!agentsSupported() || readOnly) return;
    if (!agent) agent = std::make_shared<AgentState>();
    AgentState& st = *agent;
    if (st.stopBridge) return;  // shutting down: never listen again
    // One durable document-operation session per app: the target binding, the
    // ledger and the save adapter are shared by the GUI thread and every bridge
    // connection, so a lost response replays instead of editing twice.
    if (!st.operations) {
        pv::DocumentSessionOptions options;
        const char* overrideDir = SDL_getenv("PV_DOCUMENT_OPERATIONS_DIR");
#ifdef PV_NATIVE_STORAGE
        if (overrideDir && *overrideDir) options.storeDir = std::filesystem::u8path(overrideDir);
        else if (storage) options.storeDir = storage->paths.effectiveDataRoot / "document-operations";
#else
        (void)overrideDir;
#endif
        st.operations = std::make_shared<pv::DocumentOperationSession>(doc, options);
        if (!st.operations->ledgerLoadError().empty())
            SDL_Log("document operations: %s", st.operations->ledgerLoadError().c_str());
    }
    st.session = std::make_unique<McpSession>(&doc);
    st.session->bindVep(vep);
    st.session->bindBench(simulator, sim, simOn, simRev, [this]() { toggleSim(); });
    st.session->beforeEdit = [this]() { checkpoint(); };
    st.session->afterEdit = [this]() {
        doc.syncWireEnds();
        changed();
        pruneSelection();
        drcIssues.clear();
    };
    st.session->onReplaced = [this]() {
        for (auto& c : cam) c.valid = false;
        selParts.clear(); selWires.clear(); selNotes.clear(); selAnnos.clear();
        codeOpen = false;
    };
    // `look`: draw the view the user is looking at, off-screen, for the agent. Bridge
    // tool calls are staged on the GUI thread, so SDL is safe to touch here.
    st.session->render = [this](int v, std::string& png, std::string& err) {
        std::string msg;
        bool ok = renderViewPngBytes(v, png, &msg);
        if (!ok) {
            SDL_Log("look: view %d could not be drawn: %s", v, msg.empty() ? "(no message)" : msg.c_str());
            err = msg.empty() ? std::string("couldn't draw the view") : msg;
        }
        return ok;
    };
    std::random_device rd;
    char tok[33];
    snprintf(tok, sizeof tok, "%08x%08x%08x%08x", rd(), rd(), rd(), rd());
    st.token = tok;
    // Republish the target after every committed change so discovery records are
    // hints that are usually current; the hello handshake stays authoritative.
    auto publishTarget = []() {};
    (void)publishTarget;
    int port = 0;
    st.listener = net::listenLocal(port);
    if (st.listener == net::kInvalid) { st.add(ChatMsg::R_ERROR, tr("agent.no_listener")); return; }
    st.port = port;
    // Clients started by hand (no --connect) look for this record; the listener is
    // up, so a client that finds it can talk to us right away. Screenshots and
    // recordings are throwaway windows and must not claim to be the live design.
    if (!scratchSession && !SDL_getenv("DE_NO_LIVE")) {
        st.record = live::publish(st.port, st.token, kAppVersion, selfExe());
        if (!st.record.empty()) {
            const pv::DocumentTarget now = st.operations->currentTarget();
            LiveTarget target;
            target.instanceId = now.instanceId;
            target.documentUid = now.documentUid;
            target.epoch = now.epoch;
            target.revision = (long long)now.revision;
            live::setTarget(target);
        }
    }
    auto stp = agent;
    App* app = this;
    std::thread([stp, app]() {
        stp->accepting = true;
        while (!stp->stopBridge) {
            net::Sock c = net::acceptClient(stp->listener, 200);
            if (c == net::kInvalid) continue;
            std::thread([stp, app, c]() {
                stp->clients.fetch_add(1);
                std::string buf, line;
                while (!stp->stopBridge && net::readLine(c, buf, line)) {
                    Json req = Json::parse(line);
                    Json resp = Json::object();
                    if (req["token"].str() != stp->token) {
                        resp.set("isError", true);
                        resp.set("text", "Error: not authorised");
                    } else {
                        const std::string method = req["method"].str();
                        if (method == "hello") {
                            // A client checks that the record it found on disk
                            // still names this app before sending any tools, and
                            // receives the target it must bind to.
                            resp.set("ok", true);
                            resp.set("protocol", kBridgeProtocol);
                            // New identity; a 1.0 client also accepts the legacy
                            // "designElectronics" so it can attach to a 0.x window.
                            resp.set("app", kBridgeApp);
                            resp.set("version", kAppVersion);
                            resp.set("pid", live::pid());
                            resp.set("binding", true);
                            auto target = std::make_shared<pv::DocumentTarget>();
                            auto stage = std::make_shared<MainStage>();
                            app->runOnMain([stp, target, stage]() {
                                if (stp->operations) *target = stp->operations->currentTarget();
                                stage->finish();
                            });
                            stage->wait(30000);
                            if (target->valid()) resp.set("target", bridgeTargetJson(*target));
                        } else if (method == "operations/query" || method == "operations/cancel") {
                            pv::OperationKey key;
                            std::string parseError;
                            if (!pv::registry_detail::keyFromJson(req["locator"], key, &parseError)) {
                                resp.set("isError", true);
                                resp.set("text", "Error: INVALID_OPERATION_LOCATOR");
                                resp.set("code", "INVALID_OPERATION_LOCATOR");
                            } else if (!stp->operations) {
                                resp.set("isError", true);
                                resp.set("text", "Error: no document operation ledger");
                            } else if (method == "operations/query") {
                                const auto record = stp->operations->query(key);
                                resp.set("isError", false);
                                resp.set("text", "");
                                resp.set("receipt", record ? pv::receiptJson(*record) : Json());
                            } else {
                                const auto cancelled = stp->operations->cancel(key, 200);
                                if (!cancelled) {
                                    // The writer is publishing right now: report the
                                    // current state instead of pretending to cancel.
                                    const auto record = stp->operations->query(key);
                                    resp.set("isError", false);
                                    resp.set("cancelled", false);
                                    resp.set("text", "");
                                    resp.set("receipt", record ? pv::receiptJson(*record) : Json());
                                } else {
                                    resp.set("isError", false);
                                    resp.set("cancelled", cancelled->status == pv::OperationLedger::CancelResult::Status::Cancelled);
                                    resp.set("text", "");
                                    resp.set("receipt", pv::receiptJson(cancelled->record));
                                }
                            }
                        } else if (method == "operations/undo") {
                            pv::OperationKey key;
                            std::string parseError;
                            if (!pv::registry_detail::keyFromJson(req["locator"], key, &parseError)) {
                                resp.set("isError", true);
                                resp.set("text", "Error: INVALID_OPERATION_LOCATOR");
                            } else {
                                auto undo = std::make_shared<pv::DocumentOperationSession::UndoOutcome>();
                                auto stage = std::make_shared<MainStage>();
                                app->runOnMain([stp, app, key, undo, stage]() {
                                    if (!stp->operations) {
                                        stage->finish();
                                        return;
                                    }
                                    *undo = stp->operations->undoTargeted(
                                        key, [app](const pv::DocumentOperationRecord&, std::string* error) {
                                            // The receipt must still be the current stack
                                            // boundary: undoTargeted checked the target.
                                            if (app->undoStack.empty()) {
                                                if (error) *error = "NOTHING_TO_UNDO";
                                                return false;
                                            }
                                            const std::string text = app->undoStack.back();
                                            app->redoStack.push_back(app->doc.snapshot());
                                            std::string failure;
                                            // Document::restoreSnapshot commits through
                                            // the document transaction, so the exposed
                                            // revision advances; app.cpp must adopt the
                                            // same call for GUI undo (integration request).
                                            if (!app->doc.restoreSnapshot(text, &failure)) {
                                                app->redoStack.pop_back();
                                                if (error) *error = failure;
                                                return false;
                                            }
                                            app->undoStack.pop_back();
                                            app->changed();
                                            return true;
                                        });
                                    stage->finish();
                                });
                                stage->wait(30000);
                                switch (undo->status) {
                                    case pv::DocumentOperationSession::UndoOutcome::Status::Restored:
                                        resp.set("isError", false);
                                        resp.set("text", "");
                                        resp.set("undone", true);
                                        break;
                                    case pv::DocumentOperationSession::UndoOutcome::Status::Refused:
                                        resp.set("isError", true);
                                        resp.set("undone", false);
                                        resp.set("code", "STALE_DOCUMENT");
                                        resp.set("text", "Error: STALE_DOCUMENT (the GUI changed the document after that receipt)");
                                        break;
                                    case pv::DocumentOperationSession::UndoOutcome::Status::NotFound:
                                        resp.set("isError", true);
                                        resp.set("undone", false);
                                        resp.set("code", "RECEIPT_NOT_FOUND");
                                        resp.set("text", "Error: RECEIPT_NOT_FOUND");
                                        break;
                                    case pv::DocumentOperationSession::UndoOutcome::Status::RestoreFailed:
                                        resp.set("isError", true);
                                        resp.set("undone", false);
                                        resp.set("code", "UNDO_FAILED");
                                        resp.set("text", "Error: " + (undo->error.empty() ? std::string("UNDO_FAILED") : undo->error));
                                        break;
                                }
                            }
                        } else {
                            const std::string name = req["name"].str();
                            const Json args = req["arguments"];
                            std::string operationId = req["operation_id"].str();
                            std::optional<pv::DocumentTarget> bound;
                            bool badTarget = false;
                            if (req.has("target") && !req["target"].isNull()) {
                                pv::DocumentTarget parsed;
                                std::string targetError;
                                if (pv::documentTargetFromJson(req["target"], parsed, &targetError)) bound = parsed;
                                else badTarget = true;
                            }
                            auto runTool = [stp, name, args]() -> pv::ToolCallResult {
                                pv::ToolCallResult result;
                                result.isError = true;
                                result.text = stp->session
                                    ? stp->session->callTool(name, args, result.isError, &result.value)
                                    : "Error: no session";
                                return result;
                            };
                            auto publishTarget = [stp]() {
                                if (!stp->operations) return;
                                const pv::DocumentTarget now = stp->operations->currentTarget();
                                LiveTarget target;
                                target.instanceId = now.instanceId;
                                target.documentUid = now.documentUid;
                                target.epoch = now.epoch;
                                target.revision = (long long)now.revision;
                                live::setTarget(target);
                            };
                            if (badTarget) {
                                resp.set("isError", true);
                                resp.set("text", "Error: INVALID_TARGET");
                                resp.set("code", "INVALID_TARGET");
                            } else if (stp->operations && pv::isDocumentCommandTool(name) && bound && !operationId.empty()) {
                                // Idempotent path: admit on this thread, so a replay
                                // is answered without the GUI thread and a duplicate
                                // in flight never runs twice.
                                pv::OperationCall call;
                                call.toolName = name;
                                call.arguments = args;
                                call.target = bound;
                                call.operationId = operationId;
                                const auto admission = stp->operations->admit(call);
                                if (admission.status == pv::OperationLedger::AdmitStatus::Replay) {
                                    resp = bridgeReceiptJson(admission.record);
                                } else if (admission.status == pv::OperationLedger::AdmitStatus::Reused) {
                                    resp.set("isError", true);
                                    resp.set("text", "Error: OPERATION_ID_REUSED");
                                    resp.set("code", "OPERATION_ID_REUSED");
                                    resp.set("receipt", pv::receiptJson(admission.record));
                                } else if (admission.status == pv::OperationLedger::AdmitStatus::InFlight) {
                                    const auto terminal = stp->operations->waitForTerminal(admission.record.key, 5000);
                                    if (terminal && terminal->terminal()) resp = bridgeReceiptJson(*terminal);
                                    else {
                                        resp.set("isError", true);
                                        resp.set("text", "Error: OPERATION_IN_FLIGHT");
                                        resp.set("code", "OPERATION_IN_FLIGHT");
                                        resp.set("receipt", pv::receiptJson(admission.record));
                                    }
                                } else if (admission.status == pv::OperationLedger::AdmitStatus::Full) {
                                    resp.set("isError", true);
                                    resp.set("text", "Error: " + (admission.error.empty() ? std::string("OPERATION_LOCATOR_FULL") : admission.error));
                                    resp.set("code", admission.error);
                                } else {
                                    auto outcome = std::make_shared<pv::OperationOutcome>();
                                    auto stage = std::make_shared<MainStage>();
                                    const pv::OperationKey key = admission.record.key;
                                    const std::string command = admission.record.command;
                                    app->runOnMain([stp, key, command, bound, runTool, outcome, stage, publishTarget]() {
                                        *outcome = stp->operations->executeAdmitted(key, command, *bound, runTool);
                                        publishTarget();
                                        stage->finish();
                                    });
                                    if (!stage->wait(180000)) {
                                        resp.set("isError", true);
                                        resp.set("text", "Error: the app didn't respond");
                                        resp.set("code", "TIMEOUT");
                                    } else {
                                        resp = bridgeOutcomeJson(*outcome);
                                    }
                                }
                            } else if (stp->operations && pv::isDocumentCommandTool(name)) {
                                // Legacy client (or --connect bootstrap): bind to the
                                // document it finds now and hand the target back.
                                pv::OperationCall call;
                                call.toolName = name;
                                call.arguments = args;
                                call.operationId = operationId;
                                if (bound) call.target = bound;
                                auto outcome = std::make_shared<pv::OperationOutcome>();
                                auto stage = std::make_shared<MainStage>();
                                app->runOnMain([stp, call, runTool, outcome, stage, publishTarget]() {
                                    *outcome = stp->operations->executeOnDocumentThread(call, runTool);
                                    publishTarget();
                                    stage->finish();
                                });
                                if (!stage->wait(180000)) {
                                    resp.set("isError", true);
                                    resp.set("text", "Error: the app didn't respond");
                                    resp.set("code", "TIMEOUT");
                                } else {
                                    resp = bridgeOutcomeJson(*outcome);
                                }
                            } else {
                                // Read-only or non-document tool: no receipt, but the
                                // response still carries the current target.
                                auto result = std::make_shared<pv::ToolCallResult>();
                                auto image = std::make_shared<std::string>();
                                auto target = std::make_shared<pv::DocumentTarget>();
                                auto stage = std::make_shared<MainStage>();
                                app->runOnMain([stp, runTool, result, image, target, stage]() {
                                    *result = runTool();
                                    // `look` answered with a picture: keep the base64 PNG
                                    // so the forwarding server can emit an image content
                                    // block instead of losing it in the text result.
                                    if (stp->session && !result->isError) *image = stp->session->lastImageB64();
                                    if (stp->operations) *target = stp->operations->currentTarget();
                                    stage->finish();
                                });
                                if (!stage->wait(180000)) {
                                    resp.set("isError", true);
                                    resp.set("text", "Error: the app didn't respond");
                                } else {
                                    resp.set("isError", result->isError);
                                    resp.set("text", result->text);
                                    if (result->isError && result->value.has("issues"))
                                        resp.set("structuredContent", result->value);
                                    if (!image->empty()) resp.set("image", *image);
                                    if (target->valid()) resp.set("target", bridgeTargetJson(*target));
                                }
                            }
                        }
                    }
                    if (!net::sendAll(c, resp.dump(-1) + "\n")) break;
                }
                net::closeSock(c);
                stp->clients.fetch_sub(1);
            }).detach();
        }
        stp->accepting = false;
    }).detach();
#endif
}

void App::stopAgentBridge() {
#ifdef DE_HAVE_NET
    // The record must not outlive the process: a client that attaches to a dead
    // record would talk to nothing (or, worse, to whatever reuses that port).
    live::unpublish();
    if (!agent) return;
    agent->stopBridge = true;  // the accept loop notices within 200 ms
    agent->record.clear();
    agent->port = 0;
    // Give a request that was just read a moment to reach the main thread, then
    // close the listener. Connections still idle in a read never touch the app
    // again, and the process is about to exit anyway.
    for (int i = 0; i < 40 && (agent->accepting.load() || agent->clients.load() > 0); i++) SDL_Delay(10);
    if (!agent->accepting.load() && agent->listener != net::kInvalid) {
        net::closeSock(agent->listener);
        agent->listener = net::kInvalid;
    }
#endif
}

void App::noteAgentFocus() {
#ifdef DE_HAVE_NET
    if (agent && !agent->record.empty()) live::focus();  // several apps open: prefer this one
#endif
}


// ---- run the agent on one message ----
void App::startAgent(const std::string& prompt) {
#if defined(DE_HAVE_NET)
    if (!agent) agent = std::make_shared<AgentState>();
    AgentState& st = *agent;
    if (st.running) return;
    ensureAgentBridge();
    if (!st.port) return;
    std::string kind = agentKind;
    std::string exe;
    {
        std::lock_guard<std::mutex> lk(st.m);
        if (st.paths.count(kind)) exe = st.paths[kind];
    }
    if (kind != "custom" && exe.empty()) { st.add(ChatMsg::R_ERROR, tr("agent.not_installed")); return; }
    st.add(ChatMsg::R_USER, prompt);
    // working folder + MCP config pointing back at this app
    std::string dir = prefDirAgent();
    SDL_CreateDirectory(dir.c_str());
    std::string self = selfExe();
    std::string portS = std::to_string(st.port);
    std::string cfg = dir + "/mcp.json";
    std::string server = "{\"command\":" + jsonStr(self) + ",\"args\":[\"--mcp\",\"--connect\"," + jsonStr(portS) + ",\"--token\"," + jsonStr(st.token) + "]}";
    writeTextFile(cfg, "{\"mcpServers\":{\"ProtoVirtuo\":" + server + "}}");
    std::vector<std::string> args;
    if (kind == "claude") {
        args = {exe, "-p", prompt, "--output-format", "stream-json", "--verbose", "--mcp-config", cfg, "--strict-mcp-config",
                "--allowedTools", "mcp__ProtoVirtuo",
                "--disallowedTools", "Bash", "Edit", "Write", "MultiEdit", "NotebookEdit", "Read", "Glob", "Grep", "WebFetch", "WebSearch", "Task",
                "--append-system-prompt", kSystemPrompt};
        if (!st.sessionId.empty()) { args.push_back("--resume"); args.push_back(st.sessionId); }
    } else if (kind == "codex") {
        args = {exe, "exec", "--skip-git-repo-check", "--json",
                "-c", "mcp_servers.ProtoVirtuo.command=" + jsonStr(self),
                "-c", "mcp_servers.ProtoVirtuo.args=[\"--mcp\",\"--connect\"," + jsonStr(portS) + ",\"--token\"," + jsonStr(st.token) + "]",
                kSystemPrompt + "\n\nUser request: " + prompt};
    } else if (kind == "gemini") {
        SDL_CreateDirectory((dir + "/.gemini").c_str());
        writeTextFile(dir + "/.gemini/settings.json",
                      "{\"mcpServers\":{\"ProtoVirtuo\":" + server + "},"
                      "\"excludeTools\":[\"run_shell_command\",\"write_file\",\"replace\",\"read_file\",\"web_fetch\",\"google_web_search\"]}");
        args = {exe, "--yolo", "-p", kSystemPrompt + "\n\nUser request: " + prompt};
    } else {  // custom command template
        std::string tpl = agentCustomCommand;
        std::string cur;
        bool q = false;
        for (size_t i = 0; i <= tpl.size(); i++) {
            char c = i < tpl.size() ? tpl[i] : ' ';
            if (c == '"') { q = !q; continue; }
            if (c == ' ' && !q) { if (!cur.empty()) args.push_back(cur); cur.clear(); continue; }
            cur += c;
        }
        // Preserve raw {prompt} for existing templates. A custom client may
        // opt into a separate workflow argument. Expand only the template.
        for (auto& a : args) {
            std::string expanded;
            for (size_t i = 0; i < a.size();) {
                if (a.compare(i, 8, "{prompt}") == 0) { expanded += prompt; i += 8; }
                else if (a.compare(i, 12, "{mcp_config}") == 0) { expanded += cfg; i += 12; }
                else if (a.compare(i, 15, "{system_prompt}") == 0) { expanded += kSystemPrompt; i += 15; }
                else expanded += a[i++];
            }
            a = std::move(expanded);
        }
        if (args.empty()) { st.add(ChatMsg::R_ERROR, tr("agent.need_command")); return; }
    }
#ifdef _WIN32
    pv::agent_launch::Command direct;
    if (pv::agent_launch::isWindowsBatchPath(args[0])) {
        bool readOk = false;
        std::string shim = readTextFile(args[0], &readOk);
        pv::agent_launch::FileExists exists = [](const std::string& p) {
            SDL_PathInfo info;
            return SDL_GetPathInfo(p.c_str(), &info) && info.type == SDL_PATHTYPE_FILE;
        };
        std::string why;
        if (!readOk || !pv::agent_launch::parseWindowsShim(args[0], shim, st.loginPath, exists, direct, &why)) {
            SDL_Log("agent shim %s: %s", args[0].c_str(), readOk ? why.c_str() : "cannot read shim");
            st.add(ChatMsg::R_ERROR, trf("agent.shim_error", {args[0]}));
            return;
        }
        std::vector<std::string> resolved;
        resolved.push_back(direct.program);
        resolved.insert(resolved.end(), direct.args.begin(), direct.args.end());
        resolved.insert(resolved.end(), args.begin() + 1, args.end());
        args.swap(resolved);
    }
#endif
    // environment: the login shell's PATH so node-based CLIs find node
    SDL_Environment* env = SDL_CreateEnvironment(true);
    if (!st.loginPath.empty()) SDL_SetEnvironmentVariable(env, "PATH", st.loginPath.c_str(), true);
#ifdef _WIN32
    for (const auto& kv : direct.env)
        SDL_SetEnvironmentVariable(env, kv.first.c_str(), kv.second.c_str(), true);
#endif
    std::vector<const char*> argv;
    for (auto& a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    std::string errFile = dir + "/stderr.txt";
    SDL_IOStream* errIO = SDL_IOFromFile(errFile.c_str(), "wb");
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, (void*)argv.data());
    SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ENVIRONMENT_POINTER, env);
    SDL_SetStringProperty(props, SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING, dir.c_str());
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
    if (errIO) {
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_NUMBER, SDL_PROCESS_STDIO_REDIRECT);
        SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_POINTER, errIO);
    }
    SDL_Process* proc = SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    SDL_DestroyEnvironment(env);
    if (!proc) {
        if (errIO) SDL_CloseIO(errIO);
        st.add(ChatMsg::R_ERROR, std::string("Couldn't start ") + args[0] + ": " + SDL_GetError());
        return;
    }
    st.process = proc;
    agentStartTicks = SDL_GetTicks();
    st.running = true;
    auto stp = agent;
    Uint64 started = SDL_GetTicks();
    std::thread([stp, proc, errIO, errFile, kind, started]() {
        SDL_IOStream* out = SDL_GetProcessOutput(proc);
        std::string buf;
        char tmp[4096];
        bool gotResult = false;
        auto handleLine = [&](const std::string& line) {
            if (line.empty()) return;
            Json j = Json::parse(line);
            if (!j.isObject()) {  // plain-text agents (Gemini, custom): show as the reply
                if (kind == "claude" || kind == "codex") return;
                stp->add(ChatMsg::R_ASSISTANT, line + "\n");
                std::lock_guard<std::mutex> lk(stp->m);
                if (!stp->messages.empty()) stp->messages.back().streaming = true;
                return;
            }
            if (kind == "claude") {
                std::string type = j["type"].str();
                if (type == "system" && j["subtype"].str() == "init") {
                    std::lock_guard<std::mutex> lk(stp->m);
                    stp->sessionId = j["session_id"].str();
                } else if (type == "assistant") {
                    for (auto& c : j["message"]["content"].items()) {
                        if (c["type"].str() == "text" && !c["text"].str().empty()) stp->add(ChatMsg::R_ASSISTANT, c["text"].str());
                        else if (c["type"].str() == "tool_use") stp->add(ChatMsg::R_TOOL, describeTool(c["name"].str(), c["input"]));
                    }
                } else if (type == "user") {
                    for (auto& c : j["message"]["content"].items())
                        if (c["type"].str() == "tool_result" && c["is_error"].boolean()) {
                            std::string t = c["content"].isString() ? c["content"].str() : c["content"][(size_t)0]["text"].str();
                            stp->add(ChatMsg::R_TOOL_ERROR, t.substr(0, 300));
                        }
                } else if (type == "result") {
                    gotResult = true;
                    double secs = (double)(SDL_GetTicks() - started) / 1000.0;
                    if (j["is_error"].boolean()) stp->add(ChatMsg::R_ERROR, j["result"].str().empty() ? tr("agent.stopped_error") : j["result"].str());
                    stp->add(ChatMsg::R_INFO, trf("agent.done_in", {num(secs, 0)}));
                }
            } else if (kind == "codex") {
                // newer CLI: {"type":"item.completed","item":{"type":"agent_message","text":…}}; older: {"msg":{"type":"agent_message","message":…}}
                const Json& item = j["item"];
                std::string it = item["type"].str(), mt = j["msg"]["type"].str();
                if (it == "agent_message") stp->add(ChatMsg::R_ASSISTANT, item["text"].str());
                else if (mt == "agent_message") stp->add(ChatMsg::R_ASSISTANT, j["msg"]["message"].str());
                else if (it == "mcp_tool_call" && j["type"].str() == "item.started") stp->add(ChatMsg::R_TOOL, describeTool(item["tool"].str(), item["arguments"]));
                else if (mt == "mcp_tool_call_begin") stp->add(ChatMsg::R_TOOL, describeTool(j["msg"]["invocation"]["tool"].str(), j["msg"]["invocation"]["arguments"]));
                if (j["type"].str() == "turn.completed" || mt == "task_complete") gotResult = true;
            }
        };
        for (;;) {
            size_t n = out ? SDL_ReadIO(out, tmp, sizeof tmp) : 0;
            if (n == 0) {
                if (out && SDL_GetIOStatus(out) == SDL_IO_STATUS_NOT_READY) { SDL_Delay(15); continue; }
                break;
            }
            buf.append(tmp, n);
            size_t nl;
            while ((nl = buf.find('\n')) != std::string::npos) {
                std::string line = buf.substr(0, nl);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                buf.erase(0, nl + 1);
                handleLine(line);
            }
        }
        if (!buf.empty()) handleLine(buf);
        int code = 0;
        SDL_WaitProcess(proc, true, &code);
        if (errIO) SDL_CloseIO(errIO);
        std::string err = readTextFile(errFile);
        bool killed;
        {
            std::lock_guard<std::mutex> lk(stp->m);
            killed = stp->process == nullptr;
            stp->process = nullptr;
            if (!stp->messages.empty()) stp->messages.back().streaming = false;
        }
        if (killed) stp->add(ChatMsg::R_INFO, "Stopped.");
        else if (code != 0 && !gotResult) {
            std::string e = err;
            if (e.size() > 600) e = e.substr(e.size() - 600);
            stp->add(ChatMsg::R_ERROR, trf("agent.exit_code", {std::to_string(code)}) + (e.empty() ? "." : ":\n" + e));
        } else if (kind != "claude" && kind != "codex") stp->add(ChatMsg::R_INFO, tr("agent.done"));
        SDL_DestroyProcess(proc);
        std::lock_guard<std::mutex> lk(stp->m);
        stp->running = false;
    }).detach();
#else
    (void)prompt;
#endif
}

void App::stopAgent() {
    if (!agent) return;
    std::lock_guard<std::mutex> lk(agent->m);
    if (agent->process) {
        SDL_KillProcess(agent->process, false);
        agent->process = nullptr;
    }
}

void App::newAgentChat() {
    if (!agent) return;
    std::lock_guard<std::mutex> lk(agent->m);
    if (agent->running) return;
    agent->messages.clear();
    agent->sessionId.clear();
}

std::vector<App::ChatMsg> App::agentMessages(bool& running, bool& detected, std::map<std::string, std::string>& paths) {
    if (!agent) { running = false; detected = false; return {}; }
    std::lock_guard<std::mutex> lk(agent->m);
    running = agent->running;
    detected = agent->detected;
    paths = agent->paths;
    return agent->messages;
}

std::string App::standaloneMcpConfig() const {
    return "{\n  \"mcpServers\": {\n    \"ProtoVirtuo\": { \"command\": " + jsonStr(selfExe()) + ", \"args\": [\"--mcp\"] }\n  }\n}";
}
