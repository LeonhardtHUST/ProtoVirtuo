// ProtoVirtuo — the live-design rendezvous.
//
// An AI client starts `ProtoVirtuo --mcp` as its own process, so the MCP
// server cannot share memory with the window the user has open. The app therefore
// publishes where its MCP bridge listens — one small record per running app under
// <pref>/agent/instances/<pid>.json — and `--mcp` reads those records to attach
// to the open design instead of starting on an empty one.
#pragma once
#include <string>
#include <vector>

// Bumped when the record or the bridge handshake changes.
constexpr int kBridgeProtocol = 1;  // unchanged by the 1.0 rename: old windows and
                                    // old `--mcp` clients keep the same wire shape.

// The app identity a bridge may report. 1.0 answers "ProtoVirtuo"; a 0.x window
// still answers "designElectronics", and a 1.0 client must attach to both so an
// upgrade does not strand the client against an app that is still running.
constexpr const char* kBridgeApp = "ProtoVirtuo";
constexpr const char* kBridgeLegacyApp = "designElectronics";

// The document target a running app binds to (T14C): a client that attaches must
// edit exactly this document at exactly this revision, or fail closed.
struct LiveTarget {
    std::string instanceId;     // durable server-instance identity
    std::string documentUid;    // ProtoVirtuo document uid
    std::string epoch;          // changes on open/new/replacement
    long long revision = 0;     // monotonic within the epoch
    // The app speaks the T14C binding protocol: a client must not send document
    // commands without an explicit target once this is set.
    bool binding = false;

    bool valid() const { return !instanceId.empty() && !documentUid.empty() && !epoch.empty() && revision >= 0; }
};

// One running app that offers its open design to MCP clients.
struct LiveInstance {
    int pid = 0;
    int port = 0;  // 127.0.0.1, chosen by the app
    std::string token;
    std::string version;
    std::string exe;
    long long startedAt = 0;  // unix milliseconds
    long long focusAt = 0;    // last time the window was focused
    // Diagnostics for discovery; the handshake (`hello`) is authoritative because
    // the user can edit between the record being written and a client attaching.
    LiveTarget target;
};

namespace live {

int pid();  // this process

// Where the records live: $DE_LIVE_DIR when set (tests keep their own), else
// <pref>/agent/instances.
std::string dir();

// Publish this process's bridge so MCP clients can find it. Returns the file
// written (empty when there is no writable preference folder).
std::string publish(int port, const std::string& token, const std::string& version, const std::string& exe);
// The window gained focus: rewrite the record so this is the preferred instance
// when several are open.
void focus();
// Republish the document target after a committed change (or a replacement).
void setTarget(const LiveTarget& target);
// Never let a record outlive its process.
void unpublish();

// Records found on disk, most recently focused first. Records of processes that
// are gone are removed on the way.
std::vector<LiveInstance> instances();

bool alive(int pid);  // is that process still running?
void forget(int pid);
// Does the bridge named by that record still answer, and is it this app (same
// pid, same protocol) rather than something that reused the port? When the app
// answers with its current target, `out` receives it (legacy/fake bridges leave
// it invalid: those sessions run unbound and are reported separately).
bool hello(const LiveInstance& in, LiveTarget* out = nullptr);

}  // namespace live
