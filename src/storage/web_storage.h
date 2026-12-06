#pragma once

// Web (Emscripten) durable library adapter — T16 of the ProtoVirtuo work plan.
//
// Why this exists, and why it is not `pv::LibraryStore`:
//
//   * `pv::LibraryStore` (src/storage/library_store.{h,cpp}) is the native
//     transactional store. It needs flock/O_EXCL/fsync/links and therefore
//     throws "Native durable storage is unavailable on this platform" on
//     Emscripten, and CMake only compiles it into `pv_native_storage`, which the
//     Web target does not link. The Web build has no `PV_NATIVE_STORAGE`, no
//     pref-path durability and no cross-process lock, so the transactional
//     index-generation machinery cannot run there unchanged.
//   * The browser *does* provide durable key/value storage (IndexedDB) and the
//     page owns the virtual filesystem (`FS`). The narrowest adapter that lets
//     `src/web.cpp` open and flush the durable library is therefore a small
//     store with the same durability *contract* — explicit mount state, a
//     storage generation, asynchronous flush receipts that are only reported
//     after the IndexedDB transaction commits, typed failures that are never
//     reported as saved — and none of the native-only assumptions.
//
// The split of responsibilities:
//
//   * This file (compiled through src/web.cpp) owns the state machine, the
//     durable root, the library index file, write detection and the receipts.
//   * docs/app/loader.js owns the platform half: the IndexedDB connection, the
//     pre-run population of the virtual FS, and the snapshot+commit that stands
//     in for `FS.syncfs()` (a plain IDB transaction replaces `-lidbfs.js`, which
//     would need a link-flag change in CMakeLists.txt that is outside this
//     task's lease).
//
// Contract mapping (docs/contracts/v1.md, "Storage and transaction domains"):
//
//   * `LibraryStore` root identity -> `library/library-root.v1.json` with a
//     durable `root_id`; reopening the same data dir reuses it, exactly like a
//     native store reopening its own root.
//   * "one authoritative index generation" -> `library/index.v1.json` plus the
//     IndexedDB manifest, both carrying the storage generation. A flush is the
//     publication of the next generation.
//   * receipt states -> `committed` / `unchanged` / `failed` / `unknown` with
//     before/after generations; `saved()` is true only for committed/unchanged.
//     `queued`/`running`/`failed`/`unknown` never claim a committed change and
//     a transport timeout is `unknown`, not failure.
//   * failpoints -> `StoreOptions::fault` (C++ side) and the test-only
//     `DEWebStorage.fault` injection in loader.js, mirroring `StoreFault`.
//
// Everything here is `inline` on purpose. The Web target compiles a fixed
// source list (CMakeLists.txt is outside T16's write lease), so the adapter is
// header-only and `web_storage.cpp` is the translation-unit slot that a later
// build-system change can add to `DE_SOURCES` without duplicating symbols.

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

#include "json.h"

#if defined(__EMSCRIPTEN__) && defined(PV_NATIVE_STORAGE)
#error "The Web build must not define PV_NATIVE_STORAGE: the IndexedDB adapter owns durability there"
#endif

namespace pv {
namespace web {

// ---------------------------------------------------------------------------
// Vocabulary
// ---------------------------------------------------------------------------

// Explicit mount/sync state of the browser store. `Refused` is terminal: the
// page could not obtain durable storage (no IndexedDB, blocked, private-mode
// policy) and every write attempt must stay typed and unsaved.
enum class CacheState {
    Disabled,     // embed/read-only or non-Web build: the library is not opened
    Mounting,     // asking the page for the durable root
    Ready,        // mounted, index loaded, writes may be requested
    Flushing,     // a snapshot/commit is in flight
    FlushFailed,  // last flush failed; still mounted, nothing claimed saved
    Refused,      // durable storage unavailable/persistence denied
    Closed,
};

enum class ReceiptState {
    Committed,  // the IndexedDB transaction committed a new generation
    Unchanged,  // nothing changed since the last commit; equal generations
    Failed,     // typed failure; no generation was published
    Unknown,    // outcome lost (timeout); never treated as saved
};

enum class StoreErrorCode {
    None,
    Unsupported,         // non-Web build or page without the loader bridge
    PersistenceDenied,   // IndexedDB missing/blocked/private-mode refusal
    MountFailed,         // IndexedDB could not be opened
    RootMismatch,        // the page mounted a different data dir than SDL reports
    NotReady,            // flush requested before the mount completed
    Busy,                // an operation is already pending
    QuotaExceeded,       // the browser refused the write (quota/eviction)
    WriteFailed,         // transaction aborted for another reason
    ReadFailed,          // stored records could not be read back
    Corrupt,             // persisted digest does not match the stored records
    Interrupted,         // page lifecycle tore the transaction down
    TimedOut,            // no completion within StoreOptions::flush_timeout_ms
    Internal,            // programmer error; reported, never silently ignored
};

const char* cacheStateName(CacheState state);
const char* receiptStateName(ReceiptState state);
const char* storeErrorCodeName(StoreErrorCode code);
StoreErrorCode storeErrorCodeFromName(const std::string& name);

struct StoreError {
    StoreErrorCode code = StoreErrorCode::None;
    std::string detail;
    bool ok() const { return code == StoreErrorCode::None; }
};

// A flush receipt. `saved()` is the only way callers may conclude durability.
struct FlushReceipt {
    ReceiptState state = ReceiptState::Unknown;
    bool changed = false;
    std::uint64_t before_generation = 0;
    std::uint64_t after_generation = 0;
    std::uint64_t files = 0;
    std::uint64_t bytes = 0;
    std::string digest;
    std::string digest_algo;
    std::string reason;
    std::uint64_t duration_ms = 0;
    StoreError error;

