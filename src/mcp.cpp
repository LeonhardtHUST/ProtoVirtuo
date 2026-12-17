// ProtoVirtuo — Model Context Protocol (MCP) server.
//
// `ProtoVirtuo --mcp` speaks MCP (JSON-RPC 2.0, one message per line) on
// stdin/stdout so AI assistants can build circuits: browse the parts library,
// add and wire parts, plug them into breadboards, simulate, autoroute, run DRC
// and export Gerbers. The design lives in memory and is read from / written to
// ordinary .dez files, so whatever the assistant builds opens in the app.
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>

#ifdef _WIN32
#include <io.h>
#define DE_DUP _dup
#define DE_DUP2 _dup2
#define DE_FILENO _fileno
#define DE_FDOPEN _fdopen
#else
#include <unistd.h>
#define DE_DUP dup
#define DE_DUP2 dup2
#define DE_FILENO fileno
#define DE_FDOPEN fdopen
#endif

#include "appdata.h"
#include "commands/command_service.h"
#include "connectivity_graph.h"
#include "doc.h"
#include "document_session.h"
#include "history.h"
#include "live.h"
#include "mcp.h"
#include "mcp/bench_tools.h"
#include "mcp/instrument_settings.h"
#include "mcp/vep_tools.h"
#include "bench_compat.h"
#include "wire_path.h"
#include "mcp/mcp_bundle_tools.h"
#include "mcp/mcp_schemas.h"
#include "mcp/guidance.h"
#include "mcp/prompts.h"
#include "net.h"
#include "partmodels.h"
#include "probe.h"
#include "tools.h"

namespace {

// The only protocol revision this server implements. Initialize always answers
// with this value; a client asking for a version we do not implement is told the
// truth instead of having its own version echoed back.
constexpr const char* kProtocolVersion = "2025-06-18";

// Layered errors: a JSON-RPC/protocol failure is an error response, a legitimate
// domain failure is a successful tools/call envelope with isError=true. The frozen
// T03 regression pins the legacy tools/call error channel (isError with the old
// wording); PV_MCP_PROTOCOL_ERRORS=strict switches unknown tools and invalid
// arguments to JSON-RPC -32602 with an argument pointer until that oracle is
// migrated to the new channel.
bool strictProtocolErrors() {
    static const bool strict = [] {
        const char* value = std::getenv("PV_MCP_PROTOCOL_ERRORS");
        if (!value || !*value) return false;
        return std::string(value) == "1" || std::string(value) == "strict" || std::string(value) == "true";
    }();
    return strict;
}

struct ToolError {
    std::string msg;
    std::string code = "DOMAIN_REJECTED";
    std::string pointer;
    std::string severity = "error";
    // Optional structured detail a domain adapter attached to the failure
    // (for example the retention owners of a protected resource).
    Json details;

    ToolError() = default;
    explicit ToolError(std::string message, std::string errorCode = "DOMAIN_REJECTED", std::string ptr = {},
                       std::string level = "error", Json extra = Json())
        : msg(std::move(message)), code(std::move(errorCode)), pointer(std::move(ptr)),
          severity(std::move(level)), details(std::move(extra)) {}
};
Json errorContent(const ToolError& e) {
    Json issue = Json::object();
    issue.set("code", e.code);
    issue.set("pointer", e.pointer);
    issue.set("message", e.msg);
    issue.set("severity", e.severity);
    if (!e.details.isNull()) issue.set("details", e.details);
    Json issues = Json::array();
    issues.push(issue);
    Json structured = Json::object();
    structured.set("issues", issues);
    return structured;
}

[[noreturn]] void fail(const std::string& m) { throw ToolError(m); }
[[noreturn]] void failIssue(std::string code, std::string pointer, std::string message,
                            std::string severity = "error", Json details = Json()) {
    throw ToolError(std::move(message), std::move(code), std::move(pointer), std::move(severity),
                    std::move(details));
}

// A JSON-RPC protocol failure: never a tool result.
struct RpcError {
    int code = -32603;
    std::string message;
    Json data = Json::object();
};
[[noreturn]] void rpcFail(int code, const std::string& message, Json data = Json::object()) {
    throw RpcError{code, message, std::move(data)};
}

std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

int viewFromName(const std::string& s, int def = -1) {
    std::string v = lower(s);
    if (v == "breadboard" || v == "bb") return BB;
    if (v == "schematic" || v == "sch") return SCH;
    if (v == "pcb") return PCB;
    if (def >= 0 && v.empty()) return def;
    failIssue("UNKNOWN_VIEW", "", "unknown view '" + s + "' (use breadboard, schematic or pcb)");
}

Props propsFromJson(const Json& j) {
    Props p;
    for (auto& kv : j.members()) p[kv.first] = kv.second.isString() ? kv.second.str() : kv.second.dump();
    return p;
}

bool isInt(const Json& value) {
    double n = value.num();
    return value.isNumber() && n >= std::numeric_limits<int>::min() &&
           n <= std::numeric_limits<int>::max() && std::trunc(n) == n;
}

bool instrumentType(const std::string& type) {
    return type=="tbs1052b" || type=="sds824xhd" || type=="sdg1032x" || type=="utp1306" ||
           type=="multimeter" || type=="test_probe";
}

void validateInstrument(const std::string& type, const Props& current, const Props& patch) {
    if (patch.empty() || !instrumentType(type)) return;
    auto candidate=mergedProps(type,current);
    for (const auto& kv:patch) candidate[kv.first]=kv.second;
    const auto fields=pv::mcp::instrumentSettings(type,candidate);
    for (const auto& kv:patch) {
        auto it=fields.find(kv.first);
        std::string path="/arguments/properties/";
        for (char c:kv.first) {
            if (c=='~') path+="~0";
            else if (c=='/') path+="~1";
            else path+=c;
        }
        if (it==fields.end()) failIssue("INVALID_ARGUMENTS",path,"Unknown "+type+" setting. Check get_part_info or bench_status detail=controls.");
        if (!it->second.accepts(kv.second))
            failIssue("INVALID_ARGUMENTS",path,"Invalid "+type+" setting. Expected "+it->second.describe().dump());
    }
    if (type=="sds824xhd" && candidate.at("triggerType")=="Serial" &&
        (patch.count("triggerType") || patch.count("serialProtocol") || patch.count("trigger") ||
         patch.count("serialSecond") || patch.count("serialCS"))) {
        const auto& bus=candidate.at("serialProtocol");
        const auto& source=candidate.at("trigger");
        const auto& second=candidate.at("serialSecond");
        if (!fields.at("serialCondition").accepts(candidate.at("serialCondition")))
            failIssue("INVALID_ARGUMENTS","/arguments/properties/serialCondition",
                      "Choose a condition for "+bus+": "+fields.at("serialCondition").describe().dump());
        if (source=="Free")
            failIssue("INVALID_ARGUMENTS","/arguments/properties/trigger","Choose a serial trigger channel.");
        if ((bus=="SPI" || bus=="I2C") && source==second)
            failIssue("INVALID_ARGUMENTS","/arguments/properties/serialSecond","Use separate clock and data channels.");
        if (bus=="SPI" && (candidate.at("serialCS")==source || candidate.at("serialCS")==second))
            failIssue("INVALID_ARGUMENTS","/arguments/properties/serialCS","Choose a separate SPI chip select.");
    }
}

void validateAnalysis(const Json& args, const std::string& op, int channels) {
    const bool spi=op=="SPI", uart=op=="UART", i2c=op=="I2C", can=op=="CAN", lin=op=="LIN";
    const bool serial=spi || uart || i2c || can || lin;
    auto reject=[](const char* key,const char* message) {
        failIssue("INVALID_ARGUMENTS",std::string("/arguments/")+key,message);
    };
    auto requireMode=[&](bool allowed,std::initializer_list<const char*> keys) {
        if (!allowed) for (auto key:keys)
            if (args.has(key)) reject(key,"This option does not apply to the selected analysis.");
    };
    if (serial && channels!=4) reject("analysis","Serial decoding requires an SDS824X HD.");
    requireMode(serial,{"threshold"});
    requireMode(serial && !lin,{"threshold2"});
    if (op=="Add" || op=="Subtract" || op=="Multiply") {
        if (channels!=4) reject("analysis","Arbitrary channel pairs require SDS824X HD.");
        auto channel=[](const std::string& s) { return s=="CH1" || s=="CH2" || s=="CH3" || s=="CH4"; };
        if (!channel(args["source"].str())) reject("source","Choose the first operand.");
        if (!channel(args["second"].str()) || args["second"].str()==args["source"].str())
            reject("second","Choose a distinct second input.");
    } else requireMode(serial && !lin,{"second"});
    requireMode(uart,{"stop","parity","idleHigh"});
    requireMode(uart || can || lin,{"baud"});
    requireMode(uart || spi,{"bits","msb"});
    requireMode(i2c,{"includeRW"});
    requireMode(spi,{"miso","cs","threshold3","threshold4","csType","timeout","falling"});
    if (!serial) return;
    const auto source=args["source"].str("CH1"), second=args["second"].str("CH2");
    const auto miso=args["miso"].str("Off"), cs=args["cs"].str("CH3");
    const bool timed=args["csType"].str()=="Clock Timeout";
    if (!lin && (second==source || (second=="Off" && i2c)))
        reject("second","Select distinct inputs. I2C needs both SCL and SDA.");
    if (spi) {
        if (miso==source || miso==second)
            reject("miso","Use separate clock and data channels and enable at least one data line.");
        if (!timed && (cs==source || cs==second || cs==miso))
            reject("cs","Choose a separate CS channel or use Clock Timeout.");
        requireMode(!timed,{"cs","threshold4"});
        requireMode(timed,{"timeout"});
        if (args.has("timeout") && (!args["timeout"].isNumber() || !std::isfinite(args["timeout"].num()) || args["timeout"].num()<=0))
            reject("timeout","Clock timeout must be positive and finite in seconds.");
    }
    for (auto key:{"threshold","threshold2","threshold3","threshold4"})
        if (args.has(key) && (!args[key].isNumber() || !std::isfinite(args[key].num())))
            reject(key,"Use a finite voltage.");
    if (args.has("baud") && (!isInt(args["baud"]) || args["baud"].num()<=0))
        reject("baud","Use a positive integer bit rate.");
    if (args.has("bits") && (!isInt(args["bits"]) || args["bits"].num()<(spi?4:5) || args["bits"].num()>(spi?32:8)))
        reject("bits","Use 5 to 8 UART data bits or 4 to 32 SPI word bits.");
    const auto stop=args["stop"].num(1);
    if (args.has("stop") && (!args["stop"].isNumber() || (stop!=1 && stop!=1.5 && stop!=2)))
        reject("stop","Use 1, 1.5 or 2 stop bits.");
}

int quarterTurns(const Json& value) {
    double n = value.num();
    if (!value.isNumber() || (n != 0 && n != 90 && n != 180 && n != 270))
        failIssue("INVALID_ROTATION", "", "rotation must be 0, 90, 180 or 270");
    return static_cast<int>(n) / 90;
}

// Limit MCP placements to a usable circuit space: integer spatial-grid
// conversions stay far from overflow and float retains mil-level precision.
constexpr double kMaxPlacementMil = 1e7;

bool worldCoordinate(double n) {
    return std::isfinite(n) && std::abs(n) <= kMaxPlacementMil;
}

float coordinate(const Json& value) {
    if (!worldCoordinate(value.num())) failIssue("COORDINATE_OUT_OF_RANGE", "", "coordinate out of range (maximum 10,000,000 mil)");
    return value.f();
}

void validatePlacement(const PartDef& def, const Xform& placement, int view) {
    const auto check = [](Vec2 p) {
        if (!worldCoordinate(p.x) || !worldCoordinate(p.y)) failIssue("GEOMETRY_OUT_OF_RANGE", "", "part geometry out of range");
    };
    check(placement.pos);
    if (!def.inView(view)) return;
    for (const auto& pin : def.pins) check(placement.apply(pin.pos[view]));
    const auto& bounds = def.bounds[view];
    check(placement.apply({bounds.x, bounds.y}));
    check(placement.apply({bounds.r(), bounds.b()}));
}

// Tools that only look: they never commit this server to its own design, so an
// app that appears later can still be attached to. This is the attach policy, not
// the tool traits: a long computation (simulate) still pins the private design.
bool isReadOnlyTool(const std::string& name) {
    // One source of truth: the table's effect traits decide what can write.
    const auto* spec = pv::mcp::findToolSpec(name);
    return spec == nullptr || spec->traits.readOnly();
}

class Server {
public:
    Server()
        : doc_(ownDoc_), live_(false), commands_(doc_), operations_(doc_, operationOptions()),
          instance_(operations_.instanceId()), resourceTools_(doc_) {
        observeCommands();
    }
    explicit Server(Document& live)
        : doc_(live), live_(true), commands_(doc_), operations_(doc_, operationOptions()),
          instance_(operations_.instanceId()), resourceTools_(doc_) {
        observeCommands();
    }
    Json handle(const Json& msg, bool& reply);
    static const Json& tools();
    pv::mcp::BenchSession benchSession;
    pv::vep::Session standaloneVep;
    pv::vep::Session* vep = &standaloneVep;
    // Transport metadata of the tools/call being served (target binding and the
    // caller's idempotency key). Set by handle(), read by the proxy forwarder.
    const std::optional<pv::DocumentTarget>& pendingTarget() const { return pendingTarget_; }
    const std::string& pendingOperationId() const { return pendingOperationId_; }
    Json call(const std::string& name, const Json& a);
    // hooks (in-app session) and forwarding (proxy to the app)
    std::function<void()> beforeEdit, afterEdit, onReplaced;
    // Tool calls go to the app the user has open, when this server can find one.
    // kSent: the app answered into `text`; kNoApp: nothing to attach to, so the
    // call runs on this server's own design; kFailed: the app is gone mid-session.
    enum class Forward { kSent, kNoApp, kFailed };
    std::function<Forward(const std::string& name, const Json& args, std::string& text, bool& isError,
                          std::string& image, Json& errorDetails)> forward;
    // `look`: the app draws the view and returns PNG bytes (base64 for MCP content).
    // Only the in-app session has a renderer; a standalone server has no window.
    std::function<bool(int view, std::string& png, std::string& err)> render;
    // PNG returned by the last tool call, as base64 (the tools/call result carries it
    // as an image content block). Cleared at the start of every call.
    std::string imageB64;
    // Is the design behind `forward` live right now? (the initialize instructions)
    std::function<bool()> connected;
    // Ledger methods served by the attached app (operations/query, /cancel, /undo).
    // Returns false when this server must answer from its own ledger.
    std::function<bool(const std::string& method, const Json& params, Json& result, bool& isError)> remoteOperations;
    std::function<void(const std::string& name, const Json& args)> onLocalSuccess;
    // In-process command observer (tests): one event per document command attempt.
    std::function<void(const pv::CommandEvent&)> onCommand;

private:
    Document ownDoc_;
    Document& doc_;
    bool live_ = false;
    std::string path_;
    pv::CommandService commands_;
    // Target binding, ledger and replay for this server's own design (T14C).
    // Durable receipts are used only when a data root was supplied explicitly:
    // a standalone stdio server must not write into the user's real store.
    pv::DocumentOperationSession operations_;
    std::string instance_;
    // T14B library/bundle/transaction adapter (routing only: the domain work lives
    // in src/mcp/mcp_resource_tools.h and src/mcp/mcp_bundle_tools.h).
    pv::mcp::ResourceTools resourceTools_;
    std::optional<pv::DocumentTarget> pendingTarget_;
    std::string pendingOperationId_;
    pv::mcp::ContextHints hints_;
    Json callImpl(const std::string& name, const Json& a);

