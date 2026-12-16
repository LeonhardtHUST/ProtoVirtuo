// ProtoVirtuo — the browser build and the embeddable viewer.
//
// The same app compiles to WebAssembly (Emscripten). On the web site it runs as
// a full editor (/app/) and as a read-only viewer for <iframe> embeds (/embed/).
// A design travels inside the link itself: its compact JSON is deflated and
// base64url-encoded into "#d=…", so embedding needs no server or upload.
#include <algorithm>
#include <cstdio>
#include <functional>
#include <cstdlib>
#include <cstring>

#include "app.h"
#include "appdata.h"
#include "i18n.h"
#include "logo.h"
#include "partmodels.h"
// The Web durable-library adapter. CMakeLists.txt compiles a fixed source list
// and is outside this task's lease, so the adapter is header-only and its TU
// slot is included here; see src/storage/web_storage.cpp for the one-line
// build-system handoff that makes this include unnecessary.
#include "storage/web_storage.cpp"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace {

constexpr const char* kWebBase = "https://leonhardthust.github.io/designElectronics/";

// ---------------------------------------------------------------------------
// Minimal raw-DEFLATE encoder (RFC 1951): LZ77 with a hash chain and the fixed
// Huffman code. Plenty for JSON (typically 5–8× smaller); browsers decode it
// with DecompressionStream("deflate-raw").
// ---------------------------------------------------------------------------
class BitWriter {
public:
    std::string out;
    void bits(uint32_t v, int n) {  // LSB first
        acc_ |= v << cnt_;
        cnt_ += n;
        while (cnt_ >= 8) { out += (char)(acc_ & 0xFF); acc_ >>= 8; cnt_ -= 8; }
    }
    void huff(uint32_t code, int len) {  // Huffman codes are sent MSB first
        uint32_t r = 0;
        for (int i = 0; i < len; i++) r |= ((code >> i) & 1u) << (len - 1 - i);
        bits(r, len);
    }
    void flush() { if (cnt_) { out += (char)(acc_ & 0xFF); acc_ = 0; cnt_ = 0; } }

private:
    uint32_t acc_ = 0;
    int cnt_ = 0;
};

void putLiteral(BitWriter& w, int c) {
    if (c < 144) w.huff(0x30 + c, 8);
    else if (c < 256) w.huff(0x190 + (c - 144), 9);
    else if (c < 280) w.huff(c - 256, 7);
    else w.huff(0xC0 + (c - 280), 8);
}