    bool saved() const {
        return (state == ReceiptState::Committed || state == ReceiptState::Unchanged) && error.ok();
    }
};

// What the store knows about its durable root right after mounting it.
struct MountReport {
    CacheState state = CacheState::Disabled;
    std::string data_dir;          // durable app data dir (SDL pref path)
    std::string root;              // data_dir + library subdirectory
    std::string page_root;         // what loader.js actually mounted
    std::string root_id;           // durable identity of this library root
    std::string persistence;       // persistent | best-effort | unknown | denied
    std::string digest;
    std::string digest_algo;
    std::uint64_t generation = 0;  // last generation committed by IndexedDB
    std::uint64_t files = 0;
    std::uint64_t bytes = 0;
    std::uint64_t mount_ms = 0;
    StoreError error;
};

struct StoreOptions {
    std::string data_dir;                    // absolute durable data dir
    std::string library_subdir = "library";  // root identity + index live here
    bool auto_flush = true;                  // commit detection in tick()
    std::uint64_t debounce_ms = 350;         // quiet period before an auto flush
    std::uint64_t flush_timeout_ms = 8000;   // -> ReceiptState::Unknown
    // Test-only failpoint, mirroring the native StoreFault. True fails the
    // flush with `code` before anything is published.
    std::function<bool(StoreErrorCode& code)> fault;
};

class WebLibraryStore;

// ---------------------------------------------------------------------------
// WebLibraryStore
// ---------------------------------------------------------------------------
class WebLibraryStore {
public:
    using FlushDone = std::function<void(const FlushReceipt&)>;

    // Opens (and validates) the durable library root. Never returns nullptr:
    // a refusal is reported through state()/report() so the caller can surface
    // it instead of guessing. `failure` receives a short human-readable reason.
    static std::unique_ptr<WebLibraryStore> open(const StoreOptions& options, std::string* failure = nullptr);

    ~WebLibraryStore();
    WebLibraryStore(const WebLibraryStore&) = delete;
    WebLibraryStore& operator=(const WebLibraryStore&) = delete;

    const MountReport& report() const { return report_; }
    CacheState state() const { return state_; }
    bool ready() const { return state_ == CacheState::Ready || state_ == CacheState::FlushFailed; }
    bool flushing() const { return flushing_; }
    const FlushReceipt* lastReceipt() const { return last_receipt_.has_value() ? &*last_receipt_ : nullptr; }
    const StoreOptions& options() const { return options_; }

    // Requests a commit of the durable tree. The callback runs on the browser
    // event loop (inside the IndexedDB completion task), not inside a rendered
    // frame, so it must not touch app UI directly — queue UI work instead.
    // A request while another flush is in flight is coalesced into one pending
    // follow-up; a request on a refused store fails immediately, typed.
    void requestFlush(const std::string& reason, FlushDone done = {});

    // Called from the page timer (loader.js). Detects writes that bypassed an
    // explicit commit (settings, part installs, autosave) and debounces a flush;
    // also enforces the flush timeout so a lost completion becomes `unknown`.
    void tick();

    // IndexedDB completion, called by the exported C entry point in web.cpp.
    void completeFromJs(int ok, const std::string& result_json);

    // JSON view for the loader handshake and the headless tests.
    Json toJson() const;
    std::string infoJson() const { return toJson().dump(); }

    void close();

    // Internal: exposed for the C exports; not part of the app-facing surface.
    void noteFaultForTest(StoreErrorCode code) { forced_error_ = code; }

private:
    explicit WebLibraryStore(StoreOptions options) : options_(std::move(options)) {}
    bool mount(std::string* failure);
    void startFlush(const std::string& reason, FlushDone done);
    void finishFlush(const FlushReceipt& receipt);
    void deliver();
    void beginFlushIfNeeded();
    bool writeIndex(std::uint64_t generation, const std::string& digest, const std::string& algo,
                    std::uint64_t files, std::uint64_t bytes);
    std::string fingerprint() const;
    void refreshRootId();
    FlushReceipt failedReceipt(StoreErrorCode code, const std::string& detail, const std::string& reason) const;
    static Json receiptJson(const FlushReceipt& receipt);