    static pv::DocumentSessionOptions operationOptions() {
        pv::DocumentSessionOptions options;
#if defined(PV_NATIVE_STORAGE)
        if (const char* dir = std::getenv("PV_DOCUMENT_OPERATIONS_DIR"); dir && *dir)
            options.storeDir = std::filesystem::u8path(dir);
#endif
        return options;
    }

    void observeCommands() {
        commands_.setObserver([this](const pv::CommandEvent& event) {
            if (onCommand) onCommand(event);
        });
        // A ToolError thrown by a staged callback keeps its domain code instead of
        // being flattened into COMMAND_EXCEPTION.
        commands_.setExceptionTranslator([](std::exception_ptr error) -> std::optional<pv::CommandService::DomainRejection> {
            if (!error) return std::nullopt;
            try {
                std::rethrow_exception(error);
            } catch (const ToolError& e) {
                return pv::CommandService::DomainRejection{e.code, e.msg, e.pointer};
            } catch (...) {
                return std::nullopt;
            }
        });
    }
    static std::string newInstanceId() {
        std::random_device rd;
        char buf[33];
        std::snprintf(buf, sizeof buf, "%08x%08x%08x%08x", rd(), rd(), rd(), rd());
        return buf;
    }
    pv::CommandStamp stamp() { return commands_.stamp(instance_); }
    pv::CommandHooks editHooks() { return pv::CommandHooks{beforeEdit, afterEdit, onReplaced}; }

    // Stage one document edit on a candidate and commit it atomically. A rejected
    // candidate throws the legacy ToolError text; the live document is untouched.
    [[noreturn]] static void throwReport(const pv::CommandReport& report) {
        if (!report.issues.empty())
            failIssue(report.issues.front().code, report.issues.front().pointer, report.issues.front().message);
        throw ToolError("the document command was rejected");
    }
    template <class Edit>
    pv::CommandReport stage(pv::CommandKind kind, Edit edit) {
        pv::CommandReport report = commands_.apply(kind, stamp(), edit, editHooks());
        if (!report.ok()) throwReport(report);
        return report;
    }

    // ---- lookups ----
    PartInst& findPart(const Json& ref) { return findPartIn(doc_, ref); }
    static PartInst& findPartIn(Document& d, const Json& ref) {
        if (isInt(ref) && ref.num() > 0) {
            if (auto* p = d.part(ref.i())) return *p;
        } else if (ref.isString()) {
            for (auto& p : d.parts) if (p.label == ref.str() || std::to_string(p.id) == ref.str()) return p;
        }
        failIssue("PART_NOT_FOUND", "", "no part " + ref.dump() + " in the design (use get_design to list parts)");
    }
    static constexpr const char* sybPins =
        "Tiles 1-4 from left to right. Rows 1-60 from top to bottom, e.g. 1j1. "
        "Each row connects j-f and e-a separately. Side rails u (left) and l (right) "
        "split at 1-15, 16-35 and 36-50. Top buses P1_1 to P4_25, upper left first, "
        "then upper right, lower left and lower right. J1R, J1B, J2R and J2B are isolated clamps.";
    // Tiled carrier breadboards name their holes
    // <tile><row><column>, e.g. 3j14, and their power rows 3u1 / 3l50.
    struct TiledHoles { int tiles = 0, cols = 0, rowPins = 0; };
    static TiledHoles tiledHoles(const std::vector<PinDef>& pins) {
        TiledHoles t;
        for (auto& pin : pins) {
            const std::string& id = pin.id;
            if (id.size() < 3 || id[0] < '1' || id[0] > '9') continue;
            int n = std::atoi(id.c_str() + 2);
            t.tiles = std::max(t.tiles, id[0] - '0');
            if (id[1] == 'u' || id[1] == 'l') t.rowPins = std::max(t.rowPins, n);
            else t.cols = std::max(t.cols, n);
        }
        return t;
    }
    static int findPin(const PartInst& p, const Json& ref) {
        if (!p.def) failIssue("PIN_NOT_FOUND", "", "part " + p.label + " has no definition");
        if (!ref.isString() && (!isInt(ref) || ref.num() < 1)) failIssue("PIN_INVALID", "", "pin index must be a positive integer");
        const auto& pins = p.def->pins;
        std::string tok = ref.isString() ? ref.str() : std::to_string(ref.i());
        if (tok.empty()) failIssue("PIN_NOT_FOUND", "", "pin or hole reference cannot be empty");
        for (size_t i = 0; i < pins.size(); i++) if (pins[i].id == tok) return (int)i;
        for (size_t i = 0; i < pins.size(); i++) if (pins[i].name == tok) return (int)i;
        for (size_t i = 0; i < pins.size(); i++) {
            const std::string& n = pins[i].name;
            if (n.size() > tok.size() && n.compare(0, tok.size(), tok) == 0 && n[tok.size()] == '/') return (int)i;
        }
        for (size_t i = 0; i < pins.size(); i++) if (lower(pins[i].name) == lower(tok) || lower(pins[i].id) == lower(tok)) return (int)i;
        // "OE" finds the active-low pin "~OE"
        for (size_t i = 0; i < pins.size(); i++) if (pins[i].name.size() > 1 && pins[i].name[0] == '~' && lower(pins[i].name.substr(1)) == lower(tok)) return (int)i;
        if (ref.isNumber() && static_cast<size_t>(ref.i()) <= pins.size()) return ref.i() - 1;
        if (p.def->isBreadboard) {
            int cols = 0, rail = 0;
            for (auto& pin : pins) {
                if (pin.id[0] == 'a') cols = std::max(cols, std::atoi(pin.id.c_str() + 1));
                if (pin.id.rfind("tp", 0) == 0) rail = std::max(rail, std::atoi(pin.id.c_str() + 2));
            }
            if (p.def->title == "SYB-500") failIssue("PIN_NOT_FOUND", "", sybPins);
            TiledHoles t = tiledHoles(pins);
            if (t.tiles)
                failIssue("PIN_NOT_FOUND", "", "breadboard " + p.label + " has no hole '" + tok + "'. Hole ids are <tile><row><column>: 1a1…" +
                     std::to_string(t.tiles) + "j" + std::to_string(t.cols) + " for the field holes (rows a–e and f–j, the tile "
                     "number leads); the segmented power rows are 1u1…" + std::to_string(t.tiles) + "u" + std::to_string(t.rowPins) +
                     " (top edge) and 1l1…" + std::to_string(t.tiles) + "l" + std::to_string(t.rowPins) + " (bottom edge), numbered left to right");
            failIssue("PIN_NOT_FOUND", "", "breadboard " + p.label + " has no hole '" + tok + "'. Holes are a1…j" + std::to_string(cols) +
                 (rail ? "; power rails are tp1…tp" + std::to_string(rail) + ", tn1…tn" + std::to_string(rail) + ", bp1…bp" + std::to_string(rail) +
                             ", bn1…bn" + std::to_string(rail) + " (rail holes are numbered on their own, not by column)"
                       : ""));
        }
        std::string list;
        for (size_t i = 0; i < pins.size() && i < 60; i++) list += (i ? ", " : "") + pins[i].id;
        failIssue("PIN_NOT_FOUND", "", "part " + p.label + " has no pin '" + tok + "'. Pins: " + list + (pins.size() > 60 ? ", …" : ""));
    }

    Connectivity projectConn() const {
        Connectivity c;
        c.buildForProject(doc_);
        return c;
    }

    Connectivity conn() const {
        Connectivity c;
        c.build(doc_);
        return c;
    }

    // The specs stored in the design (no simulation): what a client sees in get_design.
    Json specsStoredJson() const {
        Json arr = Json::array();
        for (size_t i = 0; i < doc_.specs.size(); i++) {
            const Spec& s = doc_.specs[i];
            Json o = Json::object();
            o.set("index", (int)i);
            o.set("signal", s.signal);
            o.set("check", s.check);
            o.set("min", s.lo);
            o.set("max", s.hi);
            o.set("description", specDescribe(s));
            if (!s.note.empty()) o.set("note", s.note);
            if (!s.author.empty()) o.set("author", s.author);
            arr.push(o);
        }
        return arr;
    }
    // The specs checked against one simulation run: pass/FAIL, measured value, waveform.
    Json specsCheckedJson(bool tolerances) const {
        auto sweep = tolerances ? stressSpecs(doc_) : StressResult{};
        const auto res = sweep.nominal.empty() ? checkSpecs(doc_, projectConn()) : std::move(sweep.nominal);
        Json arr = Json::array();
        int pass = 0;
        for (size_t i = 0; i < doc_.specs.size(); i++) {
            const Spec& s = doc_.specs[i];
            Json o = Json::object();
            o.set("index", (int)i);
            o.set("signal", s.signal);
            o.set("check", s.check);
            o.set("description", specDescribe(s));
            o.set("pass", res[i].pass);
            if (res[i].error) o.set("error", true);
            o.set("measured", res[i].measured);
            if (!res[i].wave.empty()) o.set("waveform", res[i].wave);
            if (tolerances) {
                const auto& row = sweep.specs[i];
                Json scan = Json::object();
                scan.set("axes", sweep.axes);
                scan.set("cases", sweep.corners);
                scan.set("samples", row.samples);
                scan.set("holds", row.holds);
                if (row.samples && s.check != "no_damage") {
                    scan.set("min", row.lo);
                    scan.set("max", row.hi);
                    scan.set("unit", row.unit);
                }
                if (!row.failsAt.empty()) {
                    scan.set("fails_at", row.failsAt);
                    scan.set("measured_there", row.failMeasured);
                }
                if (row.error) {
                    scan.set("error_at", row.errorAt);
                    scan.set("error", row.errorMessage);
                }
                o.set("tolerance", scan);
            }
            if (!s.note.empty()) o.set("note", s.note);
            arr.push(o);
            if (res[i].pass) pass++;
        }
        Json out = Json::object();
        out.set("summary", std::to_string(pass) + "/" + std::to_string(doc_.specs.size()) + " specs pass");
        if (tolerances) {
            std::string note = "Summary and pass are nominal. See tolerance.holds for the grouped scan including nominal.";
            if (!sweep.note.empty()) note += " " + sweep.note;
            out.set("note", note);
        }
        out.set("specs", arr);
        return out;
    }

    // A probe's summary as JSON (see probe.h): rounded so the text stays readable.
    static Json traceJson(const Trace& t) {
        Json j = Json::object();
        auto r3 = [](double v) { return std::round(v * 1000) / 1000; };
        j.set("unit", t.unit);
        j.set("min", r3(t.min));
        j.set("max", r3(t.max));
        j.set("mean", r3(t.mean));
        if (t.freq > 0) {
            j.set("frequency_hz", r3(t.freq));
            j.set("duty", std::round(t.duty * 100) / 100);
            j.set("cycles_seen", t.cycles);
        } else {
            j.set("oscillating", false);
        }
        j.set("waveform", t.wave);
        return j;
    }

    // ---- JSON views of the model ----
    static Json pinList(const PartDef& d) {
        Json a = Json::array();
        for (auto& p : d.pins) {
            Json j = Json::object();
            j.set("id", p.id);
            if (p.name != p.id) j.set("name", p.name);
            a.push(j);
        }
        return a;
    }
    static Json partSummary(const PartInst& p, bool identityOnly = false) {
        Json j = Json::object();
        j.set("id", p.id);
        j.set("label", p.label);
        j.set("type", p.type);
        if (identityOnly) return j;
        j.set("title", p.def ? p.def->title : p.type);
        Json props = Json::object();
        for (auto& kv : mergedProps(p.type, p.props)) props.set(kv.first, kv.second);
        j.set("properties", props);
        Json pos = Json::object();
        for (int v = 0; v < NUM_VIEWS; v++) {
            if (!p.inView(v)) continue;
            // A board's position is its anchor in world coordinates. Classic
            // definitions carry the anchor in the first pin; normalized templates
            // carry it at the origin, so this keeps the reported frame stable.
            Vec2 anchorWorld = p.place[v].pos;
            if (p.def && (p.def->isBreadboard || p.def->isBoard) && !p.def->pins.empty())
                anchorWorld += p.place[v].dir(p.def->pins.front().pos[v]);
            Json x = Json::object();
            x.set("x", anchorWorld.x);
            x.set("y", anchorWorld.y);
            if (p.place[v].rot) x.set("rotation", p.place[v].rot * 90);
            if (p.place[v].flip) x.set("flip", true);
            pos.set(viewKey(v), x);
        }
        j.set("position", pos);
        if (!p.code.empty()) j.set("code", p.code);
        Json hid = Json::array();
        for (int v = 0; v < NUM_VIEWS; v++) if (p.hiddenIn(v)) hid.push(viewKey(v));
        if (hid.size()) j.set("hiddenIn", hid);
        if (p.locked) j.set("locked", true);
        return j;
    }
    std::string pinRefName(const PinRef& r) const {
        const PartInst* p = doc_.part(r.part);
        if (!p) return "?";
        return p->label + "." + p->def->pins[(size_t)r.pin].id;
    }
    Json netsJson(const Connectivity& c, bool includeBreadboards) const {
        Json a = Json::array();
        for (int n = 0; n < c.numNets(); n++) {
            Json pins = Json::array();
            int real = 0;
            for (auto& r : c.netPins(n)) {
                const PartInst* p = doc_.part(r.part);
                if (!p) continue;
                if (p->def->isBreadboard && !includeBreadboards) continue;
                pins.push(pinRefName(r));
                real++;
            }
            if (real < 2) continue;
            Json j = Json::object();
            j.set("net", c.netName(n));
            j.set("pins", pins);
            a.push(j);
        }
        return a;
    }