void putMatch(BitWriter& w, int len, int dist) {
    static const int lbase[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const int lext[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const int dbase[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const int dext[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    int li = 28;
    while (li > 0 && lbase[li] > len) li--;
    putLiteral(w, 257 + li);
    if (lext[li]) w.bits((uint32_t)(len - lbase[li]), lext[li]);
    int di = 29;
    while (di > 0 && dbase[di] > dist) di--;
    w.huff((uint32_t)di, 5);
    if (dext[di]) w.bits((uint32_t)(dist - dbase[di]), dext[di]);
}

std::string deflateRaw(const std::string& in) {
    BitWriter w;
    w.bits(1, 1);  // final block
    w.bits(1, 2);  // fixed Huffman
    const int kWindow = 32768, kHash = 1 << 15, kMaxChain = 64;
    std::vector<int> head(kHash, -1), prev(in.size(), -1);
    auto hash = [&](size_t i) { return ((uint8_t)in[i] << 10 ^ (uint8_t)in[i + 1] << 5 ^ (uint8_t)in[i + 2]) & (kHash - 1); };
    size_t i = 0, n = in.size();
    auto insert = [&](size_t k) { if (k + 2 < n) { int h = hash(k); prev[k] = head[h]; head[h] = (int)k; } };
    while (i < n) {
        int bestLen = 0, bestDist = 0;
        if (i + 2 < n) {
            int cand = head[hash(i)];
            for (int chain = 0; cand >= 0 && chain < kMaxChain && (int)i - cand <= kWindow; chain++, cand = prev[(size_t)cand]) {
                int l = 0;
                while (l < 258 && i + (size_t)l < n && in[(size_t)cand + (size_t)l] == in[i + (size_t)l]) l++;
                if (l > bestLen) { bestLen = l; bestDist = (int)i - cand; if (l == 258) break; }
            }
        }
        if (bestLen >= 3) {
            putMatch(w, bestLen, bestDist);
            for (int k = 0; k < bestLen; k++) insert(i + (size_t)k);
            i += (size_t)bestLen;
        } else {
            putLiteral(w, (uint8_t)in[i]);
            insert(i);
            i++;
        }
    }
    putLiteral(w, 256);  // end of block
    w.flush();
    return w.out;
}

std::string base64url(const std::string& data) {
    std::string b = github::base64Encode(data);
    for (auto& c : b) c = c == '+' ? '-' : c == '/' ? '_' : c;
    while (!b.empty() && b.back() == '=') b.pop_back();
    return b;
}

App* g_webApp = nullptr;

// The browser's durable library (IndexedDB through docs/app/loader.js). Only the
// Web build opens it: the native targets keep pv::LibraryStore behind
// PV_NATIVE_STORAGE, and this adapter refuses to run without Emscripten.
std::unique_ptr<pv::web::WebLibraryStore> g_webStore;

std::string webDataDir() {
#ifdef __EMSCRIPTEN__
    std::string path = appdata::prefRoot();
    if (path.empty()) return std::string();
    while (path.size() > 1 && path.back() == '/') path.pop_back();
    return path;
#else
    return std::string();
#endif
}

void collectDurableFiles(const std::string& root, const std::string& relative, Json& out) {
    for (const auto& entry : pv::web::detail::readDir(relative.empty() ? root : pv::web::detail::joinPath(root, relative))) {
        const std::string child = relative.empty() ? entry.name : relative + "/" + entry.name;
        if (entry.directory) {
            collectDurableFiles(root, child, out);
            continue;
        }
        Json file = Json::object();
        file.set("path", child);
        file.set("size", (double)entry.size);
        out.push(file);
    }
}

// Storage + library + app state in one JSON document: the loader handshake and
// the headless tests read exactly this, so there is no second source of truth.
Json webStateJson() {
    Json out = Json::object();
    App* app = g_webApp;
    Json storage = Json::object();
    Json library = Json::object();
    storage.set("state", "disabled");
    storage.set("ready", false);
    if (g_webStore) {
        Json store = g_webStore->toJson();
        storage = store["storage"];
        library.set("rootId", g_webStore->report().root_id);
        library.set("root", g_webStore->report().root);
        Json files = Json::array();
        if (!g_webStore->report().data_dir.empty())
            collectDurableFiles(g_webStore->report().data_dir, std::string(), files);
        library.set("files", files);
    }
    Json parts = Json::array();
    for (const auto& entry : customPartEntries()) {
        Json part = Json::object();
        part.set("type", entry.type);
        part.set("title", entry.title);
        part.set("category", entry.category);
        const std::string path = partModelPathFor(entry.type);
        if (!path.empty()) part.set("path", path);
        parts.push(part);
    }
    library.set("parts", parts);
    out.set("storage", storage);
    out.set("library", library);
    Json appJson = Json::object();
    appJson.set("present", app != nullptr);
    if (app) {
        appJson.set("embedMode", app->embedMode);
        appJson.set("readOnly", app->readOnly);
        appJson.set("startScreen", app->startScreen);
        appJson.set("startupCompleted", app->startupCompleted);
        appJson.set("autosaveAvailable", app->autosaveAvailable);
        appJson.set("title", app->doc.title);
        appJson.set("filePath", app->filePath);
        appJson.set("view", app->view);
        appJson.set("parts", (double)app->doc.parts.size());
        appJson.set("wires", (double)app->doc.wires.size());
        appJson.set("specs", (double)app->doc.specs.size());
        appJson.set("scanCases", app->specStress.corners);
        appJson.set("revision", (double)app->doc.revision);
        appJson.set("savedRevision", (double)app->savedRevision);
        appJson.set("dirty", app->dirty());
    }
    out.set("app", appJson);
    return out;
}

// Strings handed to JavaScript must stay alive while the page copies them.
std::string g_stateJsonBuffer;

// One flush request, with a receipt callback that only ever claims what the
// IndexedDB commit confirmed. Failures are logged and surfaced as a toast on the
// next frame (the callback runs inside a browser task, not inside a frame).
void webStorageFlush(const std::string& reason) {
#ifdef __EMSCRIPTEN__
    if (!g_webStore) return;
    App* app = g_webApp;
    g_webStore->requestFlush(reason, [app](const pv::web::FlushReceipt& receipt) {
        if (receipt.saved()) {
            SDL_Log("web library: %s receipt=%s generation=%llu",
                    receipt.reason.empty() ? "flush" : receipt.reason.c_str(),
                    pv::web::receiptStateName(receipt.state),
                    static_cast<unsigned long long>(receipt.after_generation));
            return;
        }
        const std::string message = std::string("Library not saved: ") +
                                    pv::web::storeErrorCodeName(receipt.error.code) + " — " +
                                    receipt.error.detail;
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", message.c_str());
        if (!app) return;
        app->runOnMain([app, message]() { app->ui.toast(message, 8); });
    });
#else
    (void)reason;
#endif
}

}  // namespace

// Pack the design into a link fragment: "#d=<deflate+base64url of the compact JSON>".
std::string App::shareFragment() {
    doc.syncWireEnds();
    return "d=" + base64url(deflateRaw(doc.compactJson()));
}

// ---------------------------------------------------------------------------
// Viewer bar (embed mode)
// ---------------------------------------------------------------------------
void App::drawEmbedBar() {
    float s = ui.s;
    auto& th = ui.th;
    Rect r = rTop;
    g.fillRect(r, th.panel2);
    g.fillRect({r.x, r.b() - std::max(1.f, s), r.w, std::max(1.f, s)}, th.border);
    float x = r.x + 8 * s, h = 32 * s, y = r.center().y - h / 2;
    bool narrow = r.w / s < 640;
    // logo (links to the project site)
    Rect logo(x, y, h, h);
    drawLogo(g, logo.inset(2 * s));
    if (ui.button("emb-logo", logo, "", BTN_FLAT)) SDL_OpenURL(kWebBase);
    ui.tooltip(logo, tr("web.made_with"));
    x += h + 8 * s;
    // right side, right to left: open in editor, simulate, fit
    float rx = r.r() - 8 * s;
    std::string openLabel = tr(narrow ? "web.open_short" : "web.open_editor");
    float ow = g.textWidth(openLabel, 13.5f * s) + 24 * s;
    rx -= ow;
    if (ui.button("emb-open", Rect(rx, y, ow, h), openLabel, BTN_NORMAL)) SDL_OpenURL(editorUrl.empty() ? kWebBase : editorUrl.c_str());
    ui.tooltip(Rect(rx, y, ow, h), tr("web.open_tip"));
    rx -= 6 * s;
    float sw = narrow ? h : g.textWidth(tr("tb.simulate"), 13.5f * s) + 30 * s;
    rx -= sw;
    Rect simR(rx, y, sw, h);
    if (ui.button("emb-sim", simR, "", simOn ? BTN_PRIMARY : BTN_NORMAL)) toggleSim();
    uint32_t simCol = simOn ? rgba(255, 255, 255) : th.text;
    if (narrow) ui.drawIcon(simOn ? "stop" : "play", simR.inset(7 * s), simCol);
    else g.text(simR.center(), tr(simOn ? "tb.stop" : "tb.simulate"), 13.5f * s, simCol, 1);
    ui.tooltip(simR, tr(simOn ? "code.tip.stop" : "tip.simulate"));
    rx -= 6 * s + h;
    if (ui.iconButton("emb-fit", Rect(rx, y, h, h), "fit", "", false, true, tr("tip.fit"))) fitView(view, rCanvas);
    rx -= 10 * s;
    // view tabs: shrink (and drop the title) until they fit
    const char* full[] = {"view.breadboard", "view.schematic", "view.pcb"};
    const char* mid[] = {"tab.bread", "tab.schem", "view.pcb"};
    const char* tiny[] = {"tab.bb", "tab.sch", "view.pcb"};
    float avail = rx - x;
    float tabW = 96 * s;
    const char** labels = full;
    const int tabs = doc.multiView ? NUM_VIEWS : 1;
    bool showTitle = avail >= tabs * tabW + 150 * s;
    if (!showTitle && avail < tabs * tabW) { tabW = 60 * s; labels = mid; }
    if (avail < tabs * tabW) { tabW = std::max(36 * s, avail / tabs); labels = tiny; }
    float tx = showTitle ? std::clamp(r.center().x - tabs * tabW / 2, x + 150 * s, rx - tabs * tabW) : x;
    if (showTitle) {
        std::string t = doc.title;
        float maxW = tx - x - 12 * s;
        t = g.ellipsize(t, 14 * s, maxW);
        g.text({x, r.center().y}, t, 14 * s, th.text, 0);
    }
    Rect seg(tx, y, tabs * tabW, h);
    g.fillRoundRect(seg, 8 * s, th.border);
    for (int v = 0; v < tabs; v++) {
        Rect b(tx + (float)v * tabW + 2 * s, y + 2 * s, tabW - 4 * s, h - 4 * s);
        if (ui.button(std::string("emb-v") + std::to_string(v), b, tr(labels[v]), BTN_TAB, view == v)) setView(v);
    }
}

void App::handleViewerKeys() {
    for (auto k : in.keys) {
        switch (k) {
            case SDLK_1: setView(BB); break;
            case SDLK_2: setView(SCH); break;
            case SDLK_3: setView(PCB); break;
            case SDLK_EQUALS: case SDLK_PLUS: case SDLK_KP_PLUS: zoomAt(1.25f, rCanvas.center()); break;
            case SDLK_MINUS: case SDLK_KP_MINUS: zoomAt(0.8f, rCanvas.center()); break;
            case SDLK_0: fitView(view, rCanvas); break;
            case SDLK_SPACE: toggleSim(); break;
            default: break;
        }
    }
}

// ---------------------------------------------------------------------------
// Share ▸ Embed in a website
// ---------------------------------------------------------------------------
void App::openEmbedSheet() {
    static int embedView = -1;
    static bool embedSim = false;
    static std::string embedW = "800", embedH = "500";
    embedView = view;
    ui.openSheet("embed", tr("web.embed_title"), 640, 560, [this](Rect body) {
        float s = ui.s;
        auto& th = ui.th;
        float y = body.y;
        std::string frag = shareFragment();
        const char* vk[] = {"breadboard", "schematic", "pcb"};
        std::string opts = frag + "&view=" + vk[embedView] + (embedSim ? "&sim=1" : "");
        std::string embedUrl = std::string(kWebBase) + "embed/#" + opts;
        std::string editorLink = std::string(kWebBase) + "app/#" + frag;
        std::string code = "<iframe src=\"" + embedUrl + "\" width=\"" + embedW + "\" height=\"" + embedH +
                           "\" style=\"border:1px solid #ddd;border-radius:8px\" loading=\"lazy\" allowfullscreen "
                           "title=\"" + doc.title + " — ProtoVirtuo\"></iframe>";

        float h = ui.wrappedText(Rect(body.x, y, body.w, 0), tr("web.embed_body"), th.textDim, 13.5f * s);
        y += h + 12 * s;
        // options
        g.text({body.x, y + 15 * s}, tr("web.start_in"), 13 * s, th.textDim, 0);
        const char* names[] = {"view.breadboard", "view.schematic", "view.pcb"};
        float bx = body.x + 70 * s;
        for (int v = 0; v < (doc.multiView ? NUM_VIEWS : 1); v++) {
            float bw = g.textWidth(tr(names[v]), 13 * s) + 24 * s;
            if (ui.button(std::string("emb-sv") + std::to_string(v), Rect(bx, y, bw, 30 * s), tr(names[v]), BTN_CHIP, embedView == v)) embedView = v;
            bx += bw + 6 * s;
        }
        ui.checkbox("emb-sim-start", Rect(bx + 10 * s, y, body.r() - bx - 10 * s, 30 * s), tr("web.simulating"), embedSim);
        y += 42 * s;
        g.text({body.x, y + 15 * s}, tr("web.size"), 13 * s, th.textDim, 0);
        ui.textField("emb-w", Rect(body.x + 70 * s, y, 80 * s, 30 * s), embedW, "800", true);
        g.text({body.x + 158 * s, y + 15 * s}, "×", 14 * s, th.textDim, 0);
        ui.textField("emb-h", Rect(body.x + 176 * s, y, 80 * s, 30 * s), embedH, "500", true);
        g.text({body.x + 266 * s, y + 15 * s}, tr("web.pixels"), 13 * s, th.textDim, 0);
        y += 44 * s;
        // the code
        Rect box(body.x, y, body.w, std::max(80 * s, body.b() - y - 110 * s));
        g.fillRoundRect(box, 8 * s, rgba(15, 23, 41));
        std::string shown = code.size() > 900 ? code.substr(0, 420) + " … " + code.substr(code.size() - 220) : code;
        float oy = ui.beginScroll("emb-code", box.inset(10 * s), ui.wrappedText(Rect(0, 0, box.w - 20 * s, 0), shown, 0, 12 * s, false));
        ui.wrappedText(Rect(box.x + 10 * s, box.y + 10 * s + oy, box.w - 20 * s, 0), shown, rgba(220, 230, 255), 12 * s);
        ui.endScroll();
        y = box.b() + 8 * s;
        g.text({body.x, y + 8 * s}, trf("web.link_size", {num((double)embedUrl.size() / 1024.0, 1)}), 12 * s, embedUrl.size() > 60000 ? th.danger : th.textDim, 0);
        // actions
        float by = body.b() - 38 * s;
        float x = body.r();
        auto btn = [&](const std::string& id, const std::string& label, bool primary, std::function<void()> fn) {
            float w = g.textWidth(label, 14 * s) + 30 * s;
            x -= w;
            if (ui.button(id, Rect(x, by, w, 38 * s), label, primary ? BTN_PRIMARY : BTN_NORMAL)) fn();
            x -= 8 * s;
        };
        btn("emb-copy", tr("web.copy_embed"), true, [this, code]() {
            SDL_SetClipboardText(code.c_str());
            ui.toast(tr("toast.embed_copied"));
        });
        btn("emb-preview", tr("web.preview"), false, [embedUrl]() { SDL_OpenURL(embedUrl.c_str()); });
        btn("emb-link", tr("web.copy_editor_link"), false, [this, editorLink]() {
            SDL_SetClipboardText(editorLink.c_str());
            ui.toast(tr("toast.link_copied"));
        });
    });
}

// ---------------------------------------------------------------------------
// Browser glue: downloads instead of save dialogs, <input type=file> for open
// ---------------------------------------------------------------------------
#ifdef __EMSCRIPTEN__
EM_JS(void, de_js_download, (const char* path, const char* name), {
    const data = FS.readFile(UTF8ToString(path));
    const blob = new Blob([data], { type: 'application/octet-stream' });
    const a = document.createElement('a');
    a.href = URL.createObjectURL(blob);
    a.download = UTF8ToString(name);
    document.body.appendChild(a);
    a.click();
    a.remove();
    setTimeout(() => URL.revokeObjectURL(a.href), 10000);
});

EM_JS(void, de_js_pick_file, (const char* accept), {
    const input = document.createElement('input');
    input.type = 'file';
    input.accept = UTF8ToString(accept);
    input.onchange = async () => {
        const f = input.files && input.files[0];
        if (!f) return;
        const buf = new Uint8Array(await f.arrayBuffer());
        const path = '/tmp/' + f.name.split('/').join('_').split(String.fromCharCode(92)).join('_');
        try { FS.mkdir('/tmp'); } catch (e) {}
        FS.writeFile(path, buf);
        Module.ccall('de_web_opened', null, ['string'], [path]);
    };
    input.click();
});

// Same picker, for a picture: the file lands in the virtual FS and the app imports it as
// an image annotation instead of opening it as a design.
EM_JS(void, de_js_pick_image, (const char* accept), {
    const input = document.createElement('input');
    input.type = 'file';
    input.accept = UTF8ToString(accept);
    input.onchange = async () => {
        const f = input.files && input.files[0];
        if (!f) return;
        const buf = new Uint8Array(await f.arrayBuffer());
        const path = '/tmp/' + f.name.split('/').join('_').split(String.fromCharCode(92)).join('_');
        try { FS.mkdir('/tmp'); } catch (e) {}
        FS.writeFile(path, buf);
        Module.ccall('de_web_opened_image', null, ['string'], [path]);
    };
    input.click();
});

// Text fields: while one is being edited, a real <input>/<textarea> sits over it, so phones get
// their keyboard, cursor handles and cut/copy/paste. Coordinates come in canvas pixels.
EM_JS_DEPS(de_edit, "$stringToNewUTF8");
EM_JS(void, de_js_edit_init, (), {
    if (Module.deEdit) return;
    const canvas = Module.canvas;
    const st = { action: 0, active: null, fields: [], pending: 0 };
    Module.deEdit = st;
    const mk = (tag) => {
        const el = document.createElement(tag);
        for (const a of ['autocomplete', 'autocorrect', 'autocapitalize']) el.setAttribute(a, 'off');
        el.spellcheck = false;
        Object.assign(el.style, { position: 'fixed', display: 'none', zIndex: 10, margin: 0, padding: 0, border: 0, outline: 'none',
            background: 'transparent', resize: 'none', boxSizing: 'border-box', overflow: 'hidden',
            fontFamily: '"Sarasa Gothic SC", "Noto Sans SC", "Microsoft YaHei", "PingFang SC", -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif' });
        // keys belong to the field, not to the app's shortcuts
        el.addEventListener('keydown', e => {
            e.stopPropagation();
            if (e.key === 'Enter' && !(tag === 'textarea' && e.shiftKey)) { e.preventDefault(); st.action = 1; }
            else if (e.key === 'Escape') { e.preventDefault(); st.action = 2; }
        });
        for (const t of ['keyup', 'keypress', 'pointerdown', 'pointerup', 'touchstart', 'touchend', 'mousedown', 'mouseup', 'wheel'])
            el.addEventListener(t, e => e.stopPropagation());
        el.addEventListener('blur', () => { if (st.active === el) st.action = 3; });
        document.body.appendChild(el);
        return el;
    };
    st.input = mk('input');
    st.area = mk('textarea');
    st.show = (el, x, y, w, h, px) => {
        if (el.parentNode !== document.body) document.body.appendChild(el);  // SDL's fill-document mode hides earlier children
        const b = canvas.getBoundingClientRect(), k = b.width / canvas.width;
        Object.assign(el.style, { display: 'block', left: (b.left + x * k) + 'px', top: (b.top + y * k) + 'px', width: (w * k) + 'px',
            height: (h * k) + 'px', fontSize: (px * k) + 'px', lineHeight: el === st.area ? (px * k * 19 / 14) + 'px' : (h * k) + 'px' });
        if (st.active && st.active !== el) st.active.style.display = 'none';
        st.active = el;
    };
    st.hide = () => {
        const el = st.active;
        st.active = null;
        st.action = 0;
        if (el) {
            const had = document.activeElement === el;
            el.style.display = 'none';
            if (had) canvas.focus({ preventScroll: true });  // give the keys back to the app
        }
    };
    // Focus inside the touch handler: iOS only opens the keyboard from a user gesture.
    canvas.addEventListener('touchend', e => {
        const t = e.changedTouches[0];
        if (!t || st.active) return;
        const b = canvas.getBoundingClientRect(), k = canvas.width / b.width;
        const x = (t.clientX - b.left) * k, y = (t.clientY - b.top) * k;
        for (const f of st.fields) {
            if (x < f[0] || y < f[1] || x > f[0] + f[2] || y > f[1] + f[3]) continue;
            const el = f[8] ? st.area : st.input;
            st.show(el, f[4], f[5], f[6], f[7], f[9]);
            el.value = "";
            el.focus();
            // the app takes it over on its next frame; if it doesn't (the tap was a scroll), let go
            clearTimeout(st.pending);
            st.pending = setTimeout(() => { if (st.active === el && !st.owned) st.hide(); }, 400);
            st.owned = false;
            return;
        }
    }, { capture: true, passive: true });
});

EM_JS(void, de_js_edit_begin, (float x, float y, float w, float h, const char* text, int multi, float px, const char* color, int selectAll), {
    const st = Module.deEdit;
    const el = multi ? st.area : st.input;
    st.show(el, x, y, w, h, px);
    st.owned = true;
    el.style.color = UTF8ToString(color);
    el.style.caretColor = UTF8ToString(color);
    el.value = UTF8ToString(text);
    st.action = 0;
    if (document.activeElement !== el) el.focus();
    const n = el.value.length;
    el.setSelectionRange(selectAll ? 0 : n, n);
});
EM_JS(void, de_js_edit_place, (float x, float y, float w, float h, float px), {
    const st = Module.deEdit;
    if (st.active) st.show(st.active, x, y, w, h, px);
});
EM_JS(void, de_js_edit_set, (const char* text), {
    const st = Module.deEdit;
    if (st.active) st.active.value = UTF8ToString(text);
});
EM_JS(char*, de_js_edit_text, (), {
    const st = Module.deEdit;
    return stringToNewUTF8(st.active ? st.active.value : "");
});
EM_JS(int, de_js_edit_action, (), {
    const st = Module.deEdit;
    const a = st.action;
    if (a !== 3) st.action = 0;
    return a;
});
EM_JS(void, de_js_edit_end, (), { Module.deEdit.hide(); });
EM_JS(void, de_js_edit_fields, (const float* d, int n), {
    const st = Module.deEdit;
    st.fields = [];
    for (let i = 0; i < n; i++) st.fields.push(Array.from(HEAPF32.subarray((d >> 2) + i * 10, (d >> 2) + i * 10 + 10)));
});

namespace {
float editPx() { return g_webApp ? 14 * g_webApp->ui.s : 14; }
std::string cssColor(uint32_t c) {
    char b[32];
    snprintf(b, sizeof b, "rgb(%u,%u,%u)", c >> 24, (c >> 16) & 255, (c >> 8) & 255);
    return b;
}
void installNativeEdit(UI& ui) {
    de_js_edit_init();
    ui.native.begin = [](Rect r, const std::string& text, bool multi, float px, bool selectAll) {
        de_js_edit_begin(r.x, r.y, r.w, r.h, text.c_str(), multi, px, cssColor(g_webApp->ui.th.text).c_str(), selectAll ? 1 : 0);
    };
    ui.native.place = [](Rect r) { de_js_edit_place(r.x, r.y, r.w, r.h, editPx()); };
    ui.native.setText = [](const std::string& t) { de_js_edit_set(t.c_str()); };
    ui.native.poll = [](std::string& t) {
        char* p = de_js_edit_text();
        t = p;
        free(p);
        return de_js_edit_action();
    };
    ui.native.end = []() { de_js_edit_end(); };
    ui.native.fields = [](const std::vector<NativeTextEdit::Field>& fs) {
        std::vector<float> d;
        for (auto& f : fs) d.insert(d.end(), {f.hit.x, f.hit.y, f.hit.w, f.hit.h, f.box.x, f.box.y, f.box.w, f.box.h, f.multiline ? 1.f : 0.f, editPx()});
        de_js_edit_fields(d.data(), (int)fs.size());
    };
}
}  // namespace

extern "C" EMSCRIPTEN_KEEPALIVE void de_web_opened(const char* path) {
    if (!g_webApp) return;
    std::string p = path;
    App* app = g_webApp;
    app->runOnMain([app, p]() {
        app->confirmDiscard([app, p]() {
            // Opening a project writes nothing to the library, but importing a
            // .dezpart installs a model under <data>/parts — commit that now
            // instead of waiting for the write detector's quiet period.
            app->loadFile(p);
            webStorageFlush("import");
        });
    });
}

// A picture picked in the browser: imported straight away, no discard prompt (nothing is
// replaced, the design only gains an annotation).
extern "C" EMSCRIPTEN_KEEPALIVE void de_web_opened_image(const char* path) {
    if (!g_webApp) return;
    std::string p = path;
    App* app = g_webApp;
    app->runOnMain([app, p]() { app->insertImageFile(p); });
}

// ---------------------------------------------------------------------------
// Durable-library handshake with docs/app/loader.js
//
// The page owns the platform half (IndexedDB + the virtual FS) and reports the
// mount before main() runs; these entry points are the C++ half:
//   de_web_storage_flush_complete — IndexedDB committed (1) or failed (0)
//   de_web_storage_info           — storage+library+app state as JSON
//   de_web_library_flush          — request a commit; 1 accepted, 0 refused
//   de_web_library_tick           — page timer: write detection + flush timeout
// Nothing here ever turns a failed commit into a saved one.
// ---------------------------------------------------------------------------

extern "C" EMSCRIPTEN_KEEPALIVE void de_web_storage_flush_complete(int ok, const char* result_json) {
    if (!g_webStore) return;
    g_webStore->completeFromJs(ok, result_json ? std::string(result_json) : std::string());
}

extern "C" EMSCRIPTEN_KEEPALIVE const char* de_web_storage_info() {
    g_stateJsonBuffer = webStateJson().dump();
    return g_stateJsonBuffer.c_str();
}

extern "C" EMSCRIPTEN_KEEPALIVE int de_web_library_flush(const char* reason) {
    if (!g_webStore) return 0;
    // A refused store still answers with a typed receipt (never a success), and
    // a request during an in-flight commit is coalesced into one follow-up.
    webStorageFlush(reason && *reason ? std::string(reason) : std::string("manual"));
    return 1;
}

extern "C" EMSCRIPTEN_KEEPALIVE void de_web_library_tick() {
    if (g_webStore) g_webStore->tick();
}
#endif

void webRegisterApp(App* app) {
    g_webApp = app;
#ifdef __EMSCRIPTEN__
    installNativeEdit(app->ui);
    // Called from App::init() after the window exists and before the part
    // library is scanned, so a mounted durable tree is what the app loads.
    // The page populated the virtual FS before main(), so this is a validation
    // of an already-materialised root, not an asynchronous wait.
    if (app->readOnly) {
        SDL_Log("web library: disabled for the read-only viewer");
    } else {
        pv::web::StoreOptions options;
        options.data_dir = webDataDir();
        std::string failure;
        g_webStore = pv::web::WebLibraryStore::open(options, &failure);
        const auto& report = g_webStore->report();
        if (!report.error.ok()) {
            const std::string message = std::string("Library storage unavailable (") +
                                        pv::web::storeErrorCodeName(report.error.code) + "): " +
                                        report.error.detail;
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", message.c_str());
            // ui is not laid out yet: tell the user on the first frame.
            app->runOnMain([app, message]() { app->ui.toast(message, 10); });
        } else {
            SDL_Log("Library startup complete (web, generation %llu, persistence %s)",
                    static_cast<unsigned long long>(report.generation), report.persistence.c_str());
        }
    }
#endif
}

// Save `name` through `write(path)` and hand it to the browser as a download.
void webSaveAndDownload(const std::string& name, const std::function<void(const std::string&)>& write) {
#ifdef __EMSCRIPTEN__
    std::string path = "/tmp/" + name;
    SDL_CreateDirectory("/tmp");
    write(path);
    de_js_download(path.c_str(), name.c_str());
#else
    (void)name; (void)write;
#endif
}

void webPickFile(const char* accept) {
#ifdef __EMSCRIPTEN__
    de_js_pick_file(accept);
#else
    (void)accept;
#endif
}

// Insert ▸ Picture on the web: the browser's own file picker, filtered to pictures.
void webPickImage() {
#ifdef __EMSCRIPTEN__
    de_js_pick_image("image/png,image/jpeg,image/gif,image/bmp,image/webp,image/svg+xml,.png,.jpg,.jpeg,.gif,.bmp,.webp,.svg,.tga");
#else
    (void)0;  // desktop uses SDL_ShowOpenFileDialog (App::insertImageDialog)
#endif
}