    StoreOptions options_;
    CacheState state_ = CacheState::Mounting;
    MountReport report_;
    bool flushing_ = false;
    // A root identity file created during this mount is not user content, so the
    // fingerprint deliberately ignores it; publish it once explicitly.
    bool root_pending_ = false;
    std::uint64_t target_generation_ = 0;
    std::string flush_reason_;
    FlushDone flush_done_;
    std::string flush_fingerprint_;
    std::string persisted_fingerprint_;
    std::string last_seen_fingerprint_;
    std::uint64_t flush_started_ms_ = 0;
    std::uint64_t last_change_ms_ = 0;
    std::uint64_t flush_count_ = 0;
    std::uint64_t failure_count_ = 0;
    std::uint64_t timeout_count_ = 0;
    std::uint64_t late_completions_ = 0;
    std::uint64_t retry_after_ms_ = 0;
    CacheState state_before_flush_ = CacheState::Ready;
    bool pending_ = false;
    std::string pending_reason_;
    FlushDone pending_done_;
    StoreErrorCode forced_error_ = StoreErrorCode::None;
    std::optional<FlushReceipt> last_receipt_;
};

// ---------------------------------------------------------------------------
// Implementation
// ---------------------------------------------------------------------------

namespace detail {

inline bool isDirectory(const std::string& path) {
    SDL_PathInfo info;
    return SDL_GetPathInfo(path.c_str(), &info) && info.type == SDL_PATHTYPE_DIRECTORY;
}

inline bool exists(const std::string& path) {
    SDL_PathInfo info;
    return SDL_GetPathInfo(path.c_str(), &info) && info.type != SDL_PATHTYPE_NONE;
}

inline std::string joinPath(const std::string& base, const std::string& name) {
    if (base.empty()) return name;
    if (!name.empty() && name.front() == '/') return name;
    if (base.back() == '/') return base + name;
    return base + "/" + name;
}

inline std::string trimTrailingSlashes(std::string path) {
    while (path.size() > 1 && path.back() == '/') path.pop_back();
    return path;
}

// Creates `path` and every missing parent. SDL_CreateDirectory is single-level.
inline bool ensureDirectory(const std::string& path) {
    if (path.empty()) return false;
    if (isDirectory(path)) return true;
    const std::size_t slash = path.find_last_of('/');
    if (slash != std::string::npos && slash > 0) {
        if (!ensureDirectory(path.substr(0, slash))) return false;
    }
    if (SDL_CreateDirectory(path.c_str())) return true;
    return isDirectory(path);  // a concurrent creator is fine
}

inline bool writeFileAtomic(const std::string& path, const std::string& bytes) {
    const std::string tmp = path + ".tmp";
    if (!SDL_SaveFile(tmp.c_str(), bytes.data(), bytes.size())) return false;
    SDL_RemovePath(path.c_str());  // rename(2) replaces, SDL_RenamePath does not
    if (!SDL_RenamePath(tmp.c_str(), path.c_str())) {
        SDL_RemovePath(tmp.c_str());
        return false;
    }
    return true;
}

inline bool readFile(const std::string& path, std::string& out) {
    std::size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (!data) return false;
    out.assign(static_cast<const char*>(data), size);
    SDL_free(data);
    return true;
}

struct DirEntry {
    std::string name;
    bool directory = false;
    std::uint64_t size = 0;
    std::int64_t modify_ms = 0;
};

inline std::vector<DirEntry> readDir(const std::string& path) {
    std::vector<DirEntry> out;
    SDL_EnumerateDirectory(
        path.c_str(),
        [](void* userdata, const char* dirname, const char* fname) {
            auto* entries = static_cast<std::vector<DirEntry>*>(userdata);
            const std::string full = joinPath(dirname, fname);
            SDL_PathInfo info;
            if (!SDL_GetPathInfo(full.c_str(), &info)) return SDL_ENUM_CONTINUE;
            DirEntry entry;
            entry.name = fname;
            entry.directory = info.type == SDL_PATHTYPE_DIRECTORY;
            entry.size = info.type == SDL_PATHTYPE_FILE ? info.size : 0;
            entry.modify_ms = static_cast<std::int64_t>(info.modify_time / 1000000);
            entries->push_back(std::move(entry));
            return SDL_ENUM_CONTINUE;
        },
        &out);
    std::sort(out.begin(), out.end(), [](const DirEntry& a, const DirEntry& b) { return a.name < b.name; });
    return out;
}

// Content-free write detector: names, sizes and modification times of the whole
// durable tree. Enough to notice "something was committed" without hashing the
// bytes on every frame; the authoritative digest is computed by the page when
// it actually commits.
inline void fingerprintInto(const std::string& root, const std::string& relative, std::uint64_t& hash) {
    const std::string full = relative.empty() ? root : joinPath(root, relative);
    for (const auto& entry : readDir(full)) {
        const std::string child = relative.empty() ? entry.name : relative + "/" + entry.name;
        // The index/root files are the store's own bookkeeping, not user content:
        // every published generation rewrites them, and treating that as a user
        // write would make each flush trigger the next one forever.
        if (child == "library/index.v1.json" || child == "library/library-root.v1.json") continue;
        if (child.rfind("library/", 0) == 0 && child.size() > 4 && child.compare(child.size() - 4, 4, ".tmp") == 0)
            continue;
        // Directories contribute their name only: a file created inside a folder
        // bumps the folder's mtime, and that is not a content change itself. The
        // files inside are hashed on their own.
        std::string bytes = child + '\0';
        if (!entry.directory)
            bytes += std::to_string(entry.size) + '\0' + std::to_string(entry.modify_ms) + '\0';
        for (unsigned char c : bytes) {
            hash ^= static_cast<std::uint64_t>(c);
            hash *= 1099511628211ULL;
        }
        if (entry.directory) fingerprintInto(root, child, hash);
    }
}

inline std::string fingerprintHex(const std::string& root) {
    std::uint64_t hash = 1469598103934665603ULL;
    fingerprintInto(root, std::string(), hash);
    static const char* digits = "0123456789abcdef";
    std::string out(16, '0');
    for (int i = 15; i >= 0; --i) {
        out[static_cast<std::size_t>(i)] = digits[hash & 0xF];
        hash >>= 4;
    }
    return out;
}

inline std::uint64_t nowMs() { return static_cast<std::uint64_t>(SDL_GetTicks()); }

inline std::string randomHex(std::size_t hex_digits) {
    static const char* digits = "0123456789abcdef";
    std::string out;
    out.reserve(hex_digits);
    // SDL_rand_r needs a caller-owned state; a monotonic seed keeps ids unique
    // within a session and the creation time keeps them distinct across reloads.
    static std::uint64_t state = 0x9E3779B97F4A7C15ULL ^ (nowMs() * 0x2545F4914F6CDD1DULL);
    while (out.size() < hex_digits) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        out += digits[state & 0xF];
    }
    out.resize(hex_digits);
    return out;
}

inline std::string numberToText(std::uint64_t value) { return std::to_string(value); }

// JS bridge. These bodies are only compiled for the Web target; the native
// translation unit sees only the declarations of the helpers above.
#if defined(__EMSCRIPTEN__)
extern "C" void de_web_storage_flush_complete(int ok, const char* result_json);
EM_JS_DEPS(de_js_storage_info, "$stringToNewUTF8");
EM_JS(char*, de_js_storage_info, (), {
    const s = (typeof Module !== 'undefined' && Module) ? Module.pvStore : undefined;
    const fallback = JSON.stringify({
        state: 'refused',
        error: { code: 'UNSUPPORTED', detail: 'the page did not expose Module.pvStore (docs/app/loader.js)' },
        supported: false,
    });
    if (!s || !s.info) return stringToNewUTF8(fallback);
    try {
        return stringToNewUTF8(JSON.stringify(s.info()));
    } catch (e) {
        return stringToNewUTF8(fallback);
    }
});
EM_JS_DEPS(de_js_random_hex, "$stringToNewUTF8");
EM_JS(char*, de_js_random_hex, (int digits), {
    // The durable root id must be unique per created store, not per run:
    // SDL_GetTicks() at startup is effectively a constant in the browser.
    const count = Math.ceil(Math.max(8, digits | 0) / 2);
    const bytes = new Uint8Array(count);
    let filled = false;
    try {
        const c = (typeof globalThis !== 'undefined' ? globalThis : self).crypto;
        if (c && c.getRandomValues) {
            c.getRandomValues(bytes);
            filled = true;
        }
    } catch (e) {
        filled = false;
    }
    if (!filled) for (let i = 0; i < count; i++) bytes[i] = Math.floor(Math.random() * 256);
    let out = '';
    for (let i = 0; i < bytes.length; i++) out += bytes[i].toString(16).padStart(2, '0');
    return stringToNewUTF8(out.slice(0, Math.max(8, digits | 0)));
});
EM_JS(void, de_js_storage_begin_flush, (const char* request_json), {
    const payload = UTF8ToString(request_json);
    const report = (ok, body) => {
        try {
            Module.ccall('de_web_storage_flush_complete', null, ['number', 'string'],
                         [ok ? 1 : 0, JSON.stringify(body || {})]);
        } catch (e) { console.error('pvStore: completion callback failed', e); }
    };
    const s = (typeof Module !== 'undefined' && Module) ? Module.pvStore : undefined;
    if (!s || !s.beginFlush) {
        report(false, { error: { code: 'UNSUPPORTED', detail: 'Module.pvStore.beginFlush is missing' } });
        return;
    }
    try {
        s.beginFlush(payload).then((r) => report(!!r.ok, r), (e) => report(false, {
            error: { code: 'INTERRUPTED', detail: String((e && e.message) || e) },
        }));
    } catch (e) {
        report(false, { error: { code: 'INTERRUPTED', detail: String((e && e.message) || e) } });
    }
});
EM_JS(void, de_js_storage_publish_receipt, (const char* receipt_json), {
    const s = (typeof Module !== 'undefined' && Module) ? Module.pvStore : undefined;
    if (!s || !s.publishReceipt) return;
    try {
        s.publishReceipt(UTF8ToString(receipt_json));
    } catch (e) { console.warn('pvStore: publishReceipt failed', e); }
});

inline std::string jsInfoJson() {
    char* text = de_js_storage_info();
    std::string out = text ? text : "";
    std::free(text);
    return out;
}

inline std::string jsRandomHex(int digits) {
    char* text = de_js_random_hex(digits);
    std::string out = text ? text : "";
    std::free(text);
    return out;
}

inline void jsBeginFlush(const std::string& request_json) {
    de_js_storage_begin_flush(request_json.c_str());
}

inline void jsPublishReceipt(const std::string& receipt_json) {
    de_js_storage_publish_receipt(receipt_json.c_str());
}
#else
inline std::string jsRandomHex(int) { return std::string(); }
inline std::string jsInfoJson() { return std::string(); }
inline void jsBeginFlush(const std::string&) {}
inline void jsPublishReceipt(const std::string&) {}
#endif

}  // namespace detail

// ---------------------------------------------------------------------------
// Small accessors
// ---------------------------------------------------------------------------
inline const char* cacheStateName(CacheState state) {
    switch (state) {
        case CacheState::Disabled: return "disabled";
        case CacheState::Mounting: return "mounting";
        case CacheState::Ready: return "ready";
        case CacheState::Flushing: return "flushing";
        case CacheState::FlushFailed: return "flush-failed";
        case CacheState::Refused: return "refused";
        case CacheState::Closed: return "closed";
    }
    return "unknown";
}

inline const char* receiptStateName(ReceiptState state) {
    switch (state) {
        case ReceiptState::Committed: return "committed";
        case ReceiptState::Unchanged: return "unchanged";
        case ReceiptState::Failed: return "failed";
        case ReceiptState::Unknown: return "unknown";
    }
    return "unknown";
}

inline const char* storeErrorCodeName(StoreErrorCode code) {
    switch (code) {
        case StoreErrorCode::None: return "NONE";
        case StoreErrorCode::Unsupported: return "UNSUPPORTED";
        case StoreErrorCode::PersistenceDenied: return "PERSISTENCE_DENIED";
        case StoreErrorCode::MountFailed: return "MOUNT_FAILED";
        case StoreErrorCode::RootMismatch: return "ROOT_MISMATCH";
        case StoreErrorCode::NotReady: return "NOT_READY";
        case StoreErrorCode::Busy: return "BUSY";
        case StoreErrorCode::QuotaExceeded: return "QUOTA_EXCEEDED";
        case StoreErrorCode::WriteFailed: return "WRITE_FAILED";
        case StoreErrorCode::ReadFailed: return "READ_FAILED";
        case StoreErrorCode::Corrupt: return "CORRUPT";
        case StoreErrorCode::Interrupted: return "INTERRUPTED";
        case StoreErrorCode::TimedOut: return "TIMED_OUT";
        case StoreErrorCode::Internal: return "INTERNAL";
    }
    return "INTERNAL";
}

inline StoreErrorCode storeErrorCodeFromName(const std::string& name) {
    if (name == "UNSUPPORTED") return StoreErrorCode::Unsupported;
    if (name == "PERSISTENCE_DENIED") return StoreErrorCode::PersistenceDenied;
    if (name == "MOUNT_FAILED") return StoreErrorCode::MountFailed;
    if (name == "ROOT_MISMATCH") return StoreErrorCode::RootMismatch;
    if (name == "NOT_READY") return StoreErrorCode::NotReady;
    if (name == "BUSY") return StoreErrorCode::Busy;
    if (name == "QUOTA_EXCEEDED") return StoreErrorCode::QuotaExceeded;
    if (name == "WRITE_FAILED") return StoreErrorCode::WriteFailed;
    if (name == "READ_FAILED") return StoreErrorCode::ReadFailed;
    if (name == "CORRUPT") return StoreErrorCode::Corrupt;
    if (name == "INTERRUPTED") return StoreErrorCode::Interrupted;
    if (name == "TIMED_OUT") return StoreErrorCode::TimedOut;
    if (name == "INTERNAL") return StoreErrorCode::Internal;
    return StoreErrorCode::None;
}

// ---------------------------------------------------------------------------
// WebLibraryStore implementation
// ---------------------------------------------------------------------------

inline WebLibraryStore::~WebLibraryStore() = default;

inline std::unique_ptr<WebLibraryStore> WebLibraryStore::open(const StoreOptions& options, std::string* failure) {
    auto store = std::unique_ptr<WebLibraryStore>(new WebLibraryStore(options));
    std::string reason;
    if (!store->mount(&reason)) {
        store->report_.error.detail = reason;
        if (failure) *failure = reason;
    }
    return store;
}

inline bool WebLibraryStore::mount(std::string* failure) {
    using namespace detail;
    const std::uint64_t started = nowMs();
    state_ = CacheState::Mounting;
    report_.data_dir = trimTrailingSlashes(options_.data_dir);
    report_.root = joinPath(report_.data_dir, options_.library_subdir);
    if (report_.data_dir.empty()) {
        state_ = CacheState::Disabled;
        report_.state = state_;
        report_.error = {StoreErrorCode::Internal, "no durable data directory was resolved"};
        if (failure) *failure = report_.error.detail;
        return false;
    }
#if !defined(__EMSCRIPTEN__)
    // Native builds keep the real `pv::LibraryStore`; this adapter is inert.
    state_ = CacheState::Disabled;
    report_.state = state_;
    report_.error = {StoreErrorCode::Unsupported, "the browser library is only available in the Web build"};
    if (failure) *failure = report_.error.detail;
    return false;
#else
    Json page = Json::parse(jsInfoJson());
    if (!page.isObject()) {
        state_ = CacheState::Refused;
        report_.state = state_;
        report_.error = {StoreErrorCode::Unsupported, "docs/app/loader.js did not answer the storage handshake"};
        if (failure) *failure = report_.error.detail;
        return false;
    }
    report_.persistence = page["persistence"].str("unknown");
    report_.page_root = trimTrailingSlashes(page["root"].str());
    report_.digest_algo = page["digestAlgo"].str();
    const std::string page_state = page["state"].str("refused");
    if (page_state != "ready") {
        // The page could not open IndexedDB, was blocked, or found a corrupt
        // snapshot. Never pretend the library is loaded.
        state_ = CacheState::Refused;
        report_.state = state_;
        report_.error.code = storeErrorCodeFromName(page["error"]["code"].str("MOUNT_FAILED"));
        if (report_.error.code == StoreErrorCode::None) report_.error.code = StoreErrorCode::MountFailed;
        report_.error.detail = page["error"]["detail"].str("the page could not open the durable store");
        if (failure) *failure = report_.error.detail;
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "web library: mount refused: %s (%s)",
                     storeErrorCodeName(report_.error.code), report_.error.detail.c_str());
        return false;
    }
    if (!report_.page_root.empty() && report_.page_root != report_.data_dir) {
        // Fail closed: never write the library under a root the page did not
        // mount, and never report a store as ready when the two disagree.
        state_ = CacheState::Refused;
        report_.state = state_;
        report_.error = {StoreErrorCode::RootMismatch,
                         "the page mounted \"" + report_.page_root + "\" but the app data dir is \"" +
                             report_.data_dir + "\""};
        if (failure) *failure = report_.error.detail;
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "web library: %s", report_.error.detail.c_str());
        return false;
    }
    report_.generation = static_cast<std::uint64_t>(page["generation"].num(0));
    report_.digest = page["digest"].str();
    report_.files = static_cast<std::uint64_t>(page["files"].num(0));
    report_.bytes = static_cast<std::uint64_t>(page["bytes"].num(0));
    if (!ensureDirectory(report_.root)) {
        state_ = CacheState::Refused;
        report_.state = state_;
        report_.error = {StoreErrorCode::WriteFailed,
                         "could not create the library root \"" + report_.root + "\": " + SDL_GetError()};
        if (failure) *failure = report_.error.detail;
        return false;
    }
    // Baseline the fingerprint *before* the root file may be created: creating
    // it is a real change that the first flush must publish, otherwise a
    // boot-only session would regenerate the root id on every reload.
    persisted_fingerprint_ = fingerprint();
    {
        std::string existing;
        const bool hadRoot = readFile(joinPath(report_.root, "library-root.v1.json"), existing);
        refreshRootId();
        root_pending_ = !hadRoot;
    }
    // The persisted index is the app's view of what the last committed
    // generation contains; a missing index is a fresh (generation 0) library.
    std::string index_text;
    if (readFile(joinPath(report_.root, "index.v1.json"), index_text)) {
        Json index = Json::parse(index_text);
        if (index.isObject() && index["generation"].num() > (double)report_.generation)
            report_.generation = static_cast<std::uint64_t>(index["generation"].num());
    }
    state_ = CacheState::Ready;
    report_.state = state_;
    report_.mount_ms = nowMs() - started;
    SDL_Log("web library: mounted %s (generation %llu, %llu files, %llu bytes, persistence %s)",
            report_.root.c_str(), static_cast<unsigned long long>(report_.generation),
            static_cast<unsigned long long>(report_.files), static_cast<unsigned long long>(report_.bytes),
            report_.persistence.c_str());
    return true;