    // Breadboard simulation ignores schematic symbols, so the conductor called
    // GND in get_design may be N29 here. Keep the physical key and expose the
    // symbol as a second lookup only if the device pins match in both graphs.
    // This is a projection of the result, never an input to the solver.
    void addVoltageAliases(const Connectivity& physical, Json& volts) const {
        if (!physical.breadboardOnly() || !volts.size()) return;
        const auto symbol = [](const PartInst& p) { return p.def && !p.def->netProp.empty(); };
        if (std::none_of(doc_.parts.begin(), doc_.parts.end(), symbol)) return;

        const Connectivity logical = conn();
        // One spelling may refer to different local scopes. Also reject a net
        // carrying conflicting symbols/labels, including symbols hidden by the
        // first-name-wins rule in Connectivity::netSymbolName.
        std::map<std::string, int> owner;
        std::set<int> conflict;
        auto record = [&](int net, const std::string& name) {
            if (net < 0 || name.empty()) return;
            const auto key = pv::foldNetName(name);
            auto it = owner.emplace(key, net).first;
            if (it->second != net) it->second = -1;
            if (key != pv::foldNetName(logical.netName(net))) conflict.insert(net);
        };
        for (const auto& p : doc_.parts)
            if (symbol(p)) record(logical.netOf(p.id, 0), p.prop(p.def->netProp));
        for (const auto& l : doc_.netLabels) record(logical.netOf(l.part, l.pin), l.name);

        for (const auto& entry : owner) {
            const int net = entry.second;
            if (net < 0 || conflict.count(net)) continue;
            const auto name = logical.netSymbolName(net);
            if (name.empty() || volts.has(name.c_str())) continue;
            int source = -1;
            for (const auto& pin : logical.netPins(net)) {
                const auto* p = doc_.part(pin.part);
                if (!p || p->def->isBreadboard || symbol(*p)) continue;
                const int id = physical.netOf(pin.part, pin.pin);
                if (id < 0 || (source >= 0 && id != source)) { source = -1; break; }
                source = id;
            }
            if (source < 0 || physical.netHasLabel(source) || !physical.netSymbolName(source).empty()) continue;
            const auto key = physical.netName(source);
            if (!volts.has(key.c_str())) continue;
            const auto& pins = physical.netPins(source);
            if (std::all_of(pins.begin(), pins.end(), [&](const PinRef& pin) {
                    return logical.netOf(pin.part, pin.pin) == net;
                })) volts.set(name, volts[key]);
        }
    }

    // Auto-placement: parts added without coordinates fill rows left to right,
    // wrapping to a new row, below whatever is already in the view.
    struct Cursor {
        bool init = false;
        float x0 = 0, x = 0, y = 0, rowH = 0;
    };
    std::array<Cursor, NUM_VIEWS> cursor_{};
    void resetCursors() { cursor_ = {}; }

    Vec2 freeSpot(int view, const PartDef& def, Cursor& c) const {
        if (!c.init) {
            float minX = 1e9f, maxY = -1e9f;
            for (auto& p : doc_.parts) {
                if (!p.inView(view)) continue;
                Rect r = p.worldBounds(view);
                minX = std::min(minX, r.x);
                maxY = std::max(maxY, r.y + r.h);
            }
            c.init = true;
            c.x0 = c.x = minX < 1e8f ? std::round(minX / 100) * 100 : 0;
            c.y = maxY > -1e8f ? std::round((maxY + 500) / 100) * 100 : 0;
            c.rowH = 0;
        }
        const float rowWidth = view == SCH ? 6000.f : 5000.f;
        Rect b = def.bounds[view];
        if (c.x > c.x0 && c.x + b.w > c.x0 + rowWidth) {
            c.x = c.x0;
            c.y += c.rowH + 400;
            c.rowH = 0;
        }
        Vec2 pos(std::round((c.x - b.x) / 100) * 100, std::round((c.y - b.y) / 100) * 100);
        c.x += b.w + 300;
        c.rowH = std::max(c.rowH, b.h);
        return pos;
    }

    Json wireSummary(const Wire& w, bool trajectory = false) const {
        Json x = Json::object();
        x.set("id", w.id);
        x.set("view", viewKey(w.view));
        x.set("style", w.freehand ? "freehand" : "routed");
        if (trajectory) x.set("pointCount", (int)w.pts.size());
        for (int i=0;i<2;++i) {
            const auto& end = w.ends[i];
            x.set(i ? "to" : "from", end.attached() ? pinRefName({end.part,end.pin}) : "free");
        }
        if (trajectory) {
            Json points = Json::array();
            for (const Vec2 p : w.pts) {
                Json point = Json::object();
                point.set("x",p.x);
                point.set("y",p.y);
                points.push(point);
            }
            x.set("points",points);
        }
        return x;
    }

    static void applyPath(const Document& d, Wire& wire, bool freehand, const Json& points) {
        if (freehand && !supportsFreehand(wire.view))
            failIssue("UNSUPPORTED_WIRE_STYLE","/arguments/style","PCB traces require conventional routing.");
        if (points.isArray()) {
            if (!freehand || !points.size() || points.size()>2048)
                failIssue("INVALID_ARGUMENTS","/arguments/points","Use 1–2048 intermediate samples for a freehand path.");
            const Vec2 end = wire.pts.back();
            wire.pts.resize(1);
            for (const auto& sample : points.items())
                wire.pts.push_back({coordinate(sample["x"]),coordinate(sample["y"])});
            wire.pts.push_back(end);
            wire.freehand = false;
        }
        if (wire.freehand!=freehand && !setWireFreehand(d,wire,freehand))
            failIssue("WIRE_CONVERSION_FAILED","/arguments/style","This wire cannot be converted.");
    }

    static void addWire(Document& d, int view, const PartInst& a, int pa, const PartInst& b, int pb,
                        uint32_t color, const Json& args) {
        Wire w;
        w.id = d.newId();
        w.view = view;
        Vec2 p0 = a.pinPos(pa, view), p1 = b.pinPos(pb, view);
        w.pts = {p0};
        const auto style = args["style"].str("auto");
        const bool freehand = style=="freehand" || (style=="auto" &&
            (args.has("points") || (supportsFreehand(view) && defaultFreehand(d,WireEnd{a.id,pa},view))));
        if (!freehand && view == SCH && p0.x != p1.x && p0.y != p1.y) w.pts.push_back({p1.x, p0.y});
        w.pts.push_back(p1);
        w.ends[0] = {a.id, pa};
        w.ends[1] = {b.id, pb};
        w.color = color;
        w.width = d.rules.traceWidth;
        applyPath(d,w,freehand,args["points"]);
        if (supportsFreehand(view)) {
            markWireAttached(d,w,0);
            markWireAttached(d,w,1);
        }
        d.wires.push_back(std::move(w));
    }