#endif
}

inline void WebLibraryStore::refreshRootId() {
    using namespace detail;
    const std::string path = joinPath(report_.root, "library-root.v1.json");
    std::string text;
    if (readFile(path, text)) {
        Json root = Json::parse(text);
        report_.root_id = root["root_id"].str();
        if (!report_.root_id.empty()) return;
    }
    report_.root_id = jsRandomHex(32);
    if (report_.root_id.size() != 32) report_.root_id = randomHex(32);
    Json root = Json::object();
    root.set("format", "protovirtuo-web-library-root");
    root.set("version", 1);
    root.set("root_id", report_.root_id);
    root.set("created_ms", (double)nowMs());
    writeFileAtomic(path, root.dump(1));
    SDL_Log("web library: created durable root id %s", report_.root_id.c_str());
}

inline bool WebLibraryStore::writeIndex(std::uint64_t generation, const std::string& digest,
                                        const std::string& algo, std::uint64_t files,
                                        std::uint64_t bytes) {
    using namespace detail;
    Json index = Json::object();
    index.set("format", "protovirtuo-web-library-index");
    index.set("version", 1);
    index.set("root_id", report_.root_id);
    index.set("generation", (double)generation);
    index.set("digest", digest);
    index.set("digest_algo", algo.empty() ? report_.digest_algo : algo);
    index.set("files", (double)files);
    index.set("bytes", (double)bytes);
    index.set("updated_ms", (double)nowMs());
    return writeFileAtomic(joinPath(report_.root, "index.v1.json"), index.dump(1));
}

inline std::string WebLibraryStore::fingerprint() const {
    return detail::fingerprintHex(report_.data_dir);
}

inline FlushReceipt WebLibraryStore::failedReceipt(StoreErrorCode code, const std::string& detail,
                                                   const std::string& reason) const {
    FlushReceipt receipt;
    receipt.state = ReceiptState::Failed;
    receipt.changed = false;
    receipt.before_generation = report_.generation;
    receipt.after_generation = report_.generation;
    receipt.reason = reason;
    receipt.digest_algo = report_.digest_algo;
    receipt.error = {code, detail};
    return receipt;
}

inline void WebLibraryStore::requestFlush(const std::string& reason, FlushDone done) {
    if (flushing_) {
        pending_ = true;
        pending_reason_ = reason;
        pending_done_ = std::move(done);
        return;
    }
    if (!ready()) {
        // Typed refusal, never a success: the library was not mounted.
        FlushReceipt receipt = failedReceipt(
            state_ == CacheState::Refused ? report_.error.code : StoreErrorCode::NotReady,
            state_ == CacheState::Refused ? report_.error.detail : "the durable library is not mounted",
            reason);
        ++failure_count_;
        last_receipt_ = receipt;
        state_ = state_ == CacheState::Refused ? CacheState::Refused : CacheState::FlushFailed;
        if (done) done(receipt);
        detail::jsPublishReceipt(receiptJson(last_receipt_ ? *last_receipt_ : FlushReceipt()).dump());
        return;
    }
    startFlush(reason, std::move(done));
}