    static std::string text(const Json& j) { return j.dump(); }
};

const Json& Server::tools() {
    static const Json t = [] {
        const char* mode = std::getenv("PV_MCP_CATALOG");
        return pv::mcp::toolDescriptors(!mode || std::string_view(mode) != "inputs");
    }();
    return t;
}

namespace {
Json issueData(const std::string& tool, const std::string& pointer, const std::string& kind) {
    Json data = Json::object();
    if (!tool.empty()) data.set("tool", tool);
    if (!pointer.empty()) data.set("pointer", pointer);
    if (!kind.empty()) data.set("kind", kind);
    return data;
}
}  // namespace

// Validate the request against the single ToolSpec table. The schema is enforced
// at runtime; unknown fields and wrong types are rejected instead of defaulted.
// In strict protocol mode these are JSON-RPC -32602 errors with an argument
// pointer; the frozen legacy channel (T03) keeps the tool-result wording.
void validateToolCall(const std::string& name, const Json& a) {
    const pv::mcp::ToolSpec* spec = pv::mcp::findToolSpec(name);
    if (!spec) {
        if (strictProtocolErrors()) rpcFail(-32602, "unknown tool '" + name + "'", issueData(name, "", "tool"));
        failIssue("UNKNOWN_TOOL", "", "unknown tool '" + name + "'");
    }
    pv::mcp::SchemaViolation violation;
    if (pv::mcp::validateArguments(spec->inputSchema, a, &violation)) return;
    if (strictProtocolErrors()) rpcFail(-32602, violation.message, issueData(name, violation.pointer, "arguments"));
    failIssue("INVALID_ARGUMENTS", violation.pointer, violation.message);
}

Json Server::call(const std::string& name, const Json& a) {
    imageB64.clear();
    validateToolCall(name, a);
    if (!pv::isDocumentCommandTool(name)) return callImpl(name, a);
    // Every document command carries the explicit target binding (server
    // instance, uid, epoch, revision), is admitted through the operation ledger
    // and gets exactly one receipt. A lost response replays instead of applying
    // twice; a moved target fails closed.
    pv::OperationCall call;
    call.toolName = name;
    call.arguments = a;
    call.target = pendingTarget_;
    call.operationId = pendingOperationId_;
    auto captured = std::make_shared<std::optional<ToolError>>();
    auto outcome = operations_.executeOnDocumentThread(call, [&]() -> pv::ToolCallResult {
        pv::ToolCallResult result;
        try {
            result.value = callImpl(name, a);
            result.text = text(result.value);
        } catch (const ToolError& error) {
            *captured = error;
            result.isError = true;
            result.text = "Error: " + error.msg;
        }
        return result;
    });
    if (!outcome.ok()) {
        if (captured->has_value()) throw **captured;  // keep the legacy wording and issue
        std::string message = outcome.text;
        const std::string prefix = "Error: ";
        if (message.rfind(prefix, 0) == 0) message = message.substr(prefix.size());
        throw ToolError(message, outcome.error.empty() ? "COMMAND_REJECTED" : outcome.error);
    }
    if (!outcome.value.isNull()) return outcome.value;
    // A replay whose original payload was not retained (durable receipt only).
    Json replayed = Json::object();
    replayed.set("replayed", true);
    replayed.set("receipt", pv::receiptJson(outcome.receipt));
    return replayed;
}

Json Server::callImpl(const std::string& name, const Json& a) {
    // T14B surface: library, template/component, both bundle kinds, library
    // settings, placement analysis and receipt-targeted undo/redo. The adapter
    // owns no parsing/validation/commit of its own; it calls the domain services.
    if (pv::mcp::ResourceTools::handles(name)) {
        pv::mcp::ResourceToolContext context{
            doc_, commands_, editHooks(), operations_,
            [this]() -> std::optional<pv::DocumentTarget> { return pendingTarget_; }};
        pv::mcp::ResourceToolResult result = resourceTools_.call(name, a, context);
        if (!result.ok)
            failIssue(result.failure.code, result.failure.pointer, result.failure.message,
                      result.failure.severity, result.value.isNull() ? Json() : std::move(result.value));
        return result.value;
    }
    if (name == "list_parts") {
        std::string q = lower(a["query"].str()), cat = lower(a["category"].str());
        std::vector<std::string> words;
        for (size_t i = 0; i <= q.size();) {
            size_t e = q.find(' ', i);
            if (e == std::string::npos) e = q.size();
            if (e > i) words.push_back(q.substr(i, e - i));
            i = e + 1;
        }
        // Words people (and agents) search with that parts don't spell out, ported from
        // upstream 8bc5c0c: "imu" must find the MPU-6050, "drone" the flight controller.
        static const std::map<std::string, std::vector<std::string>> synonyms = {
            {"imu", {"gyro", "accel", "imu", "motion"}},     {"motion", {"gyro", "accel", "motion", "pir"}},
            {"gyroscope", {"gyro"}},                          {"accelerometer", {"accel"}},
            {"baro", {"pressure", "barometer", "baro"}},      {"barometer", {"pressure", "barometer"}},
            {"altitude", {"pressure", "altitude"}},           {"compass", {"compass", "magnet"}},
            {"magnetometer", {"magnet", "compass"}},          {"esc", {"esc", "speed controller"}},
            {"brushless", {"brushless", "bldc"}},             {"bldc", {"brushless", "bldc"}},
            {"lipo", {"lipo", "li-po", "lithium polymer"}},  {"battery", {"battery", "cell", "lipo"}},
            {"drone", {"drone", "quadcopter", "flight", "multirotor"}}, {"quadcopter", {"drone", "quadcopter", "flight"}},
            {"servo", {"servo"}},                             {"temperature", {"temperature", "thermo"}},
            {"distance", {"distance", "ultrasonic", "range", "lidar"}}, {"mcu", {"microcontroller", "mcu"}},
            {"microcontroller", {"microcontroller", "mcu", "arduino", "esp32", "stm32"}},
        };
        auto has = [](const std::string& hay, const std::string& w) {  // at the start of a word: "imu" must not match "simulated"
            for (size_t pos = hay.find(w); pos != std::string::npos; pos = hay.find(w, pos + 1))
                if (pos == 0 || !std::isalnum((unsigned char)hay[pos - 1])) return true;
            return false;
        };
        auto matches = [&](const std::string& hay) {
            for (auto& w : words) {
                bool hit = has(hay, w);
                if (!hit)
                    if (auto it = synonyms.find(w); it != synonyms.end())
                        for (auto& alt : it->second) if (has(hay, alt)) { hit = true; break; }
                if (!hit) return false;
            }
            return true;
        };
        Json out = Json::array();
        int total = 0;
        std::set<std::string> seen;
        for (auto& e : partLibrary()) {
            if (!cat.empty() && lower(e.category) != cat) continue;
            std::string hay = lower(e.title + " " + e.type + " " + e.category);
            Props mp = mergedProps(e.type, e.props);  // part numbers are searchable too ("NE555")
            auto pt = mp.find("part");
            if (pt != mp.end()) hay += " " + lower(pt->second);
            if (!words.empty())
                if (PartDefPtr d = getPartDef(e.type, e.props)) hay += " " + lower(d->description);
            if (!words.empty() && !matches(hay)) continue;
            seen.insert(e.type);
            if (++total > 80) continue;
            Json j = Json::object();
            j.set("type", e.type);
            j.set("title", e.title);
            j.set("category", e.category);
            if (!e.props.empty()) {
                Json p = Json::object();
                for (auto& kv : e.props) p.set(kv.first, kv.second);
                j.set("properties", p);
            }
            out.push(j);
        }
        // Custom models (imported .dezpart files and installed models) are not in
        // partLibrary(); list them too so an AI can use what the user authored.
        for (auto& e : customPartEntries()) {
            if (seen.count(e.type)) continue;
            if (!cat.empty() && lower(e.category) != cat) continue;
            PartDefPtr d = getPartDef(e.type, {});
            std::string hay = lower(e.title + " " + e.type + " " + e.category + (d ? " " + d->tags + " " + d->description : ""));
            if (!matches(hay)) continue;
            if (++total > 80) continue;
            Json j = Json::object();
            j.set("type", e.type);
            j.set("title", e.title);
            j.set("category", e.category);
            j.set("custom", true);
            out.push(j);
        }
        Json r = Json::object();
        r.set("parts", out);
        if (total > 80) r.set("note", std::to_string(total) + " matches; showing 80. Narrow the query.");
        if (q.empty() && cat.empty()) {
            Json cats = Json::array();
            for (auto& c : partCategories()) cats.push(c);
            cats.push("Custom");
            r.set("categories", cats);
        }
        return r;
    }
    if (name == "get_part_info") {
        std::string type = a["type"].str();
        PartDefPtr d = getPartDef(type, propsFromJson(a["properties"]));
        if (!d) fail("unknown part type '" + type + "' (use list_parts)");
        Json j = Json::object();
        j.set("type", type);
        j.set("title", d->title);
        j.set("category", d->category);
        j.set("description", d->description);
        if (!d->datasheet.empty()) j.set("datasheet", d->datasheet);
        if (!d->tags.empty()) j.set("tags", d->tags);
        if (!d->silkscreen.empty()) j.set("silkscreen", d->silkscreen);
        j.set("custom", isCustomType(type));
        j.set("simulation", d->sim.empty() ? std::string("none (pinout only)") : d->sim);
        Json props = Json::object();
        for (auto& kv : mergedProps(type, propsFromJson(a["properties"]))) props.set(kv.first, kv.second);
        j.set("properties", props);
        Json defs = Json::array();
        for (auto& pd : d->propDefs) {
            Json x = Json::object();
            x.set("key", pd.key);
            x.set("label", pd.label);
            Json o = Json::array();
            for (auto& s : selectableOptions(*d, pd)) o.push(s);
            if (o.size()) x.set("options", o);
            defs.push(x);
        }
        // Panel settings omitted from the historical inspector descriptor.
        if (type=="tbs1052b") for (auto n:{"1","2"}) {
            Json pos=Json::object(), display=Json::object(), options=Json::array();
            pos.set("key",std::string("pos")+n);
            pos.set("label",std::string("CH")+n+" position (div)");
            display.set("key",std::string("display")+n);
            display.set("label",std::string("CH")+n+" display");
            options.push("On"); options.push("Off"); display.set("options",options);
            defs.push(pos); defs.push(display);
        }
        j.set("propertyDefinitions", defs);
        if (d->isBreadboard) {
            TiledHoles t = tiledHoles(d->pins);
            if (d->title == "SYB-500") j.set("pins", sybPins);
            else if (t.tiles)
                j.set("pins", "Hole ids are <tile><row><column>: 1a1…" + std::to_string(t.tiles) + "j" + std::to_string(t.cols) +
                                  " (a column's 5 holes above the channel and 5 below it are one net each, the two fields are separate); "
                                  "the segmented power rows are 1u1…" + std::to_string(t.tiles) + "u" + std::to_string(t.rowPins) +
                                  " (top) and 1l1…" + std::to_string(t.tiles) + "l" + std::to_string(t.rowPins) +
                                  " (bottom), ten 5-hole blocks wired 3-4-3 into three separate nets.");
            else
                j.set("pins", "Holes a1…j" + std::to_string(d->pins.size() > 400 ? 63 : d->pins.size() > 200 ? 30 : 17) +
                                  " (a–e and f–j columns connected); rails tp/tn (top +/−) and bp/bn (bottom +/−) numbered from 1.");
        } else {
            j.set("pins", pinList(*d));
        }
        return j;
    }
    if (name == "list_part_models") {
        std::string q = lower(a["query"].str()), scope = lower(a["scope"].str("all"));
        if (scope.empty()) scope = "all";
        Json out = Json::array();
        std::set<std::string> seen;
        auto add = [&](const LibEntry& e, const char* source) {
            PartDefPtr d = getPartDef(e.type, e.props);
            std::string hay = lower(e.title + " " + e.type + " " + e.category + (d ? " " + d->tags : ""));
            if (!q.empty() && hay.find(q) == std::string::npos) return;
            Json j = Json::object();
            j.set("type", e.type);
            j.set("name", e.title);
            j.set("category", e.category);
            j.set("source", source);
            if (d) j.set("pins", (int)d->pins.size());
            if (std::string(source) == "custom") {
                PartModel m;
                if (userPartModel(e.type, m)) {
                    j.set("installed", true);
                    j.set("file", m.path);
                    if (!m.meta.datasheet.empty()) j.set("datasheet", m.meta.datasheet);
                    if (!m.meta.tags.empty()) {
                        Json t = Json::array();
                        for (auto& s : m.meta.tags) t.push(s);
                        j.set("tags", t);
                    }
                } else {
                    j.set("installed", false);
                }
            }
            out.push(j);
        };
        if (scope != "custom")
            for (auto& e : partLibrary()) {
                seen.insert(e.type);
                add(e, "builtin");
            }
        if (scope != "builtin")
            for (auto& e : customPartEntries()) {
                if (seen.count(e.type)) continue;
                add(e, "custom");
            }
        Json r = Json::object();
        r.set("models", out);
        r.set("count", (int)out.size());
        return r;
    }
    if (name == "get_part_model") {
        std::string type = a["type"].str();
        PartModel m;
        if (!userPartModel(type, m)) {
            PartDefPtr d = getPartDef(type, {});
            if (!d) fail("unknown part type '" + type + "' (use list_part_models)");
            m.def = *d;
            m.meta.id = type;
            m.meta.name = d->title;
            m.meta.category = d->category;
            m.meta.datasheet = d->datasheet;
            m.meta.source = "builtin";
            std::string cur;
            for (char c : d->tags) {
                if (c == ' ' || c == ',') {
                    if (!cur.empty()) m.meta.tags.push_back(cur);
                    cur.clear();
                } else {
                    cur += c;
                }
            }
            if (!cur.empty()) m.meta.tags.push_back(cur);
        }
        return partModelToJson(m);
    }
    if (name == "import_part_model") {
        PartModel m;
        std::string err;
        std::string path = a["path"].str();
        // Exactly one bounded source: inline JSON, a datasheet block or a file.
        const int sources = (!path.empty() ? 1 : 0) + (a["json"].isObject() ? 1 : 0) +
                            (!a["block"].str().empty() ? 1 : 0);
        if (sources > 1) failIssue("EXCLUSIVE_SOURCE", "", "give exactly one of path, json or block");
        if (!path.empty()) {
            if (!readPartModelFile(path, m, &err)) fail(err);
        } else if (a["json"].isObject()) {
            if (!partModelFromJson(a["json"], m, &err)) fail(err);
        } else if (!a["block"].str().empty()) {
            Json doc = Json::object();
            doc.set("format", "designElectronics-part");
            doc.set("version", 2);
            doc.set("block", a["block"].str());
            if (!partModelFromJson(doc, m, &err)) fail(err);
        } else {
            fail("give a file path, a json model or a datasheet block");
        }
        std::vector<std::string> warns;
        if (!installPartModel(m, a["overwrite"].boolean(), &err, &warns)) fail(err);
        Json r = Json::object();
        r.set("ok", true);
        r.set("type", m.def.type);
        r.set("name", m.meta.name);
        r.set("pins", (int)m.def.pins.size());
        r.set("file", partModelPathFor(m.def.type));
        if (!warns.empty()) {
            Json w = Json::array();
            for (auto& s : warns) w.push(s);
            r.set("warnings", w);
        }
        r.set("hint", "Add it with add_part {\"type\": \"" + m.def.type + "\"}.");
        return r;
    }
    if (name == "export_part_model") {
        std::string type = a["type"].str();
        PartModel m;
        if (!userPartModel(type, m)) {
            PartDefPtr d = getPartDef(type, {});
            if (!d) fail("unknown part type '" + type + "' (use list_part_models)");
            m.def = *d;
            m.meta.id = type;
            m.meta.name = d->title;
            m.meta.category = d->category;
            m.meta.datasheet = d->datasheet;
            m.meta.source = "builtin";
        }
        std::string path = a["path"].str();
        if (path.empty()) return partModelToJson(m);
        std::string err;
        if (!writePartModelFile(path, m, &err)) fail(err);
        Json r = Json::object();
        r.set("ok", true);
        r.set("path", path);
        r.set("type", m.def.type);
        return r;
    }
    if (name == "delete_part_model") {
        std::string type = a["type"].str();
        std::string err;
        if (!removePartModel(type, &err)) fail(err);
        Json r = Json::object();
        r.set("ok", true);
        r.set("removed", type);
        return r;
    }
    if (name == "new_design") {
        Document replacement;
        replacement.title = a["title"].str("Untitled");
        replacement.notesText = a["notes"].str();
        // A replacement starts a new document epoch; the hook order stays
        // checkpoint -> replacement -> redraw for the existing GUI adapters.
        pv::CommandReport report =
            commands_.replace(pv::CommandKind::NewDesign, stamp(), std::move(replacement), editHooks());
        if (!report.ok()) throwReport(report);
        resetCursors();
        path_.clear();
        Json r = Json::object();
        r.set("ok", true);
        r.set("hint", "Find parts with list_parts and get_part_info. After add_part, preview breadboard contacts with "
                      "analyze_placement before place_on_breadboard. Use simulate for snapshots or measure for timing.");
        return r;
    }
    if (name == "open_design") {
        std::string p = a["path"].str();
        bool ok = false;
        std::string txt = readTextFile(p, &ok);
        if (!ok) fail("cannot read " + p);
        Document d;
        std::string err;
        if (!d.deserialize(txt, &err)) fail("not a ProtoVirtuo project file: " + err);
        pv::CommandReport report = commands_.replace(pv::CommandKind::OpenDesign, stamp(), std::move(d), editHooks());
        if (!report.ok()) throwReport(report);
        resetCursors();
        path_ = p;
        return call("get_design", Json::object());
    }
    if (name == "load_example") {
        const auto& ex = examples();
        if (!a.has("name")) {
            Json list = Json::array();
            for (auto& e : ex) list.push(e.title);
            Json r = Json::object();
            r.set("examples", list);
            return r;
        }
        int idx = -1;
        const Json& n = a["name"];
        for (size_t i = 0; i < ex.size(); i++) if (lower(ex[i].title) == lower(n.str())) idx = (int)i;
        if (idx < 0 && n.isNumber()) idx = n.i();  // validated as an int
        if (idx < 0 && n.isString()) {
            const auto& s = n.str();
            int number = -1;
            auto result = std::from_chars(s.data(), s.data() + s.size(), number);
            if (result.ec == std::errc() && result.ptr == s.data() + s.size()) idx = number;
        }
        if (idx < 0 || idx >= (int)ex.size()) fail("no such example; call load_example without a name to list them");
        Document replacement;
        ex[(size_t)idx].build(replacement);
        replacement.syncWireEnds();
        pv::CommandReport report =
            commands_.replace(pv::CommandKind::LoadExample, stamp(), std::move(replacement), editHooks());
        if (!report.ok()) throwReport(report);
        resetCursors();
        path_.clear();
        return call("get_design", Json::object());
    }
    if (name == "set_project_mode") {
        const bool multi = a["mode"].str()=="multi_view";
        stage(pv::CommandKind::SetProjectMode, [&](Document& d) { d.multiView = multi; });
        Json result = Json::object();
        result.set("mode",doc_.multiView ? "multi_view" : "breadboard");
        return result;
    }
    if (name == "attach_probe") {
        const PartInst& host = findPart(a["part"]);
        const int pin = findPin(host,a["pin"]);
        if (host.type=="test_probe" || !host.inView(BB))
            failIssue("INVALID_PROBE_TARGET","/arguments/part","Choose a breadboard hole or a physical component pin.");
        Xform transform;
        transform.pos = host.pinPos(pin,BB);
        transform.rot = a.has("rotation") ? quarterTurns(a["rotation"]) : 0;
        const std::string target = pinRefName({host.id,pin});
        int id = 0;
        stage(pv::CommandKind::AttachProbe,[&](Document& d) {
            auto& probe = d.addPart("test_probe",{{"color",a["color"].str("Red")}},transform.pos);
            probe.place[BB] = transform;
            validatePlacement(*probe.def,transform,BB);
            id = probe.id;
        });
        Json result = partSummary(*doc_.part(id));
        result.set("target",target);
        result.set("lead","lead");
        return result;
    }
    if (name == "vep") {
        try {
            auto result = pv::mcp::vepCall(*vep, doc_, a, newInstanceId);
            if (a["action"].str() == "start") benchSession.useClock(*vep);
            return result;
        } catch (const pv::mcp::VepError& e) {
            failIssue(e.code, e.pointer, e.message);
        }
    }
    if (name == "control_scope" && vep->active() && !vep->stale(doc_))
        failIssue("VEP_BUSY", "/arguments", "Stop the VEP clock before controlling acquisition");
    if (name == "bench_status") {
        if (a.has("board")!=a.has("hole"))
            failIssue("INVALID_ARGUMENTS","/arguments","Supply board and hole together.");
        const auto detail=a["detail"].str("full");
        const auto* target=a.has("part")?&findPart(a["part"]):nullptr;
        if (target && (!instrumentType(target->type) || a.has("board")))
            failIssue("INVALID_ARGUMENTS","/arguments/part","Select one instrument without a hole query.");
        if ((detail=="controls" || a.has("keys")) && !target)
            failIssue("INVALID_ARGUMENTS","/arguments/part","Specify one instrument for controls or keys.");
        std::set<std::string> keys;
        if (a.has("keys")) {
            if (detail=="summary" || !a["keys"].size())
                failIssue("INVALID_ARGUMENTS","/arguments/keys","Use nonempty keys with full or controls.");
            for (const auto& key:a["keys"].items()) keys.insert(key.str());
        }
        Json result = Json::object(), parts = Json::array();
        result.set("mode",doc_.multiView ? "multi_view" : "breadboard");
        result.set("live",benchSession.live());
        auto c = projectConn();
        const auto* frame = benchSession.frame(doc_);
        if (a.has("board")) {
            const auto& board = findPart(a["board"]);
            if (!board.def || !board.def->isBreadboard)
                failIssue("NOT_A_BREADBOARD","/arguments/board","Choose a breadboard.");
            const int pin = findPin(board,a["hole"]);
            const int net = c.netOf(board.id,pin);
            auto pos = board.pinPos(pin,BB);
            Json hole = Json::object(), bus = Json::array(), external = Json::array();
            hole.set("id",board.def->pins[pin].id);
            hole.set("x",pos.x);
            hole.set("y",pos.y);
            for (const auto& group : board.def->buses) {
                if (std::find(group.begin(),group.end(),pin)==group.end()) continue;
                for (int i : group) bus.push(board.def->pins[i].id);
                break;
            }
            if (!bus.size()) bus.push(board.def->pins[pin].id);
            if (net>=0) {
                hole.set("net",c.netName(net));
                for (const auto& peer : c.netPins(net))
                    if (peer.part!=board.id) external.push(pinRefName(peer));
            }
            hole.set("bus",bus);
            hole.set("externalPins",external);
            result.set("hole",hole);
        }
        for (const auto& p : doc_.parts) {
            if (!p.def || !(p.def->isBreadboard || instrumentType(p.type))) continue;
            if (target && target!=&p) continue;
            Json row = partSummary(p,detail!="full" || !keys.empty());
            if (detail=="controls" || !keys.empty()) {
                const auto values=p.effectiveProps();
                const auto fields=pv::mcp::instrumentSettings(p.type,values);
                for (const auto& key:keys) if (!fields.count(key))
                    failIssue("INVALID_ARGUMENTS","/arguments/keys","Unknown "+p.type+" setting: "+key);
                Json selected=Json::object();
                for (const auto& field:fields) {
                    if (!keys.empty() && !keys.count(field.first)) continue;
                    if (detail=="controls") selected.set(field.first,field.second.describe());
                    else if (values.count(field.first)) selected.set(field.first,values.at(field.first));
                }
                row.set(detail=="controls"?"controls":"properties",selected);
            }
            if (p.def->isBreadboard) {
                row.set("holesAndTerminals",(int)p.def->pins.size());
                row.set("groups",(int)p.def->buses.size());
                if (detail!="summary" && p.def->title=="SYB-500") row.set("layout",sybPins);
            } else {
                Json pins = Json::object();
                for (int i=0;i<(int)p.def->pins.size();++i) {
                    int n = c.netOf(p.id,i);
                    if (n>=0) pins.set(p.def->pins[i].id,c.netName(n));
                }
                row.set("pinNets",pins);
                if (p.type=="test_probe") {
                    Json tip = Json::array();
                    int n = c.netOf(p.id,0);
                    if (n>=0) for (const auto& peer : c.netPins(n)) {
                        const auto* host = doc_.part(peer.part);
                        if (host && host->id!=p.id && host->inView(BB) && !host->raisedSocket(BB,peer.pin) &&
                            dist(host->pinPos(peer.pin,BB),p.pinPos(0,BB))<=pv::kPinContactDistance)
                            tip.push(pinRefName(peer));
                    }
                    row.set("tipContacts",tip);
                }
                if (p.scopeChannels()) row.set("state",benchSession.state(doc_,p.id));
                if (frame && frame->meterText.count(p.id)) row.set("display",frame->meterText.at(p.id));
            }
            parts.push(row);
        }
        result.set("parts",parts);
        return result;
    }
    if (name == "read_scope" || name == "control_scope") {
        const PartInst& p = findPart(a["part"]);
        if (!p.scopeChannels()) failIssue("NOT_A_SCOPE","/arguments/part","Choose a TBS1052B or SDS824X HD oscilloscope.");
        if (name=="read_scope") {
            if ((a.has("offset") && (!isInt(a["offset"]) || a["offset"].num()<0)) ||
                (a.has("limit") && (!isInt(a["limit"]) || a["limit"].num()<0 || a["limit"].num()>4096)))
                failIssue("INVALID_ARGUMENTS","/arguments","Use offset >= 0 and limit between 0 and 4096.");
            auto op = a["analysis"].str();
            const auto source = a["source"].str();
            const bool upper = source=="CH3" || source=="CH4";
            const bool upperMath = !pv::mcp::secondPairMath(op).empty();
            if (upper && p.scopeChannels()<4)
                failIssue("INVALID_ARGUMENTS","/arguments/source","This scope has only CH1 and CH2.");
            if (upperMath && p.scopeChannels()<4)
                failIssue("INVALID_ARGUMENTS","/arguments/analysis","CH3 and CH4 require an SDS824X HD.");
            if (upperMath && a.has("source") && !upper)
                failIssue("INVALID_ARGUMENTS","/arguments/source","Omit source or select CH3 or CH4 for this operation.");
            if (a["payload"].str()=="analysis" && !a.has("analysis"))
                failIssue("INVALID_ARGUMENTS","/arguments/analysis","Choose an analysis for this payload.");
            validateAnalysis(a,op,p.scopeChannels());
            bool cursors = op=="Time" || op=="Amplitude" || op=="Measure";
            for (auto key : {"cursor1","cursor2"}) {
                if (!a.has(key)) continue;
                double v = a[key].num();
                if (!cursors || !a[key].isNumber() || !std::isfinite(v) ||
                    (op!="Amplitude" && (v<0 || v>1)))
                    failIssue("INVALID_ARGUMENTS","/arguments","Use cursors with Time/Measure (0..1) or Amplitude (volts).");
            }
            if (a.has("window") && op!="FFT")
                failIssue("INVALID_ARGUMENTS","/arguments/window","Window requires FFT.");
            return benchSession.read(doc_,p,a["offset"].i(),a["limit"].i(256),a);
        }
        auto action = a["action"].str();
        const double seconds = a["seconds"].num(std::min(2.,25*bench::timeDiv(p.effectiveProps())));
        if (benchSession.live() && (a.has("seconds") || action=="step"))
            failIssue("LIVE_CLOCK","/arguments","The GUI advances the clock. Omit seconds and poll read_scope.");
        if ((action=="stop" && a.has("seconds")) || !(seconds>0 && seconds<=2))
            failIssue("INVALID_ARGUMENTS","/arguments/seconds","Use a duration in (0, 2] seconds and omit it for stop.");
        std::string state = benchSession.state(doc_,p.id);
        if ((state=="idle" && action!="run" && action!="single") ||
            (state=="stop" && (action=="step" || action=="force")))
            failIssue("SCOPE_NOT_RUNNING","/arguments/action","Start acquisition with run or single.");
        if (a.has("noisePercent") && (benchSession.live() || (action!="run" && action!="single") ||
            !a["noisePercent"].isNumber() || !std::isfinite(a["noisePercent"].num()) || a["noisePercent"].num()<0 || a["noisePercent"].num()>5))
            failIssue("INVALID_ARGUMENTS","/arguments/noisePercent","Use 0 to 5 on standalone run or single. GUI sessions use Settings.");
        return benchSession.control(doc_,p.id,action,seconds,a["noisePercent"].num(0));
    }
    if (name == "save_design") {
        std::string p = a["path"].str(path_);
        if (p.empty()) fail("give a path ending in .pvt (or .dez for a 0.x-compatible file)");
        if (p.size() < 4 || (p.substr(p.size() - 4) != kFileExt && p.substr(p.size() - 4) != kLegacyFileExt))
            p += kFileExt;
        // Saving normalizes wire ends and assigns a UID. Do neither to the
        // current design until the output write succeeds.
        Document saved = doc_;
        saved.syncWireEnds();
        history::ensureUid(saved);
        std::string data = saved.serialize(true);
        if (!writeTextFile(p, data)) fail("cannot write " + p);
        // The artifact was written; publish the normalization as an explicit
        // document command so a no-op save does not checkpoint or bump revision.
        const std::string uid = saved.uid;
        std::vector<Wire> wires = std::move(saved.wires);
        pv::CommandReport report = commands_.apply(pv::CommandKind::SaveDesign, stamp(), [&](Document& d) {
            d.uid = uid;
            d.wires = wires;
        }, editHooks());
        if (!report.ok()) throwReport(report);
        path_ = p;
        // saves made by an assistant show up in the app's Version History too
        LocalVersion v = history::record(doc_, data, a["message"].str());
        Json r = Json::object();
        r.set("saved", p);
        if (v.n > 0) {
            r.set("version", v.n);
            r.set("changes", v.summary);
        }
        return r;
    }
    if (name == "get_design") {
        Json j = Json::object();
        j.set("title", doc_.title);
        if (!live_) {
            // Say which design this is: assistants otherwise report the server's
            // own empty design as "the document the user has open".
            j.set("standalone", true);
            j.set("note", "Private design. For GUI access, open the app and reconnect with --attach.");
        }
        if (!path_.empty()) j.set("path", path_);
        const bool summary = a["summary"].boolean();
        Json parts = Json::array();
        for (auto& p : doc_.parts) parts.push(partSummary(p, summary));
        j.set("parts", parts);
        if (summary) {
            Json counts = Json::object();
            counts.set("wires", (int)doc_.wires.size());
            counts.set("specs", (int)doc_.specs.size());
            j.set("summary", counts);
            return j;
        }
        Connectivity c = conn();
        if (!doc_.notesText.empty()) j.set("notes", doc_.notesText);
        if (!doc_.specs.empty()) j.set("specs", specsStoredJson());
        Json wires = Json::array();
        for (const auto& w : doc_.wires) wires.push(wireSummary(w));
        j.set("wires", wires);
        // The design and routing report includes stored logical connections
        // even when simulation is scoped to the breadboard.
        j.set("nets", netsJson(c, false));
        Json st = Json::object();
        for (int v = 0; v < NUM_VIEWS; v++) {
            RoutingStatus s;
            auto rats = c.ratsnest(doc_, v, &s);
            Json x = Json::object();
            x.set("nets", s.nets);
            x.set("routed", s.routedNets);
            x.set("connectionsToRoute", s.connectionsToRoute);
            Json un = Json::array();
            for (auto& rl : rats) {
                if (un.size() >= 20) break;
                un.push(pinRefName(rl.pa) + " – " + pinRefName(rl.pb));
            }
            if (un.size()) x.set("unrouted", un);
            st.set(viewKey(v), x);
        }
        j.set("routing", st);
        return j;
    }
    if (name == "add_part") {
        std::string type = a["type"].str();
        if (!isKnownType(type)) fail("unknown part type '" + type + "' (use list_parts)");
        const Props props = propsFromJson(a["properties"]);
        validateInstrument(type,{},props);
        PartDefPtr def = getPartDef(type, props);
        if (!def) fail("invalid properties for " + type);
        float x = coordinate(a["x"]), y = coordinate(a["y"]);
        Xform placements[NUM_VIEWS];
        // Validate the candidates before also committing the layout cursors.
        auto nextCursors = cursor_;
        for (int v = 0; v < NUM_VIEWS; v++) {
            Vec2 spot = def->inView(v) ? freeSpot(v, *def, nextCursors[v]) : Vec2{};
            placements[v].pos = {a.has("x") ? x : spot.x, a.has("y") ? y : spot.y};
            validatePlacement(*def, placements[v], v);
        }
        const bool named = a.has("label");
        const std::string label = a["label"].str();
        int newId = 0;
        pv::CommandReport report = commands_.apply(pv::CommandKind::AddPart, stamp(), [&](Document& d) {
            PartInst& p = d.addPart(type, props, {0, 0});
            newId = p.id;
            for (int v = 0; v < NUM_VIEWS; v++) p.place[v].pos = placements[v].pos;
            if (named) p.label = label;
        }, editHooks());
        if (!report.ok()) throwReport(report);
        if (report.applied()) cursor_ = nextCursors;
        const PartInst& p = *doc_.part(newId);
        Json j = partSummary(p);
        if (!p.def->isBreadboard) j.set("pins", pinList(*p.def));
        if (p.def->sim.empty() && !p.def->isBreadboard && !p.def->isBoard && p.type != "test_probe")
            j.set("note", "No simulation model: pinout only.");
        return j;
    }
    if (name == "set_part_properties") {
        PartInst& p = findPart(a["part"]);
        const int id = p.id;
        const std::string type = p.type;
        // Validate the enum-like view names outside the transaction so a bad view
        // rejects before any candidate is staged.
        std::vector<int> hiddenViews;
        if (a.has("hidden_in"))
            for (const auto& v : a["hidden_in"].items()) hiddenViews.push_back(viewFromName(v.str()));
        const Props newProps = propsFromJson(a["properties"]);
        if (instrumentType(type)) validateInstrument(type,p.effectiveProps(),newProps);
        if (wouldResizeConnectedBreadboard(doc_,p,newProps))
            fail("Cannot resize a breadboard in use. Disconnect its wires, components, net labels and ports first.");
        const bool propsChanged = !newProps.empty();
        const bool hideChanged = a.has("hidden_in");
        const bool relabel = a.has("label");
        const std::string label = a["label"].str();
        const bool relock = a.has("locked");
        const bool locked = a["locked"].boolean();
        const bool builtin = isBuiltinPartType(type);
        pv::CommandReport report = commands_.apply(pv::CommandKind::SetPartProperties, stamp(), [&](Document& d) {
            PartInst& part = *d.part(id);
            PartInst updated = part;
            if (hideChanged) {
                updated.hidden = 0;
                for (int v : hiddenViews) updated.hidden |= 1u << v;
            }
            if (propsChanged && updated.benchInstrument() && !bench::preparePropertyEdit(d,updated))
                throw std::runtime_error("Cannot edit this instrument's fixed definition.");
            for (const auto& kv : newProps) {
                if (kv.first == "code") updated.code = kv.second;  // the board's program (Arduino sketch)
                else updated.props[kv.first] = kv.second;
            }
            // An explicit property edit must resolve the new generator variant: a
            // bound exact snapshot would otherwise reject the changed geometry
            // properties when the candidate is frozen again.
            if (propsChanged && builtin && (updated.definition || updated.benchInstrument())) {
                updated.definition = {};
                updated.refresh();
            }
            if (!updated.def) throw std::runtime_error("invalid properties for " + updated.type);
            if (relabel) updated.label = label;
            if (relock) updated.locked = locked;
            for (int v = 0; v < NUM_VIEWS; v++) validatePlacement(*updated.def, updated.place[v], v);
            part = std::move(updated);
            d.syncWireEnds();
        }, editHooks());
        if (!report.ok()) throwReport(report);
        const auto& saved=*doc_.part(id);
        if (!a["summary"].boolean()) return partSummary(saved);
        Json brief=partSummary(saved,true), values=Json::object();
        for (const auto& kv:newProps) values.set(kv.first,kv.first=="code"?saved.code:saved.prop(kv.first));
        brief.set("properties",values);
        return brief;
    }
    if (name == "move_part") {
        PartInst& p = findPart(a["part"]);
        const int id = p.id;
        int v = viewFromName(a["view"].str());
        Xform x = p.place[v];
        if (a.has("x")) x.pos.x = coordinate(a["x"]);
        if (a.has("y")) x.pos.y = coordinate(a["y"]);
        if (a.has("rotation")) x.rot = quarterTurns(a["rotation"]);
        if (a.has("flip")) x.flip = a["flip"].boolean();
        if (!p.def) fail("part " + p.label + " has no definition");
        validatePlacement(*p.def, x, v);
        stage(pv::CommandKind::MovePart, [&](Document& d) {
            d.part(id)->place[v] = x;
            d.syncWireEnds();
        });
        return partSummary(*doc_.part(id));
    }
    if (name == "place_on_breadboard") {
        PartInst& p = findPart(a["part"]);
        PartInst& bb = findPart(a["breadboard"]);
        if (!bb.def || !bb.def->isBreadboard) failIssue("NOT_A_BREADBOARD", "", bb.label + " is not a breadboard");
        int pin = findPin(p, a["pin"]);
        int hole = findPin(bb, a["hole"]);  // use the resolved index for aliases too
        if (hole < 0 || static_cast<size_t>(hole) >= bb.def->pins.size()) fail("hole index out of range");
        const int partId = p.id, boardId = bb.id;
        const std::string partLabel = p.label;
        Xform x = p.place[BB];
        if (a.has("rotation")) x.rot = quarterTurns(a["rotation"]);
        Vec2 target = bb.pinPos(hole, BB), cur = x.apply(p.def->pins[pin].pos[BB]);
        x.pos = x.pos + (target - cur);
        validatePlacement(*p.def, x, BB);
        const size_t pinCount = p.def->pins.size();
        stage(pv::CommandKind::PlaceOnBreadboard, [&](Document& d) {
            d.part(partId)->place[BB] = x;
            d.syncWireEnds();
        });
        // report where every pin landed and what it now connects to, so shorts are visible
        const PartInst& placed = *doc_.part(partId);
        const PartInst& board = *doc_.part(boardId);
        Connectivity c = projectConn();
        Json landed = Json::object();
        Json warnings = Json::array();
        for (size_t i = 0; i < pinCount; i++) {
            Vec2 pp = placed.pinPos((int)i, BB);
            std::string where = "not in a hole";
            for (size_t h = 0; h < board.def->pins.size(); h++) {
                Vec2 hp = board.pinPos((int)h, BB);
                if (std::fabs(hp.x - pp.x) < 15 && std::fabs(hp.y - pp.y) < 15) { where = board.def->pins[h].id; break; }
            }
            Json x = Json::object();
            x.set("hole", where);
            Json others = Json::array();
            int net = c.netOf(placed.id, (int)i);
            for (auto& r : c.netPins(net)) {
                const PartInst* o = doc_.part(r.part);
                if (!o || o->def->isBreadboard || (r.part == placed.id && r.pin == (int)i)) continue;
                if (r.part == placed.id)
                    warnings.push(partLabel + "." + placed.def->pins[i].id + " is shorted to its own pin " +
                                  o->def->pins[(size_t)r.pin].id);
                if (others.size() < 12) others.push(pinRefName(r));
            }
            if (others.size()) x.set("connectedTo", others);
            landed.set(placed.def->pins[i].id, x);
            if (where.size() > 2 && (((where[0] == 't' || where[0] == 'b') && (where[1] == 'p' || where[1] == 'n')) ||
                (where[0] >= '1' && where[0] <= '4' && (where[1] == 'u' || where[1] == 'l')) ||
                (board.def->title == "SYB-500" && where[0] == 'P')))
                warnings.push(partLabel + "." + placed.def->pins[i].id + " is on a power rail (" + where + ")");
            if (where == "not in a hole") warnings.push(partLabel + "." + placed.def->pins[i].id + " is off the breadboard");
        }
        Json j = Json::object();
        j.set("part", partLabel);
        j.set("pins", landed);
        if (warnings.size()) j.set("warnings", warnings);
        return j;
    }
    if (name == "remove_part") {
        PartInst& p = findPart(a["part"]);
        const int id = p.id;
        std::string l = p.label;
        stage(pv::CommandKind::RemovePart, [&](Document& d) { d.removePart(id); });
        Json j = Json::object();
        j.set("removed", l);
        return j;
    }
    if (name == "get_wire" || name == "set_wire_style") {
        const int id = a["wire"].i();
        if (id<=0 || !doc_.wire(id)) failIssue("WIRE_NOT_FOUND","/arguments/wire","Unknown wire id.");
        if (name=="set_wire_style") {
            if (!supportsFreehand(doc_.wire(id)->view))
                failIssue("UNSUPPORTED_WIRE_STYLE","/arguments/wire","PCB traces cannot be converted.");
            stage(pv::CommandKind::SetWireStyle,[&](Document& d) {
                Connectivity before, after;
                before.build(d);
                applyPath(d,*d.wire(id),a["style"].str()=="freehand",a["points"]);
                d.touch();
                after.build(d);
                if (!before.samePartition(after))
                    failIssue("CONNECTIVITY_CHANGED","/arguments/wire","The new path would change electrical connectivity.");
            });
        }
        return wireSummary(*doc_.wire(id),true);
    }
    if (name == "connect") {
        if (a.has("points") && (a["views"].size()!=1 || a.has("wires")))
            failIssue("INVALID_ARGUMENTS","/arguments/points","Specify one connection in one explicit view for stroke samples.");
        std::vector<int> views;
        if (a["views"].isArray()) {
            for (auto& v : a["views"].items()) {
                const int view = viewFromName(v.str());
                if (std::find(views.begin(), views.end(), view) != views.end()) fail("duplicate view " + v.str());
                views.push_back(view);
            }
        } else {
            if (doc_.multiView) views.push_back(SCH);
            views.push_back(BB);
        }
        // Resolve every endpoint before staging. Keep only stable IDs across commit.
        struct Connection {
            PinRef from, to;
            std::vector<int> views;
        };
        std::vector<Connection> plan;
        const bool batch = a.has("wires");
        const size_t count = batch ? a["wires"].size() : 1;
        for (size_t i = 0; i < count; ++i) {
            auto endpoint = [&](size_t side) -> PinRef {
                if (!batch) {
                    const auto& part = findPart(a[side ? "to_part" : "from_part"]);
                    return {part.id, findPin(part, a[side ? "to_pin" : "from_pin"])};
                }
                const auto token = a["wires"][i][side].str();
                const auto dot = token.find('.');
                try {
                    if (dot == 0 || dot == std::string::npos || dot + 1 == token.size())
                        failIssue("INVALID_ENDPOINT", "", "use part.pin, e.g. R1.pin1");
                    const auto& part = findPart(token.substr(0, dot));
                    return {part.id, findPin(part, token.substr(dot + 1))};
                } catch (ToolError& error) {
                    error.pointer = "/wires/" + std::to_string(i) + "/" + std::to_string(side);
                    error.msg = "wires[" + std::to_string(i) + "][" + std::to_string(side) + "]: " + error.msg;
                    throw;
                }
            };
            Connection wire{endpoint(0), endpoint(1), {}};
            const auto* from = doc_.part(wire.from.part);
            const auto* to = doc_.part(wire.to.part);
            for (int v : views)
                if (from->inView(v) && to->inView(v)) wire.views.push_back(v);
            if (wire.views.empty())
                failIssue("DOMAIN_REJECTED", batch ? "/wires/" + std::to_string(i) : "/views",
                          "no requested view supports both parts");
            plan.push_back(std::move(wire));
        }
        const uint32_t color = parseColor(a["color"].str("#418ce1"));
        stage(pv::CommandKind::Connect, [&](Document& d) {
            for (const auto& w : plan)
                for (int v : w.views) addWire(d, v, *d.part(w.from.part), w.from.pin, *d.part(w.to.part), w.to.pin, color, a);
            d.touch();
        });
        // A later pair may merge two earlier nets. Report the final names for all pairs.
        std::optional<Connectivity> physical, logical;
        Json result = Json::object(), pairs = Json::array();
        for (const auto& w : plan) {
            const bool usePhysical = !doc_.multiView && std::find(w.views.begin(), w.views.end(), BB) != w.views.end();
            auto& c = usePhysical ? physical : logical;
            if (!c) c = usePhysical ? projectConn() : conn();
            const auto pair = pinRefName(w.from) + " ↔ " + pinRefName(w.to);
            const auto net = c->netName(c->netOf(w.from.part, w.from.pin));
            if (batch) pairs.push(pair + "  (" + net + ")");
            else {
                result.set("connected", pair);
                result.set("net", net);
            }
        }
        if (batch) result.set("connected", std::move(pairs));
        return result;
    }
    if (name == "tidy_wires") {
        const int view = viewFromName(a["view"].str(), BB);
        const bool includeManual = a["include_manual"].boolean();
        int total = 0, tidied = 0;
        std::set<int> eligible;
        for (const Wire& w : doc_.wires) {
            if (w.view != view) continue;
            ++total;
            if (w.freehand || !w.ends[0].attached() || !w.ends[1].attached()) continue;
            if (!includeManual && !w.tidy && !w.autorouted && w.pts.size() > 2) continue;
            eligible.insert(w.id);
        }
        stage(pv::CommandKind::TidyWires, [&](Document& d) {
            if (eligible.empty()) return;
            Connectivity before, after;
            before.build(d);
            tidied = tidyWires(d, view, &eligible);
            after.build(d);
            // samePartition compares both global roots and each physical view,
            // including breadboard-only contacts even in a multi-view design.
            if (!before.samePartition(after))
                failIssue("CONNECTIVITY_CHANGED", "/view", "tidying would change a connection in this design");
            d.touch();
        });
        Json result = Json::object();
        result.set("tidied", tidied);
        result.set("wires_in_view", total);
        if (tidied < total)
            result.set("note", std::to_string(total - (int)eligible.size()) + " skipped (manual bends or unattached), " +
                       std::to_string((int)eligible.size() - tidied) + " without a route");
        return result;
    }
    if (name == "remove_wire") {
        int id = a["wire"].i();  // validated as an int
        if (id <= 0 || !doc_.wire(id)) fail("no wire " + a["wire"].dump());
        stage(pv::CommandKind::RemoveWire, [&](Document& d) { d.removeWire(id); });
        Json j = Json::object();
        j.set("removed", id);
        return j;
    }
    if (name == "simulate") {
        Connectivity c = projectConn();
        std::set<int> pressed;
        for (auto& b : a["pressed"].items()) pressed.insert(findPart(b).id);
        double secs = std::clamp(a["seconds"].num(0.5), 0.001, 30.0);
        Simulator sim;
        SimResult r;
        std::map<int, std::string> serial;
        for (double t = 0; t < secs - 1e-9; t += 0.05) {
            r = sim.step(doc_, c, pressed, std::min(0.05, secs - t));
            for (auto& kv : r.serial) serial[kv.first] += kv.second;
        }
        auto label = [&](int id) { const PartInst* p = doc_.part(id); return p ? p->label : std::to_string(id); };
        Json j = Json::object();
        j.set("status", r.message);
        j.set("simulatedSeconds", r.time);
        Json leds = Json::object();
        for (auto& kv : r.brightness) leds.set(label(kv.first), std::round(kv.second * 100) / 100);
        j.set("ledBrightness", leds);
        if (!r.segments.empty()) {
            Json seg = Json::object();
            for (auto& kv : r.segments) {
                std::string lit;
                const char* names = "abcdefgp";
                for (size_t i = 0; i < kv.second.size() && i < 8; i++) if (kv.second[i] > 0.3f) lit += names[i];
                seg.set(label(kv.first), lit.empty() ? "dark" : "lit segments: " + lit);
            }
            j.set("displays", seg);
        }
        if (!r.oled.empty()) {  // what the sketch drew on OLEDs: text plus a pixel count
            Json od = j.has("displays") ? j["displays"] : Json::object();
            for (auto& kv : r.oled) {
                std::string txt;
                for (auto& t : kv.second.text) txt += (txt.empty() ? "" : " | ") + t.text;
                size_t lit = 0;
                for (auto px : kv.second.px) lit += px;
                od.set(label(kv.first), "OLED " + std::to_string(kv.second.w) + "x" + std::to_string(kv.second.h) + ", text: \"" + txt + "\", " +
                                            std::to_string(lit) + " graphics pixels lit (text not counted)" + (kv.second.version ? "" : " (display() never called)"));
            }
            j.set("displays", od);
        }
        Json meters = Json::object();
        for (auto& kv : r.meterText) meters.set(label(kv.first), kv.second);
        if (meters.size()) j.set("meters", meters);
        if (!r.scope.empty()) {
            Json scopes = Json::object();
            for (const auto& trace : r.scope) {
                const auto* scope = doc_.part(trace.first);
                if (!scope) continue;
                Json channels = Json::object();
                for (int k=0;k<scope->scopeChannels();++k) {
                    const auto& values = trace.second[k];
                    if (values.empty()) continue;
                    auto range = std::minmax_element(values.begin(), values.end());
                    Json reading = Json::object();
                    reading.set("minV", *range.first);
                    reading.set("maxV", *range.second);
                    reading.set("samples", (int)values.size());
                    channels.set("CH"+std::to_string(k+1), reading);
                }
                scopes.set(label(trace.first), channels);
            }
            j.set("scopes", scopes);
        }
        if (!r.notes.empty()) {
            Json notes = Json::array();
            for (auto& note : r.notes) notes.push(note);
            j.set("notes", notes);
        }
        Json act = Json::object();
        for (auto& kv : r.activity) act.set(label(kv.first), std::round(kv.second * 100) / 100);
        if (act.size()) j.set("activity", act);
        Json dmg = Json::array();
        for (int id : r.damaged) dmg.push(label(id));
        if (dmg.size()) j.set("damaged", dmg);
        std::map<int, std::string> serialAll;
        (void)serialAll;
        Json warn = Json::array();
        for (auto& w : r.warnings) warn.push(w);
        if (warn.size()) j.set("warnings", warn);
        Json volts = Json::object();
        for (int n = 0; n < (int)r.netVoltage.size() && n < c.numNets(); n++) {
            int real = 0;
            for (auto& pr : c.netPins(n)) { const PartInst* p = doc_.part(pr.part); if (p && !p->def->isBreadboard) real++; }
            if (real < 2) continue;
            volts.set(c.netName(n), std::round(r.netVoltage[(size_t)n] * 1000) / 1000);
        }
        addVoltageAliases(c, volts);
        j.set("netVoltages", volts);
        if (!serial.empty()) {
            Json so = Json::object();
            for (auto& kv : serial) so.set(label(kv.first), kv.second.size() > 4000 ? kv.second.substr(kv.second.size() - 4000) : kv.second);
            j.set("serialOutput", so);
        }
        if (!r.code.empty()) {
            Json cs = Json::object();
            for (auto& kv : r.code) {
                Json x = Json::object();
                x.set("running", kv.second.running);
                if (kv.second.errorLine) { x.set("errorLine", kv.second.errorLine); x.set("error", kv.second.error); }
                cs.set(label(kv.first), x);
            }
            j.set("programs", cs);
        }
        return j;
    }
    if (name == "measure") {
        // Over time, not one snapshot: this is what tells an agent whether an LED
        // blinks and how fast (ported from upstream's probes, see probe.h).
        Connectivity c = projectConn();
        std::vector<std::string> refs;
        for (auto& s : a["signals"].items()) {
            std::string err;
            if (!probeResolve(doc_, c, s.str(), &err)) fail(err);
            refs.push_back(s.str());
        }
        if (refs.empty()) fail("give signals to watch, e.g. [\"LED1\", \"U1.OUT\"]");
        std::set<int> pressed;
        for (auto& b : a["pressed"].items()) pressed.insert(findPart(b).id);
        double secs = a["seconds"].num(2), settle = a["settle"].num(0.5);
        ProbeRun run = probe(doc_, c, refs, secs, settle, pressed);
        Json j = Json::object();
        j.set("watched_seconds", std::clamp(secs, 0.05, 30.0));
        Json sig = Json::object();
        if (run.solveFailed) fail("simulation failed");
        for (auto& t : run.traces) {
            if (!t.error.empty()) fail(t.error);
            sig.set(t.ref, traceJson(t));
        }
        j.set("signals", sig);
        if (!run.damaged.empty()) {
            Json d = Json::array();
            for (auto& x : run.damaged) d.push(x);
            j.set("damaged", d);
        }
        if (!run.warnings.empty()) {
            Json w = Json::array();
            for (auto& x : run.warnings) w.push(x);
            j.set("warnings", w);
        }
        return j;
    }
    if (name == "look") {
        int v = viewFromName(a["view"].str(), BB);
        if (!render)
            fail("look needs the open app: it works when this server is attached to a ProtoVirtuo window (the AI tab "
                 "or --mcp while the app is running). Here, use export {format: \"svg\", view} for the drawing.");
        std::string png, err;
        if (!render(v, png, err)) fail(err.empty() ? "couldn't draw the view" : err);
        imageB64 = github::base64Encode(png);
        Json j = Json::object();
        j.set("view", v == BB ? "breadboard" : v == SCH ? "schematic" : "pcb");
        j.set("image", "attached (PNG)");
        j.set("bytes", (int)png.size());
        return j;
    }
    if (name == "add_spec") {
        // Living specs (upstream 6dd6f19 / e768690): a requirement saved in the design,
        // checked against the simulator now and re-checked whenever the circuit changes.
        Spec sp;
        sp.check = lower(a["check"].str("frequency"));
        static const std::set<std::string> checks = {"frequency", "duty", "mean", "range", "swing", "no_damage"};
        if (!checks.count(sp.check)) fail("unknown check '" + sp.check + "' (frequency, duty, mean, range, swing, no_damage)");
        sp.signal = sp.check == "no_damage" ? "circuit" : a["signal"].str();
        if (sp.signal.empty()) fail("give the signal to check, e.g. \"LED1\" or \"U1.OUT\"");
        if (sp.check != "no_damage") {
            std::string err;
            Connectivity c = projectConn();
            if (!probeResolve(doc_, c, sp.signal, &err)) fail(err);
        }
        sp.lo = a["min"].num(0);
        sp.hi = a["max"].num(0);
        if (sp.check == "range" && sp.hi <= sp.lo) fail("range needs min and max");
        sp.note = a["note"].str();
        sp.author = "ai";
        stage(pv::CommandKind::AddSpec, [sp](Document& d) { d.specs.push_back(sp); });
        Json j = Json::object();
        j.set("added", specDescribe(sp));
        j.set("specs", specsStoredJson());
        return j;
    }
    if (name == "remove_spec") {
        const int index = isInt(a["index"]) ? (int)a["index"].i() : -1;
        if (index < 0 || index >= (int)doc_.specs.size())
            fail("no spec at index " + std::to_string(index) + " (the design has " + std::to_string(doc_.specs.size()) + ")");
        stage(pv::CommandKind::RemoveSpec, [index](Document& d) { d.specs.erase(d.specs.begin() + index); });
        Json j = Json::object();
        j.set("removed", index);
        j.set("specs", specsStoredJson());
        return j;
    }
    if (name == "check_specs") {
        if (doc_.specs.empty()) {
            Json j = Json::object();
            j.set("summary", "0/0 specs pass");
            j.set("specs", Json::array());
            j.set("note", "The design has no specs yet: add one with add_spec.");
            return j;
        }
        return specsCheckedJson(a["tolerances"].boolean());
    }
    if (name == "autoroute") {
        bool hasBoard = false;
        for (auto& p : doc_.parts) if (p.def->isBoard) hasBoard = true;
        if (!hasBoard) fail("add a PCB board first: add_part type pcb_board with properties width/height in mm, then move it under the parts in the pcb view");
        RouteResult rr;
        stage(pv::CommandKind::Autoroute, [&](Document& d) {
            Connectivity candidate;
            candidate.build(d);
            rr = autoroute(d, candidate, true);
        });
        Json j = Json::object();
        j.set("routed", rr.routed);
        j.set("failed", rr.failed);
        j.set("message", rr.message);
        return j;
    }
    if (name == "run_drc") {
        Connectivity c = conn();
        Json issues = Json::array();
        for (auto& is : runDrc(doc_, c)) issues.push(is.message);
        Json j = Json::object();
        j.set("issues", issues);
        j.set("ok", issues.size() == 0);
        return j;
    }
    if (name == "export") {
        std::string fmt = lower(a["format"].str()), p = a["path"].str();
        Connectivity c = fmt == "spice" ? projectConn() : conn();
        std::string out;
        if (fmt == "gerber") {
            if (p.empty()) fail("gerber export needs a path (a .zip file)");
            std::string msg;
            if (!exportGerberZip(doc_, c, p, &msg)) fail(msg.empty() ? "gerber export failed" : msg);
            Json j = Json::object();
            j.set("saved", p);
            if (!msg.empty()) j.set("message", msg);
            return j;
        }
        if (fmt == "svg") out = exportSvg(doc_, c, viewFromName(a["view"].str(), PCB));
        else if (fmt == "bom") out = exportBomCsv(doc_);
        else if (fmt == "netlist") out = exportNetlistXml(doc_, c);
        else if (fmt == "spice") out = exportSpice(doc_, c);
        else fail("unknown format '" + fmt + "' (gerber, svg, bom, netlist, spice)");
        Json j = Json::object();
        if (!p.empty()) {
            if (!writeTextFile(p, out)) fail("cannot write " + p);
            j.set("saved", p);
        } else {
            j.set("content", out);
        }
        return j;
    }
    fail("unknown tool '" + name + "'");
}

Json Server::handle(const Json& msg, bool& reply) {
    Json res = Json::object();
    res.set("jsonrpc", "2.0");
    reply = msg.has("id");
    if (reply) res.set("id", msg["id"]);

    // ---- JSON-RPC envelope: malformed requests are protocol errors (-32600) ----
    auto invalid = [&](const std::string& message) {
        reply = true;
        if (!msg.has("id")) res.set("id", nullptr);
        Json e = Json::object();
        e.set("code", -32600);
        e.set("message", message);
        res.set("error", e);
        return res;
    };
    if (!msg.isObject()) return invalid("invalid request: expected a JSON-RPC object");
    if (msg.has("jsonrpc") && msg["jsonrpc"].str() != "2.0")
        return invalid("invalid request: jsonrpc must be \"2.0\"");
    if (!msg["method"].isString() || msg["method"].str().empty())
        return invalid("invalid request: method must be a nonempty string");
    if (msg.has("id") && !msg["id"].isString() && !msg["id"].isNumber() && !msg["id"].isNull())
        return invalid("invalid request: id must be a string, a number or null");
    if (msg.has("params") && !msg["params"].isObject() && !msg["params"].isArray())
        return invalid("invalid request: params must be an object or an array");

    const std::string method = msg["method"].str();
    try {
        if (method == "initialize") {
            const Json& p = msg["params"];
            if (!p.isNull() && !p.isObject())
                rpcFail(-32602, "initialize params must be an object", issueData("", "", "params"));
            if (p.has("protocolVersion") && !p["protocolVersion"].isString())
                rpcFail(-32602, "initialize protocolVersion must be a string", issueData("", "", "protocolVersion"));
            Json r = Json::object();
            // Only the revision this server implements is advertised. A client that
            // asks for an older or newer revision is answered with ours; its version
            // is never echoed back as if it were supported.
            r.set("protocolVersion", kProtocolVersion);
            Json caps = Json::object();
            Json fixedList = Json::object();
            fixedList.set("listChanged", false);
            caps.set("tools", fixedList);
            caps.set("prompts", fixedList);
            r.set("capabilities", caps);
            Json info = Json::object();
            // Client-visible server identity: ProtoVirtuo from 1.0 on. Tool names,
            // the protocol revision and the frozen 23 legacy tools are unchanged
            // (docs/BRAND_RENAME.md), so existing clients keep working; only the
            // name they key logs and caches by changes.
            info.set("name", "ProtoVirtuo");
            info.set("version", kAppVersion);
            r.set("serverInfo", info);
            bool live = connected && connected();
            r.set("instructions",
                  std::string(live ? "Connected to the user’s window. Changes appear live on their screen. "
                                   : forward ? "Private design until a GUI attaches before the first edit. "
                                             : "Standalone design. ") +
                  pv::mcp::workflow + " Templates: prompts/list.");
            res.set("result", r);
            return res;
        }
        if (method == "ping") { res.set("result", Json::object()); return res; }
        if (method == "prompts/list") {
            const auto& p = msg["params"];
            if ((!p.isNull() && !p.isObject()) || (p.has("cursor") && p["cursor"].str("invalid") != ""))
                rpcFail(-32602, "prompts/list has no continuation cursor");
            res.set("result", pv::mcp::promptList());
            return res;
        }
        if (method == "prompts/get") {
            const auto& p = msg["params"];
            const auto& args = p["arguments"];
            if (!p["name"].isString() || (p.has("arguments") &&
                (!args.isObject() || (args.size() && (args.size() != 1 || !args["task"].isString())))))
                rpcFail(-32602, "expected a prompt name and optional string argument task");
            Json prompt = pv::mcp::getPrompt(p["name"].str(), args["task"].str());
            if (prompt.isNull()) rpcFail(-32602, "unknown ProtoVirtuo prompt");
            res.set("result", std::move(prompt));
            return res;
        }
        if (method == "tools/list") {
            const Json& p = msg["params"];
            if (!p.isNull() && !p.isObject())
                rpcFail(-32602, "tools/list params must be an object", issueData("", "", "params"));
            if (p.has("cursor") && !p["cursor"].isString())
                rpcFail(-32602, "tools/list cursor must be a string", issueData("", "", "cursor"));
            Json r = Json::object();
            r.set("tools", tools());
            res.set("result", r);
            return res;
        }
        if (method == "tools/call") {
            imageB64.clear();  // Validation can reject before call() or forwarding.
            const Json& p = msg["params"];
            Json content = Json::array();
            Json item = Json::object();
            item.set("type", "text");
            Json r = Json::object();
            try {
                if (!p.isObject()) {
                    if (strictProtocolErrors())
                        rpcFail(-32602, "tools/call params must be an object", issueData("", "", "params"));
                    failIssue("INVALID_PARAMS", "", "tools/call params must be an object");
                }
                if (!p["name"].isString() || p["name"].str().empty()) {
                    if (strictProtocolErrors())
                        rpcFail(-32602, "tool name must be a nonempty string", issueData("", "", "name"));
                    failIssue("INVALID_PARAMS", "", "tool name must be a nonempty string");
                }
                const std::string& name = p["name"].str();
                const Json args = p.has("arguments") ? p["arguments"] : Json::object();
                // Transport metadata, not tool arguments: the explicit target the
                // caller bound and its idempotency key. Neither is part of the
                // frozen tool schemas.
                pendingTarget_.reset();
                pendingOperationId_.clear();
                if (p.has("target") && !p["target"].isNull()) {
                    pv::DocumentTarget target;
                    std::string targetError;
                    if (!pv::documentTargetFromJson(p["target"], target, &targetError))
                        failIssue("INVALID_TARGET", "/target",
                                  "target must be {instance_id,document_uid,epoch,revision}");
                    pendingTarget_ = target;
                }
                if (p.has("operation_id") && !p["operation_id"].isNull()) {
                    if (!p["operation_id"].isString() || p["operation_id"].str().empty())
                        failIssue("INVALID_OPERATION_ID", "/operation_id", "operation_id must be a nonempty string");
                    pendingOperationId_ = p["operation_id"].str();
                }
                std::string out;
                bool isErr = false, answered = false;
                Json structured;
                if (forward) {
                    validateToolCall(name, args);
                    std::string image;
                    Forward f = forward(name, args, out, isErr, image, structured);
                    imageB64 = image;
                    answered = f != Forward::kNoApp;
                    if (f == Forward::kFailed) {
                        out = "Error: couldn't reach the ProtoVirtuo app (is it still open?)";
                        isErr = true;
                    } else if (!isErr) {
                        // The app answers with the same text JSON; keep the structure.
                        std::string parseError;
                        Json parsed = Json::parse(out, &parseError);
                        if (parseError.empty() && parsed.isObject()) structured = parsed;
                    }
                }
                if (!answered) {  // this server's own design
                    Json value = call(name, args);
                    out = text(value);
                    structured = value;
                    if (onLocalSuccess) onLocalSuccess(name, args);
                    isErr = false;
                }
                item.set("text", out);
                r.set("isError", isErr);
                // The legacy text shape is unchanged; the same value is also exposed
                // as structuredContent so clients can skip parsing it again.
                if (isErr && !structured.isObject()) {
                    structured = errorContent(ToolError(out, "BRIDGE_ERROR"));
                }
                if (structured.isObject()) r.set("structuredContent", std::move(structured));
            } catch (const ToolError& e) {
                // A domain failure: a successful envelope with isError and issues.
                item.set("text", "Error: " + e.msg);
                r.set("isError", true);
                r.set("structuredContent", errorContent(e));
            }
            content.push(item);
            hints_.append(content, p["name"].str(), r, connected && connected());
            if (!imageB64.empty()) {  // `look`: the picture travels beside the text
                Json pic = Json::object();
                pic.set("type", "image");
                pic.set("data", imageB64);
                pic.set("mimeType", "image/png");
                content.push(pic);
            }
            r.set("content", content);
            res.set("result", r);
            return res;
        }
        // ---- operation ledger: query, cancel and receipt-targeted undo ----
        if (method == "operations/query" || method == "operations/cancel" || method == "operations/undo") {
            const Json& p = msg["params"];
            if (!p.isObject()) rpcFail(-32602, "operation methods take an object params", issueData("", "", "params"));
            pv::OperationKey key;
            std::string locatorError;
            if (!pv::registry_detail::keyFromJson(p["locator"], key, &locatorError))
                rpcFail(-32602, "invalid operation locator", issueData("", "/locator", "locator"));
            Json ledgerResult = Json::object();
            bool ledgerError = false;
            if (remoteOperations && remoteOperations(method, p, ledgerResult, ledgerError)) {
                res.set("result", ledgerResult);
                return res;
            }
            if (method == "operations/query") {
                const auto record = operations_.query(key);
                ledgerResult.set("receipt", record ? pv::receiptJson(*record) : Json());
            } else if (method == "operations/cancel") {
                const auto cancelled = operations_.cancel(key, 200);
                if (!cancelled) {
                    const auto record = operations_.query(key);
                    ledgerResult.set("cancelled", false);
                    ledgerResult.set("receipt", record ? pv::receiptJson(*record) : Json());
                } else {
                    ledgerResult.set("cancelled", cancelled->status == pv::OperationLedger::CancelResult::Status::Cancelled);
                    ledgerResult.set("receipt", pv::receiptJson(cancelled->record));
                }
            } else {
                // A standalone server has no GUI undo stack: refuse instead of
                // pretending to undo.
                ledgerResult.set("undone", false);
                ledgerResult.set("code", "UNSUPPORTED");
                ledgerResult.set("message", "a standalone MCP server has no GUI undo stack; attach to the app");
            }
            res.set("result", ledgerResult);
            return res;
        }
        if (!reply) return res;  // valid notification (initialized, cancelled, …)
        rpcFail(-32601, "method not found: " + method);
    } catch (const RpcError& e) {
        Json err = Json::object();
        err.set("code", e.code);
        err.set("message", e.message);
        if (e.data.isObject() && e.data.size()) err.set("data", e.data);
        res.set("error", err);
        return res;
    }
}

}  // namespace