inline void WebLibraryStore::startFlush(const std::string& reason, FlushDone done) {
    using namespace detail;
    const std::uint64_t started = nowMs();
    flush_reason_ = reason;
    flush_done_ = std::move(done);
    flush_fingerprint_ = fingerprint();
    if (flush_fingerprint_ == persisted_fingerprint_ && report_.generation > 0) {
        FlushReceipt receipt;
        receipt.state = ReceiptState::Unchanged;
        receipt.changed = false;
        receipt.before_generation = report_.generation;
        receipt.after_generation = report_.generation;
        receipt.files = report_.files;
        receipt.bytes = report_.bytes;
        receipt.digest = report_.digest;
        receipt.digest_algo = report_.digest_algo;
        receipt.reason = reason;
        flush_count_++;
        last_receipt_ = receipt;
        finishFlush(receipt);  // publishes the receipt and runs any coalesced request
        return;
    }
    state_before_flush_ = state_;
    target_generation_ = report_.generation + 1;
    // The pending index records the generation the *next* commit will publish.
    // A failed flush rewrites it back, so the file never claims a generation the
    // IndexedDB snapshot does not contain.
    writeIndex(target_generation_, report_.digest, report_.digest_algo, report_.files, report_.bytes);
    state_ = CacheState::Flushing;
    flushing_ = true;
    flush_started_ms_ = started;
    Json request = Json::object();
    request.set("root", report_.data_dir);
    request.set("library", report_.root);
    request.set("generation", (double)target_generation_);
    request.set("reason", reason);
    if (forced_error_ != StoreErrorCode::None) {
        // Test failpoint: behave like a browser refusal before anything is
        // written. Never published, never saved.
        const StoreErrorCode code = forced_error_;
        forced_error_ = StoreErrorCode::None;
        flushing_ = false;
        FlushReceipt receipt = failedReceipt(code, "injected store fault", reason);
        receipt.duration_ms = nowMs() - started;
        finishFlush(receipt);
        return;
    }
    jsBeginFlush(request.dump());
}

inline void WebLibraryStore::completeFromJs(int ok, const std::string& result_json) {
    using namespace detail;
    if (!flushing_) {
        // A late completion after a timeout is still evidence that the browser
        // transaction settled. Publish it as what it is (the earlier `unknown`
        // receipt stays in the log); never invert a failure into a success.
        SDL_Log("web library: late flush completion (ok=%d) for generation %llu", ok,
                static_cast<unsigned long long>(target_generation_));
        ++late_completions_;
    }
    Json result = Json::parse(result_json);
    FlushReceipt receipt;
    receipt.reason = flush_reason_;
    receipt.duration_ms = static_cast<std::uint64_t>(result["duration_ms"].num(
        (double)(nowMs() - flush_started_ms_)));
    receipt.digest_algo = result["digest_algo"].str(report_.digest_algo);
    if (ok && result["ok"].boolean(false)) {
        receipt.state = ReceiptState::Committed;
        receipt.changed = true;
        receipt.before_generation = report_.generation;
        receipt.after_generation = target_generation_;
        receipt.files = static_cast<std::uint64_t>(result["files"].num((double)report_.files));
        receipt.bytes = static_cast<std::uint64_t>(result["bytes"].num((double)report_.bytes));
        receipt.digest = result["digest"].str();
        report_.generation = target_generation_;
        report_.files = receipt.files;
        report_.bytes = receipt.bytes;
        report_.digest = receipt.digest;
        report_.digest_algo = receipt.digest_algo;
        report_.state = state_ = CacheState::Ready;
        persisted_fingerprint_ = flush_fingerprint_;
        writeIndex(report_.generation, report_.digest, report_.digest_algo, report_.files, report_.bytes);
        flush_count_++;
        SDL_Log("web library: committed generation %llu (%llu files, %llu bytes, %s, %llums)",
                static_cast<unsigned long long>(report_.generation),
                static_cast<unsigned long long>(report_.files),
                static_cast<unsigned long long>(report_.bytes), receipt.digest.c_str(),
                static_cast<unsigned long long>(receipt.duration_ms));
    } else {
        const std::string code_name = result["error"]["code"].str("WRITE_FAILED");
        StoreErrorCode code = storeErrorCodeFromName(code_name);
        if (code == StoreErrorCode::None) code = StoreErrorCode::WriteFailed;
        receipt.state = ReceiptState::Failed;
        receipt.changed = false;
        receipt.before_generation = report_.generation;
        receipt.after_generation = report_.generation;
        receipt.error = {code, result["error"]["detail"].str("the durable commit did not complete")};
        report_.state = state_ = CacheState::FlushFailed;
        // Keep the MEMFS index honest about what is actually durable. The tree
        // stays "not persisted": persisted_fingerprint_ is deliberately left at
        // the last committed state, so a retry really commits the same content.
        writeIndex(report_.generation, report_.digest, report_.digest_algo, report_.files, report_.bytes);
        retry_after_ms_ = nowMs() + 5000;  // no automatic retry storm
        ++failure_count_;
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "web library: flush failed: %s (%s)",
                     storeErrorCodeName(code), receipt.error.detail.c_str());
    }
    finishFlush(receipt);
}

inline void WebLibraryStore::finishFlush(const FlushReceipt& receipt) {
    flushing_ = false;
    flush_started_ms_ = 0;
    last_receipt_ = receipt;
    if (flush_done_) {
        FlushDone cb = std::move(flush_done_);
        flush_done_ = nullptr;
        if (cb) cb(receipt);
    }
    detail::jsPublishReceipt(receiptJson(receipt).dump());
    if (pending_) {
        pending_ = false;
        const std::string reason = pending_reason_;
        FlushDone done = std::move(pending_done_);
        pending_reason_.clear();
        pending_done_ = nullptr;
        requestFlush(reason, std::move(done));
    }
}