struct McpSession::Impl {
    std::unique_ptr<Server> server;
    explicit Impl(Document* live) : server(live ? std::make_unique<Server>(*live) : std::make_unique<Server>()) {}
};
McpSession::McpSession(Document* live) {
    impl_ = std::make_unique<Impl>(live);
}
McpSession::~McpSession() = default;
void McpSession::bindVep(pv::vep::Session& session) {
    impl_->server->vep = &session;
}
void McpSession::bindBench(Simulator& solver, const SimResult& frame, const bool& on,
                           const int& revision, std::function<void()> start) {
    impl_->server->benchSession.bind(solver,frame,on,revision,std::move(start));
}
const std::string& McpSession::lastImageB64() const { return impl_->server->imageB64; }
std::string McpSession::callTool(const std::string& name, const Json& args, bool& isError, Json* errorDetails) {
    if (errorDetails) *errorDetails = Json();
    Server& s = *impl_->server;
    s.beforeEdit = beforeEdit;
    s.afterEdit = afterEdit;
    s.onReplaced = onReplaced;
    s.onCommand = onCommand;
    s.render = render;
    try {
        Json out = s.call(name, args);
        isError = false;
        return out.dump();
    } catch (const ToolError& e) {
        isError = true;
        if (errorDetails) *errorDetails = errorContent(e);
        return "Error: " + e.msg;
    } catch (const RpcError& e) {
        // In-process callers have no JSON-RPC channel: report the protocol failure
        // as the same isError text instead of throwing across the app thread.
        isError = true;
        return "Error: " + e.message;
    }
}