inline void WebLibraryStore::tick() {
    using namespace detail;
    if (state_ == CacheState::Closed || state_ == CacheState::Disabled || state_ == CacheState::Refused) return;
    const std::uint64_t now = nowMs();
    if (root_pending_ && !flushing_ && state_ == CacheState::Ready) {
        // A fresh store created its durable root id in this mount; publish it
        // (generation 0 -> 1) so a boot-only session does not regenerate it on
        // the next reload.
        root_pending_ = false;
        requestFlush("root", {});
        return;
    }
    if (flushing_) {
        if (options_.flush_timeout_ms && flush_started_ms_ && now - flush_started_ms_ > options_.flush_timeout_ms) {
            // "Transport timeout does not imply failure or cancellation": report
            // unknown, never saved, and keep the store usable. A late completion
            // is accepted by completeFromJs() as the truth it is.
            ++timeout_count_;
            flushing_ = false;
            flush_started_ms_ = 0;
            retry_after_ms_ = now + 5000;  // no automatic retry storm
            // The mount is still valid; only this commit's outcome is unknown.
            state_ = state_before_flush_;
            report_.state = state_;
            FlushReceipt receipt;
            receipt.state = ReceiptState::Unknown;
            receipt.changed = false;
            receipt.before_generation = report_.generation;
            receipt.after_generation = report_.generation;
            receipt.reason = flush_reason_;
            receipt.error = {StoreErrorCode::TimedOut, "the IndexedDB commit did not complete in time"};
            last_receipt_ = receipt;
            FlushDone cb = std::move(flush_done_);
            flush_done_ = nullptr;
            if (cb) cb(receipt);
            jsPublishReceipt(toJson()["lastReceipt"].dump());
            if (pending_) {
                pending_ = false;
                const std::string reason = pending_reason_;
                FlushDone done = std::move(pending_done_);
                pending_reason_.clear();
                pending_done_ = nullptr;
                requestFlush(reason, std::move(done));
            }
        }
        return;
    }
    if (!options_.auto_flush) return;
    if (now < retry_after_ms_) return;
    const std::string current = fingerprint();
    if (current == persisted_fingerprint_) {
        last_seen_fingerprint_ = current;
        last_change_ms_ = 0;
        return;
    }
    if (current != last_seen_fingerprint_) {
        // Something was written: restart the quiet window.
        last_seen_fingerprint_ = current;
        last_change_ms_ = now;
        return;
    }
    if (options_.debounce_ms && now - last_change_ms_ < options_.debounce_ms) return;
    last_change_ms_ = 0;
    requestFlush("auto", {});  // startFlush re-reads the fingerprint
}

inline void WebLibraryStore::close() {
    if (state_ == CacheState::Closed) return;
    if (flushing_) {
        FlushReceipt receipt;
        receipt.state = ReceiptState::Unknown;
        receipt.reason = flush_reason_;
        receipt.error = {StoreErrorCode::Interrupted, "the store was closed while a commit was in flight"};
        last_receipt_ = receipt;
    }
    flushing_ = false;
    state_ = CacheState::Closed;
    report_.state = state_;
}

inline Json WebLibraryStore::receiptJson(const FlushReceipt& r) {
    Json receipt = Json::object();
    receipt.set("state", receiptStateName(r.state));
    receipt.set("saved", r.saved());
    receipt.set("changed", r.changed);
    receipt.set("beforeGeneration", (double)r.before_generation);
    receipt.set("afterGeneration", (double)r.after_generation);
    receipt.set("generation", (double)r.after_generation);
    receipt.set("files", (double)r.files);
    receipt.set("bytes", (double)r.bytes);
    receipt.set("digest", r.digest);
    receipt.set("digestAlgo", r.digest_algo);
    receipt.set("reason", r.reason);
    receipt.set("durationMs", (double)r.duration_ms);
    if (!r.error.ok()) {
        Json error = Json::object();
        error.set("code", storeErrorCodeName(r.error.code));
        error.set("detail", r.error.detail);
        receipt.set("error", error);
    }
    return receipt;
}

inline Json WebLibraryStore::toJson() const {
    Json out = Json::object();
    Json storage = Json::object();
    storage.set("state", cacheStateName(state_));
    storage.set("ready", ready());
    storage.set("dataRoot", report_.data_dir);
    storage.set("root", report_.root);
    storage.set("pageRoot", report_.page_root);
    storage.set("rootId", report_.root_id);
    storage.set("persistence", report_.persistence);
    storage.set("generation", (double)report_.generation);
    storage.set("digest", report_.digest);
    storage.set("digestAlgo", report_.digest_algo);
    storage.set("files", (double)report_.files);
    storage.set("bytes", (double)report_.bytes);
    storage.set("mountMs", (double)report_.mount_ms);
    storage.set("flushing", flushing_);
    storage.set("flushCount", (double)flush_count_);
    storage.set("failureCount", (double)failure_count_);
    storage.set("timeoutCount", (double)timeout_count_);
    storage.set("lateCompletions", (double)late_completions_);
    storage.set("autoFlush", options_.auto_flush);
    if (!report_.error.ok()) {
        Json error = Json::object();
        error.set("code", storeErrorCodeName(report_.error.code));
        error.set("detail", report_.error.detail);
        storage.set("error", error);
    }
    if (last_receipt_) storage.set("lastReceipt", receiptJson(*last_receipt_));
    out.set("storage", storage);
    return out;
}

}  // namespace web
}  // namespace pv