int runMcpServer(int connectPort, const std::string& token, McpAttach attach) {
    // A standalone MCP server can open the durable library before the GUI ever
    // starts; migrate the pre-1.0 root first so that first open does not create
    // a non-empty ProtoVirtuo root that suppresses the copy.
    if (attach != McpAttach::kRequire) (void)appdata::migrateOnStartup();
    // Protocol messages go to the real stdout; anything else printed by the
    // library code (diagnostics) is redirected to stderr so it can't corrupt
    // the JSON-RPC stream.
    fflush(stdout);
    int protoFd = DE_DUP(DE_FILENO(stdout));
    DE_DUP2(DE_FILENO(stderr), DE_FILENO(stdout));
    FILE* proto = DE_FDOPEN(protoFd, "w");
    if (!proto) return 1;

    Server server;
    loadUserPartModels();  // the user's .dezpart models are usable from the first call
#ifdef DE_HAVE_NET
    // Proxy mode: tool calls go to the running app over 127.0.0.1. The app tells
    // us where its bridge is (--connect, the AI tab) or publishes a record we can
    // find (live.h), so a client started by hand edits the design on screen.
    net::Sock appSock = net::kInvalid;
    std::string appBuf, appToken = token;
    bool attached = false;      // attached to an app right now
    bool everAttached = false;  // attached once: never fall back to a private copy afterwards
    bool privateDesign = attach == McpAttach::kStandalone;
    // Target binding of the attached app (T14C). A document command is never sent
    // without an explicit target once the app advertises the binding protocol; a
    // reconnect that finds a different instance fails closed instead of silently
    // editing another document.
    std::optional<pv::DocumentTarget> boundTarget;
    bool appBinding = false;

    auto adoptTarget = [&](const LiveTarget& target) {
        if (target.binding) appBinding = true;
        if (!target.valid()) return;
        boundTarget = pv::DocumentTarget{target.instanceId, target.documentUid, target.epoch,
                                        static_cast<pv::Revision>(target.revision)};
    };
    auto attachTo = [&](const LiveInstance& in, const LiveTarget& target) {
        net::Sock s = net::connectLocal(in.port);
        if (s == net::kInvalid) return false;
        net::setTimeout(s, 900000);  // a simulation can keep the app busy for a while
        appSock = s;
        appToken = in.token;
        attached = everAttached = true;
        adoptTarget(target);
        fprintf(stderr, "ProtoVirtuo: attached to the open app (pid %d)\n", in.pid);
        return true;
    };
    auto findApp = [&]() {
        for (const LiveInstance& in : live::instances()) {
            LiveTarget target;
            if (live::hello(in, &target) && attachTo(in, target)) return true;
        }
        return false;
    };
    auto ask = [&](const Json& req, Json& out) {
        std::string line;
        if (!net::sendAll(appSock, req.dump(-1) + "\n") || !net::readLine(appSock, appBuf, line)) {
            net::closeSock(appSock);
            appSock = net::kInvalid;
            attached = false;
            return false;
        }
        out = Json::parse(line);
        return true;
    };
    // Reattach after a lost connection. A bound target must still be the same
    // instance: a different app (or a reopened document) is never adopted silently.
    auto reattach = [&]() -> bool {
        if (appSock != net::kInvalid) return true;
        const std::optional<pv::DocumentTarget> previous = boundTarget;
        if (attach == McpAttach::kStandalone) return false;
        bool found = false;
        if (connectPort > 0) {
            net::Sock s = net::connectLocal(connectPort);
            if (s != net::kInvalid) {
                net::setTimeout(s, 900000);
                appSock = s;
                attached = everAttached = true;
                found = true;
            }
        } else {
            found = findApp();
        }
        if (!found) return false;
        if (previous && boundTarget && previous->instanceId != boundTarget->instanceId) {
            boundTarget = previous;  // report the lost target, never edit another instance
            return false;
        }
        return true;
    };

    auto forwardToApp = [&](const std::string& name, const Json& args, std::string& text, bool& isError,
                            std::string& image, Json& errorDetails) -> Server::Forward {
        if (privateDesign) return Server::Forward::kNoApp;
        if (!reattach()) {
            if (everAttached || attach == McpAttach::kRequire || connectPort > 0) return Server::Forward::kFailed;
            return Server::Forward::kNoApp;
        }
        if (appBinding && !boundTarget) {
            text = "Error: STALE_DOCUMENT (the attached app does not name a document target)";
            errorDetails = errorContent(ToolError(text, "STALE_DOCUMENT"));
            isError = true;
            return Server::Forward::kSent;
        }
        const std::string operationId =
            server.pendingOperationId().empty() ? pv::newOperationId() : server.pendingOperationId();
        for (int attempt = 0; attempt < 2; ++attempt) {
            Json req = Json::object();
            req.set("token", appToken);
            req.set("method", "tools/call");
            req.set("name", name);
            req.set("arguments", args);
            req.set("operation_id", operationId);
            // An explicit client target is authoritative (that is what makes a
            // stale binding fail closed); otherwise bind the app's latest target.
            if (server.pendingTarget()) req.set("target", pv::documentTargetJson(*server.pendingTarget()));
            else if (boundTarget) req.set("target", pv::documentTargetJson(*boundTarget));
            Json response;
            if (ask(req, response)) {
                text = response["text"].str();
                isError = response["isError"].boolean();
                if (isError) {
                    if (response["structuredContent"]["issues"].isArray())
                        errorDetails = response["structuredContent"];
                    else
                        errorDetails = errorContent(ToolError(text, response["code"].str("BRIDGE_ERROR")));
                }
                image = response["image"].isString() ? response["image"].str() : std::string();
                if (response.has("target")) {
                    pv::DocumentTarget next;
                    std::string targetError;
                    if (pv::documentTargetFromJson(response["target"], next, &targetError)) {
                        if (!boundTarget || boundTarget->instanceId == next.instanceId) boundTarget = next;
                    }
                }
                return Server::Forward::kSent;
            }
            // The response was lost. Retry the SAME operation id after reattaching:
            // the app replays its recorded receipt instead of applying twice.
            if (!reattach()) break;
        }
        text = "Error: couldn't reach the ProtoVirtuo app (is it still open?)";
        isError = true;
        return Server::Forward::kFailed;
    };

    if (connectPort > 0) {
        // the AI tab: it names its bridge and hands over the token
        attached = everAttached = true;
        server.forward = forwardToApp;
    } else if (attach != McpAttach::kStandalone) {
        if (attach == McpAttach::kRequire && !findApp()) {
            fprintf(stderr, "ProtoVirtuo: no running app to attach to\n");
            return 1;
        }
        server.forward = forwardToApp;
        server.onLocalSuccess = [&](const std::string& name, const Json& args) {
            // Pin the session only after a successful call of a potentially changing tool.
            if (!isReadOnlyTool(name) && !(name == "load_example" && !args.has("name"))) privateDesign = true;
        };
        if (attach == McpAttach::kAuto) {
            findApp();  // attach now when the app is there
            if (!attached) fprintf(stderr, "ProtoVirtuo: no running app found, using this server's own design\n");
        }
    }
    // Ledger methods are served by the app when attached (it owns the receipts).
    server.remoteOperations = [&](const std::string& method, const Json& params, Json& result, bool& isError) {
        if (privateDesign || appSock == net::kInvalid) return false;
        Json req = Json::object();
        req.set("token", appToken);
        req.set("method", method);
        req.set("locator", params["locator"]);
        Json response;
        if (!ask(req, response)) {
            net::closeSock(appSock);
            appSock = net::kInvalid;
            attached = false;
            return false;
        }
        isError = response["isError"].boolean();
        result = Json::object();
        for (const char* key : {"receipt", "cancelled", "undone", "code", "message"})
            if (response.has(key)) result.set(key, response[key]);
        return true;
    };
    server.connected = [&]() { return attached; };
#else
    (void)connectPort; (void)token; (void)attach;
#endif
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find_first_not_of(" \t") == std::string::npos) continue;
        std::string err;
        Json msg = Json::parse(line, &err);
        Json out;
        bool reply = true;
        if (!err.empty()) {
            // Malformed JSON is a parse error; valid JSON that is not a request is
            // an invalid envelope and is classified by Server::handle.
            out = Json::object();
            out.set("jsonrpc", "2.0");
            out.set("id", nullptr);
            Json e = Json::object();
            e.set("code", -32700);
            e.set("message", "parse error: " + err);
            out.set("error", e);
        } else {
            out = server.handle(msg, reply);
        }
        if (!reply) continue;
        std::string s = out.dump(-1);
        fwrite(s.data(), 1, s.size(), proto);
        fputc('\n', proto);
        fflush(proto);
    }
    return 0;
}
