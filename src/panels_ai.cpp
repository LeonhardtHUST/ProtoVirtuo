// ProtoVirtuo — the AI tab: chat with a command-line AI agent (Claude Code,
// Codex, Gemini or a custom command) that builds circuits in the open design.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

#include "app.h"
#include "i18n.h"

void App::drawRightTabs(Rect r, float y) {
    float s = ui.s;
    // Ids are positional: the labels change with the interface language.
    static const char* keys[] = {"tb.parts", "tb.layers", "tb.nets", "tb.ai"};
    int n = agentsSupported() ? 4 : 3;
    Rect group(r.x+12*s,y-4*s,r.w-24*s,30*s);
    g.fillRoundRect(group,9*s,ui.th.panel2);
    float w = (group.w-4*s)/n;
    for (int i=0; i<n; ++i) {
        std::string id = "rtab-"+std::to_string(i);
        Rect tab(group.x+2*s+i*w,group.y+2*s,w,group.h-4*s);
        if (ui.button(id,tab,tr(keys[i]),BTN_TAB,rightTab==i)) rightTab=i;
    }
}

// Transcript layout and selection adapted from designElectronics (MIT, © Nesara Hippla).
namespace {
size_t u8next(const std::string& s, size_t i) {
    if (i >= s.size()) return s.size();
    i++;
    while (i < s.size() && ((unsigned char)s[i] & 0xC0) == 0x80) i++;
    return i;
}

// Greedy word wrap that keeps every byte of `t` (spaces stay on the line they end), so
// selections copy back exactly the original text. Lines after the first are `indent` narrower.
std::vector<std::pair<size_t, size_t>> wrapRanges(Gfx& g, const std::string& t, float px, float width, FontFace face, float indent) {
    std::vector<std::pair<size_t, size_t>> out;
    size_t n = t.size(), ls = 0;
    if (n == 0) { out.push_back({0, 0}); return out; }
    while (ls < n) {
        float w = out.empty() ? width : width - indent;
        size_t end = ls, j = ls;
        while (j < n) {
            size_t k = j;
            while (k < n && t[k] == ' ') k++;
            while (k < n && t[k] != ' ' && k - ls < 1024) k++;
            while (k < n && ((unsigned char)t[k] & 0xC0) == 0x80) ++k;
            if (k == j) break;  // bounded chunk of zero-width characters
            if (g.textWidth(t.substr(ls, k - ls), px, face) <= w) { end = j = k; continue; }
            if (end > ls) break;
            // one word longer than the line (a URL, a hex dump…): binary-search the longest piece that fits
            size_t lo = u8next(t, ls), hi = k;
            while (lo < hi) {
                size_t mid = (lo + hi + 1) / 2;
                while (mid > lo && mid < t.size() && ((unsigned char)t[mid] & 0xC0) == 0x80) mid--;
                if (mid <= lo) { size_t nx = u8next(t, lo); if (nx > hi || g.textWidth(t.substr(ls, nx - ls), px, face) > w) break; lo = nx; continue; }
                if (g.textWidth(t.substr(ls, mid - ls), px, face) <= w) lo = mid;
                else hi = mid - 1;
            }
            while (lo > ls && lo < t.size() && ((unsigned char)t[lo] & 0xC0) == 0x80) lo--;
            end = std::max(lo, u8next(t, ls));
            break;
        }
        while (end < n && t[end] == ' ') end++;
        out.push_back({ls, end});
        ls = end;
    }
    return out;
}

// Markdown inline cleanup: drop emphasis markers and backticks.
std::string inlineMd(const std::string& line) {
    std::string clean;
    for (size_t i = 0; i < line.size(); i++) {
        if ((line[i] == '*' || line[i] == '_') && i + 1 < line.size() && line[i + 1] == line[i]) { i++; continue; }
        if (line[i] == '`') continue;
        clean += line[i];
    }
    return clean;
}
const char* agentName(const std::string& k) {
    return k == "claude" ? "Claude Code" : k == "codex" ? "Codex" : k == "gemini" ? "Gemini" : tr("ai.agent.custom").c_str();
}
// ---- transcript layout (cached; rebuilt when messages, width or expanded groups change) ----
struct TLine { size_t off, len; float x, y, h, px; FontFace face; uint32_t col; bool onAccent; };
struct TBox { Rect r; uint32_t fill, stroke; float rad; };
struct TItem {
    enum Kind { MSG, TOOLS } kind = MSG;
    Rect r;              // content coordinates
    std::string raw;     // what the copy button copies
    size_t f0 = 0, f1 = 0;  // range in flat (double-click selects it)
    bool user = false;
    // tool group
    size_t group = 0;
    int count = 0, errors = 0;
    bool expandable = false, open = false;
    std::string label;
};
struct TLayout {
    size_t sig = 0;
    std::string flat;    // every selectable character, in reading order
    std::vector<TLine> lines;
    std::vector<TBox> boxes;
    std::vector<TItem> items;
    float total = 0;
};

struct Builder {
    Gfx& g;
    float s, W;
    TLayout& L;
    float y = 0;
    bool blank = false;
    void sep(const char* t) {
        if (!L.flat.empty()) L.flat += blank && std::string(t) == "\n" ? "\n\n" : t;
        blank = false;
    }
    // one paragraph (no newlines); returns the widest line
    float para(const std::string& t, float x, float w, float px, FontFace face, uint32_t col, const char* before, float indent = 0,
               bool center = false, bool onAccent = false) {
        sep(before);
        size_t base = L.flat.size();
        L.flat += t;
        float lh = std::round(px * 1.45f), maxw = 0;
        auto rs = wrapRanges(g, t, px, w, face, indent);
        for (size_t k = 0; k < rs.size(); k++) {
            auto [a, b] = rs[k];
            size_t e = b;
            while (e > a && t[e - 1] == ' ') e--;
            float tw = g.textWidth(t.substr(a, e - a), px, face) + (k ? indent : 0);
            maxw = std::max(maxw, tw);
            float lx = center ? x + (w - tw) / 2 : x + (k ? indent : 0);
            L.lines.push_back({base + a, b - a, lx, y, lh, px, face, col, onAccent});
            y += lh;
        }
        return maxw;
    }
};

// Assistant Markdown → headings, bullets with hanging indent, tables as "a / b", code blocks in mono.
void layoutMarkdown(Builder& B, const std::string& md, float x, float w, const Theme& th) {
    float s = B.s, px = 13.5f * s;
    const char* first = "\n\n";
    auto nextSep = [&]() { const char* r = first; first = "\n"; return r; };
    std::vector<std::string> code;
    bool inCode = false;
    auto flushCode = [&]() {
        B.y += 3 * s;
        size_t box = B.L.boxes.size();
        B.L.boxes.push_back({Rect(x, B.y, w, 0), th.field, th.border, 6 * s});
        B.y += 7 * s;
        for (auto& c : code) {
            std::string t = c;
            for (size_t i = 0; (i = t.find('\t', i)) != std::string::npos;) t.replace(i, 1, "    ");
            B.para(t, x + 9 * s, w - 18 * s, 12 * s, FONT_MONO, th.text, nextSep());
        }
        B.y += 7 * s;
        B.L.boxes[box].r.h = B.y - B.L.boxes[box].r.y;
        B.y += 3 * s;
        code.clear();
    };
    size_t a = 0;
    while (a <= md.size()) {
        size_t e = md.find('\n', a);
        if (e == std::string::npos) e = md.size();
        std::string line = md.substr(a, e - a);
        a = e + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string t = line;
        t.erase(0, std::min(t.size(), t.find_first_not_of(' ')));
        if (t.rfind("```", 0) == 0) {
            if (inCode) flushCode();
            inCode = !inCode;
            continue;
        }
        if (inCode) { code.push_back(line); continue; }
        if (t.empty()) {
            if (!B.L.lines.empty()) { B.y += 6 * s; B.blank = true; }
            continue;
        }
        if (t.find_first_not_of("-*_ ") == std::string::npos && t.size() >= 3) continue;  // horizontal rule
        // tables: drop |---| rules, show rows as "a / b / c"
        if (t[0] == '|') {
            if (t.find_first_not_of("|-: ") == std::string::npos) continue;
            std::string row, cell;
            for (size_t i = 1; i < t.size(); i++) {
                if (t[i] == '|') {
                    size_t b0 = cell.find_first_not_of(' '), b1 = cell.find_last_not_of(' ');
                    if (b0 != std::string::npos) row += (row.empty() ? "" : " / ") + cell.substr(b0, b1 - b0 + 1);
                    cell.clear();
                } else cell += t[i];
            }
            if (row.empty()) continue;
            line = t = row;
        }
        float fpx = px;
        uint32_t col = th.text;
        float indent = 0, lead = 0;
        if (t[0] == '#') {
            size_t h = t.find_first_not_of('#');
            if (h == std::string::npos) continue;
            t = t.substr(h);
            t.erase(0, std::min(t.size(), t.find_first_not_of(' ')));
            fpx = (h <= 2 ? 15.5f : 14.5f) * s;
            if (!B.L.lines.empty()) B.y += 4 * s;
            line = t;
        } else if (t.rfind("> ", 0) == 0) {
            line = t.substr(2);
            col = th.textDim;
        } else {
            size_t ind = line.find_first_not_of(' ');
            lead = std::min<size_t>(ind, 8) * 4 * s;  // nested lists
            std::string body = line.substr(ind);
            if (body.size() > 1 && (body[0] == '-' || body[0] == '*' || body[0] == '+') && body[1] == ' ') {
                line = "•  " + body.substr(2);
                indent = B.g.textWidth("•  ", px);
            } else {
                size_t d = 0;
                while (d < body.size() && std::isdigit((unsigned char)body[d])) d++;
                if (d > 0 && d < 4 && d + 1 < body.size() && (body[d] == '.' || body[d] == ')') && body[d + 1] == ' ') {
                    indent = B.g.textWidth(body.substr(0, d + 2), px);
                    line = body;
                } else line = body;
            }
        }
        B.para(inlineMd(line), x + lead, w - lead, fpx, FONT_UI, col, nextSep(), indent);
    }
    if (inCode && !code.empty()) flushCode();  // still streaming
}

void buildLayout(TLayout& L, Gfx& g, const Theme& th, float s, float W, const std::vector<App::ChatMsg>& msgs, const std::set<size_t>& open) {
    using M = App::ChatMsg;
    L.flat.clear();
    L.lines.clear();
    L.boxes.clear();
    L.items.clear();
    Builder B{g, s, W, L};
    float gap = 10 * s, px = 13.5f * s, padX = 12 * s, padY = 9 * s;
    for (size_t i = 0; i < msgs.size(); i++) {
        const M& m = msgs[i];
        if (i) B.y += gap;
        TItem it;
        float y0 = B.y;
        switch (m.role) {
            case M::R_USER: {
                float bw = std::round(W * 0.85f);
                size_t box = L.boxes.size();
                L.boxes.push_back({Rect(), th.accent, 0, 12 * s});
                size_t l0 = L.lines.size();
                B.y += padY;
                it.f0 = L.flat.size() + (L.flat.empty() ? 0 : 2);
                float maxw = 0;
                size_t a = 0;
                const char* sp = "\n\n";
                while (a <= m.text.size()) {
                    size_t e = m.text.find('\n', a);
                    if (e == std::string::npos) e = m.text.size();
                    maxw = std::max(maxw, B.para(m.text.substr(a, e - a), 0, bw - 2 * padX, px, FONT_UI, th.accentText, sp, 0, false, true));
                    sp = "\n";
                    a = e + 1;
                }
                B.y += padY;
                float rw = std::min(bw, maxw + 2 * padX);
                Rect r(W - rw, y0, rw, B.y - y0);
                for (size_t k = l0; k < L.lines.size(); k++) L.lines[k].x += r.x + padX;
                L.boxes[box].r = r;
                it.r = r;
                it.raw = m.text;
                it.user = true;
                break;
            }
            case M::R_ASSISTANT: {
                size_t box = L.boxes.size();
                L.boxes.push_back({Rect(), th.panel2, 0, 12 * s});
                B.y += padY;
                it.f0 = L.flat.size() + (L.flat.empty() ? 0 : 2);
                layoutMarkdown(B, m.text, padX, W - 2 * padX, th);
                B.y += padY;
                it.r = Rect(0, y0, W, B.y - y0);
                L.boxes[box].r = it.r;
                it.raw = m.text;
                break;
            }
            case M::R_ERROR: {
                size_t box = L.boxes.size();
                L.boxes.push_back({Rect(), withAlpha(th.danger, 28), 0, 10 * s});
                B.y += padY;
                it.f0 = L.flat.size() + (L.flat.empty() ? 0 : 2);
                size_t a = 0;
                const char* sp = "\n\n";
                while (a <= m.text.size()) {
                    size_t e = m.text.find('\n', a);
                    if (e == std::string::npos) e = m.text.size();
                    B.para(m.text.substr(a, e - a), padX, W - 2 * padX, px, FONT_UI, th.danger, sp);
                    sp = "\n";
                    a = e + 1;
                }
                B.y += padY;
                it.r = Rect(0, y0, W, B.y - y0);
                L.boxes[box].r = it.r;
                it.raw = m.text;
                break;
            }
            case M::R_INFO:
                it.f0 = L.flat.size() + (L.flat.empty() ? 0 : 2);
                B.para(m.text, 0, W, 11.5f * s, FONT_UI, th.textDim, "\n\n", 0, true);
                it.r = Rect(0, y0, W, B.y - y0);
                break;
            case M::R_TOOL:
            case M::R_TOOL_ERROR: {
                // consecutive tool calls fold into one row
                size_t j = i;
                it.kind = TItem::TOOLS;
                it.group = i;
                std::string last;
                while (j < msgs.size() && (msgs[j].role == M::R_TOOL || msgs[j].role == M::R_TOOL_ERROR)) {
                    if (msgs[j].role == M::R_TOOL) { it.count++; last = msgs[j].text; }
                    else it.errors++;
                    j++;
                }
                it.expandable = it.count > 1 || it.errors > 0;
                it.open = it.expandable && open.count(i);
                it.label = it.count > 1 ? trf("ai.actions", {std::to_string(it.count)}) : "";
                if (it.errors) it.label += trf("ai.failures", {std::to_string(it.errors)});
                if (!last.empty()) it.label += (it.label.empty() ? "" : " / ") + last;
                B.y += 26 * s;
                it.f0 = L.flat.size();
                if (it.open) {
                    size_t l0 = L.lines.size();
                    float top = B.y;
                    B.y += 2 * s;
                    for (size_t k = i; k < j; k++) {
                        bool err = msgs[k].role == M::R_TOOL_ERROR;
                        B.para(msgs[k].text, 24 * s + (err ? 12 * s : 0), W - 30 * s - (err ? 12 * s : 0), 12 * s, err ? FONT_MONO : FONT_UI,
                               err ? th.danger : th.textDim, k == i ? "\n\n" : "\n");
                    }
                    B.y += 2 * s;
                    if (L.lines.size() > l0) L.boxes.push_back({Rect(12 * s, top, std::max(1.f, 1.5f * s), B.y - top), th.border, 0, 0});
                }
                it.r = Rect(0, y0, W, B.y - y0);
                i = j - 1;
                break;
            }
        }
        it.f1 = L.flat.size();
        L.items.push_back(it);
    }
    L.total = B.y;
}

std::string transcriptText(const std::vector<App::ChatMsg>& msgs, const std::string& who) {
    using M = App::ChatMsg;
    std::string out;
    M::Role prev = M::R_INFO;
    for (size_t i = 0; i < msgs.size(); i++) {
        auto& m = msgs[i];
        bool tool = m.role == M::R_TOOL || m.role == M::R_TOOL_ERROR;
        bool prevTool = i && (prev == M::R_TOOL || prev == M::R_TOOL_ERROR);
        if (i) out += tool && prevTool ? "\n" : "\n\n";
        switch (m.role) {
            case M::R_USER: out += tr("ai.you") + "  " + m.text; break;
            case M::R_ASSISTANT: out += who + ": " + m.text; break;
            case M::R_TOOL: out += "  > " + m.text; break;
            case M::R_TOOL_ERROR: out += "  ! " + m.text; break;
            case M::R_ERROR: out += tr("ai.error") + "  " + m.text; break;
            case M::R_INFO: out += "(" + m.text + ")"; break;
        }
        prev = m.role;
    }
    return out;
}
}  // namespace

struct App::ChatLayout : TLayout {};

void App::drawAIPanel(Rect r) {
    float s = ui.s;
    auto& th = ui.th;
    g.fillRect(r, th.panel);
    g.fillRect({r.x, r.y, std::max(1.f, s), r.h}, th.border);
    float pad = 10 * s;
    float y = r.y + pad;
    if (compact) {
        g.text({r.x + pad + 2 * s, y + 11 * s}, tr("ai.title"), 16 * s, th.text, 0);
        if (ui.iconButton("closeai", Rect(r.r() - 40 * s, y - 4 * s, 32 * s, 32 * s), "close", "")) drawerAI = false;
    } else drawRightTabs(r, y);
    y += 32 * s;
    float x = r.x + pad, w = r.w - 2 * pad;

    if (!agentsSupported()) {
        ui.wrappedText(Rect(x, y, w, 0), tr("ai.unsupported"), th.textDim, 13.5f * s);
        return;
    }

    // ---- chat / MCP mode switch ----
    {
        Rect group(x, y - 4 * s, w, 30 * s);
        g.fillRoundRect(group, 9 * s, th.panel2);
        float half = (group.w - 4 * s) / 2;
        for (int i = 0; i < 2; i++) {
            Rect tab(group.x + 2 * s + i * half, group.y + 2 * s, half, group.h - 4 * s);
            bool on = aiMcpTab == (i == 1);
            if (ui.button(i == 0 ? "ai-mode-chat" : "ai-mode-mcp", tab, tr(i == 0 ? "ai.tab.chat" : "ai.tab.mcp"), BTN_TAB, on))
                aiMcpTab = i == 1;
        }
    }
    y += 34 * s;

    if (!agent) detectAgents();
    bool running = false, detected = false;
    std::map<std::string, std::string> paths;
    std::vector<ChatMsg> msgs = agentMessages(running, detected, paths);
    bool ready = agentKind == "custom" ? !agentCustomCommand.empty() : paths.count(agentKind) > 0;
    if (aiMcpTab) {
        drawAIPMcpPanel(Rect(x, y, w, std::max(80 * s, r.b() - pad - y)), ready, running);
        return;
    }
    // the agent just finished and changed the design: show everything it built
    if (agentWasRunning && !running && agentStartRev != doc.revision) for (auto& c : cam) c.valid = false;
    if (running && !agentWasRunning) agentStartRev = doc.revision;
    agentWasRunning = running;
    if (!detected) detectAgents();

    // ---- agent picker ----
    float cx = x;
    for (const char* k : {"claude", "codex", "gemini", "custom"}) {
        bool found = std::string(k) == "custom" || paths.count(k);
        std::string label = agentName(k);
        float bw = g.textWidth(label, 12.5f * s) + 18 * s;
        if (cx + bw > x + w) break;
        if (ui.button(std::string("ai-k-") + k, Rect(cx, y, bw, 26 * s), label, BTN_CHIP, agentKind == k, !running)) agentKind = k;
        if (!found && detected) ui.tooltip(Rect(cx, y, bw, 26 * s), trf("ai.tip.not_installed", {agentName(k)}));
        cx += bw + 4 * s;
    }
    y += 34 * s;

    updateSpecResults();
    int pass = 0;
    for (const auto& result : specRes) if (result.pass && !result.error) ++pass;
    auto specLabel = doc.specs.empty() ? tr("spec.title") :
        specRes.size() != doc.specs.size() ? tr("spec.wait") :
        trf("ai.specs.title", {std::to_string(pass), std::to_string(doc.specs.size())});
    if (ui.button("ai-specs", {x, y, w, 27*s}, specLabel, BTN_NORMAL, false, !readOnly)) openSpecSheet();
    y += 34*s;

    // ---- setup notes when the chosen agent is missing ----
    if (agentKind == "custom") {
        g.text({x, y + 8 * s}, tr("ai.custom_label"), 12 * s, th.textDim, 0);
        ui.textField("ai-custom", Rect(x, y + 18 * s, w, 30 * s), agentCustomCommand, tr("ai.custom_placeholder"), true);
        y += 56 * s;
    } else if (detected && !ready) {
        const std::string& how = tr(agentKind == "claude" ? "ai.missing.claude" : agentKind == "codex" ? "ai.missing.codex" : "ai.missing.gemini");
        float h = ui.wrappedText(Rect(x, y, w, 0), how, th.text, 13 * s);
        y += h + 8 * s;
        if (ui.button("ai-check", Rect(x, y, 110 * s, 30 * s), tr("ai.check_again"))) { agent.reset(); detectAgents(); }
        if (agentKind == "claude" && ui.button("ai-guide", Rect(x + 118 * s, y, 130 * s, 30 * s), tr("ai.install_guide"), BTN_FLAT))
            SDL_OpenURL("https://docs.claude.com/en/docs/claude-code/setup");
        y += 42 * s;
    } else if (!detected) {
        g.text({x, y + 8 * s}, tr("ai.detecting"), 12.5f * s, th.textDim, 0);
        y += 24 * s;
    }

    // ---- layout of the bottom: input grows with its text (2–8 lines) ----
    float sendW = 64 * s, sendH = 30 * s, lineH = 19 * s;
    int inLines = (int)wrapText(g, agentInput, 14 * s, w - 20 * s - sendW - 4 * s).size();
    float inputH = (float)std::clamp(inLines, 2, std::clamp(int((r.b()-y-120*s)/lineH), 2, 8)) * lineH + 18 * s;
    float footH = 24 * s;
    Rect list(x, y, w, std::max(60 * s, r.b() - pad - footH - 6 * s - inputH - 8 * s - y));

    // ---- transcript ----
    g.fillRoundRect(list, 10 * s, th.field);
    g.strokeRoundRect(list, 10 * s, std::max(1.f, s), withAlpha(th.border, 160));
    Rect inner = list.inset(10 * s);
    inner.w -= 4 * s;  // room for the scrollbar
    aiListRect = list;
    if (!chatLayout) chatLayout = std::make_shared<ChatLayout>();
    TLayout& L = *chatLayout;
    {
        size_t sig = std::hash<float>{}(inner.w) ^ (std::hash<float>{}(s) << 1) ^ (msgs.size() * 0x9E3779B97F4A7C15ull);
        sig ^= std::hash<std::string>{}(i18n::lang());
        for (const auto& m : msgs) sig = sig * 31 + std::hash<std::string>{}(m.text) + (size_t)m.role;
        for (size_t k : aiToolOpen) sig = sig * 131 + k + 1;
        if (sig != L.sig) {
            buildLayout(L, g, th, s, inner.w, msgs, aiToolOpen);
            L.sig = sig;
        }
    }
    float total = L.total + (running ? 34 * s : 0);
    size_t& selA = aiSelA;
    size_t& selB = aiSelB;
    selA = std::min(selA, L.flat.size());
    selB = std::min(selB, L.flat.size());
    if (aiSelAllReq) { selA = 0; selB = L.flat.size(); aiSelAllReq = false; }

    if (msgs.empty()) {
        float h = ui.wrappedText(Rect(inner.x, inner.y, inner.w, 0), trf("ai.empty_intro", {agentName(agentKind)}), th.textDim, 13 * s);
        float sy = inner.y + h + 12 * s;
        // Shown translated; the agent still receives the English prompt, which is
        // what the tool descriptions and examples in the docs are written against.
        const char* ideaKeys[] = {"ai.idea.1", "ai.idea.2", "ai.idea.3", "ai.idea.4", "ai.idea.5"};
        const char* ideaPrompts[] = {"Blink a red LED with an ESP32", "A 555 timer that flashes an LED twice a second",
                                     "Arduino + 74HC595 driving 8 LEDs as a running light", "Add a pushbutton that turns the LED on",
                                     "Make a 50×40 mm PCB for this and autoroute it"};
        for (int ii = 0; ii < 5; ii++) {
            Rect b(inner.x, sy, inner.w, 30 * s);
            if (b.b() > inner.b()) break;
            bool hot = ui.hovered(b);
            if (ui.button("ai-idea-" + std::to_string(ii), b, "", BTN_FLAT, false, ready && !running)) startAgent(ideaPrompts[ii]);
            g.fillRoundRect(b, 6 * s, hot ? withAlpha(th.accent, 30) : th.panel2);
            std::string t = g.ellipsize(tr(ideaKeys[ii]), 12.5f * s, b.w - 20 * s);
            g.text({b.x + 10 * s, b.center().y}, t, 12.5f * s, ready ? th.text : th.textDim, 0);
            sy += 36 * s;
        }
    } else {
        // follow new output only while the reader is at the bottom
        float cur = ui.scrollPos("ai-chat");
        bool newUser = msgs.size() != agentSeen && msgs.back().role == ChatMsg::R_USER;
        agentSeen = msgs.size();
        // Stick to the bottom only when new output arrives while the reader is there; snapping every
        // frame would swallow the wheel (the snap ran before the wheel and clamped it back).
        bool grew = total > aiPrevTotal + 0.5f;
        bool atBottom = cur >= aiPrevMax - 6 * s;
        if ((grew && atBottom && !aiSelecting && in.wheelY == 0) || newUser) ui.scrollTo("ai-chat", 1e9f);
        aiPrevTotal = total;
        // dragging a selection past the edges scrolls
        if (aiSelecting && in.down) {
            if (in.mouse.y < inner.y) ui.scrollTo("ai-chat", cur - std::min(30 * s, (inner.y - in.mouse.y) * 0.5f + 2 * s));
            else if (in.mouse.y > inner.b()) ui.scrollTo("ai-chat", cur + std::min(30 * s, (in.mouse.y - inner.b()) * 0.5f + 2 * s));
        }

        float oy = ui.beginScroll("ai-chat", inner, total);
        aiPrevMax = std::max(0.f, total - inner.h);
        float top = inner.y + oy;
        auto scr = [&](Rect c) { return Rect(inner.x + c.x, top + c.y, c.w, c.h); };

        // hovered item, its copy button and tool headers: clicks there aren't selections
        int hoverItem = -1;
        for (size_t k = 0; k < L.items.size(); k++)
            if (ui.hovered(scr(L.items[k].r)) && inner.contains(in.mouse)) hoverItem = (int)k;
        auto copyRect = [&](const TItem& it) {
            Rect rr = scr(it.r);
            if (it.user) return Rect(rr.x + 2*s, rr.y + 2*s, 24*s, 24*s);
            return Rect(rr.r() - 30 * s, rr.y + 4 * s, 26 * s, 26 * s);
        };
        auto headRect = [&](const TItem& it) { Rect rr = scr(it.r); return Rect(rr.x, rr.y, rr.w, 26 * s); };
        bool overControl = false;
        if (hoverItem >= 0) {
            auto& it = L.items[(size_t)hoverItem];
            if (it.kind == TItem::MSG && !it.raw.empty() && copyRect(it).contains(in.mouse)) overControl = true;
            if (it.kind == TItem::TOOLS && it.expandable && headRect(it).contains(in.mouse)) overControl = true;
        }

        // byte offset in L.flat under a point
        auto hit = [&](Vec2 p) -> size_t {
            if (L.lines.empty()) return 0;
            float cy = p.y - top, cxp = p.x - inner.x;
            const TLine* ln = nullptr;
            for (auto& l : L.lines) { if (l.y <= cy) ln = &l; else break; }
            if (!ln) return L.lines[0].off;
            if (cy > ln->y + ln->h) return ln->off + ln->len;
            std::string t = L.flat.substr(ln->off, ln->len);
            size_t pos = 0;
            float prev = 0;
            while (pos < t.size()) {
                size_t n = u8next(t, pos);
                float tw = g.textWidth(t.substr(0, n), ln->px, ln->face);
                if (cxp < ln->x + (prev + tw) / 2) break;
                prev = tw;
                pos = n;
            }
            return ln->off + pos;
        };
        // mouse: drag selects, double-click selects a message, right-click offers copy
        if (!in.touch && ui.hovered(inner) && !overControl &&
            !(aiPrevMax + oy > 40*s && Rect(list.center().x-55*s, list.b()-36*s, 110*s, 26*s).contains(in.mouse))) {
            if (in.pressed) {
                size_t p = hit(in.mouse);
                if (in.doubleClick && hoverItem >= 0) { selA = L.items[(size_t)hoverItem].f0; selB = L.items[(size_t)hoverItem].f1; }
                else { if (!in.shift()) selA = p; selB = p; aiSelecting = true; }
            }
            if (in.rightPressed) {
                std::string selText = selA != selB ? L.flat.substr(std::min(selA, selB), (size_t)std::abs((long long)selB - (long long)selA)) : "";
                std::string msgText = hoverItem >= 0 ? L.items[(size_t)hoverItem].raw : "";
                std::string all = transcriptText(msgs, agentName(agentKind));
                std::vector<MenuItem> items;
                auto item = [](const std::string& label, const char* key, std::function<void()> f, bool enabled = true) {
                    MenuItem m;
                    m.label = label;
                    m.shortcut = key;
                    m.action = std::move(f);
                    m.enabled = enabled;
                    return m;
                };
                items.push_back(item(tr("ai.copy"), "Ctrl+C", [this, selText] { SDL_SetClipboardText(selText.c_str()); ui.toast(tr("ai.copied")); }, !selText.empty()));
                if (!msgText.empty()) items.push_back(item(tr("ai.copy_message"), "", [this, msgText] { SDL_SetClipboardText(msgText.c_str()); ui.toast(tr("ai.copied")); }));
                items.push_back(item(tr("ai.copy_chat"), "", [this, all] { SDL_SetClipboardText(all.c_str()); ui.toast(tr("ai.copied")); }));
                items.push_back(MenuItem::sep());
                items.push_back(item(tr("ai.select_all"), "Ctrl+A", [this] { aiSelAllReq = true; }));
                ui.openMenu(Rect(in.mouse.x, in.mouse.y, 1, 1), items);
            }
        }
        if (aiSelecting) {
            if (in.down) selB = hit(in.mouse);
            else aiSelecting = false;
        }
        if (in.pressed && !list.contains(in.mouse) && !ui.blocking() && !in.rightPressed) selA = selB = 0;
        if (in.key(SDLK_ESCAPE) && !ui.editingText()) selA = selB = 0;
        size_t lo = std::min(selA, selB), hi = std::max(selA, selB);

        // backgrounds
        for (auto& b : L.boxes) {
            Rect rr = scr(b.r);
            if (rr.b() < inner.y || rr.y > inner.b()) continue;
            if (b.fill) g.fillRoundRect(rr, b.rad, b.fill);
            if (b.stroke) g.strokeRoundRect(rr, b.rad, std::max(1.f, s), b.stroke);
        }
        // text and selection
        for (auto& l : L.lines) {
            float ly = top + l.y;
            if (ly + l.h < inner.y || ly > inner.b()) continue;
            std::string t = L.flat.substr(l.off, l.len);
            if (lo < hi && lo < l.off + l.len + 1 && hi > l.off) {
                size_t a = std::max(lo, l.off) - l.off, b = std::min(hi, l.off + l.len) - l.off;
                float x0 = g.textWidth(t.substr(0, a), l.px, l.face), x1 = g.textWidth(t.substr(0, b), l.px, l.face);
                if (hi > l.off + l.len) x1 += 4 * s;  // the selection goes on past this line
                g.fillRect({inner.x + l.x + x0, ly, std::max(2 * s, x1 - x0), l.h}, l.onAccent ? rgba(255, 255, 255, 90) : withAlpha(th.accent, 64));
            }
            g.text({inner.x + l.x, ly + l.h / 2}, t, l.px, l.col, 0, l.face);
        }
        // tool rows and copy buttons
        for (size_t k = 0; k < L.items.size(); k++) {
            auto& it = L.items[k];
            Rect rr = scr(it.r);
            if (rr.b() < inner.y || rr.y > inner.b()) continue;
            if (it.kind == TItem::TOOLS) {
                Rect hr = headRect(it);
                bool hot = it.expandable && ui.hovered(hr);
                if (it.expandable && ui.button("ai-tg-" + std::to_string(it.group), hr, "", BTN_FLAT)) {
                    if (aiToolOpen.count(it.group)) aiToolOpen.erase(it.group); else aiToolOpen.insert(it.group);
                    selA = selB = 0;
                }
                if (hot) g.fillRoundRect(hr, 6 * s, th.panel2);
                ui.drawIcon("bolt", Rect(hr.x + 5 * s, hr.y + 6 * s, 14 * s, 14 * s), it.errors ? th.danger : th.accent);
                float rx = hr.r() - (it.expandable ? 22 * s : 4 * s);
                std::string t = g.ellipsize(it.label, 12 * s, rx - hr.x - 26 * s);
                g.text({hr.x + 24 * s, hr.center().y}, t, 12 * s, hot ? th.text : th.textDim, 0);
                if (it.expandable) ui.drawIcon(it.open ? "chevron" : "chevright", Rect(hr.r() - 20 * s, hr.y + 6 * s, 14 * s, 14 * s), th.textDim);
            } else if ((int)k == hoverItem && !it.raw.empty() && !aiSelecting) {
                Rect cb = copyRect(it);
                bool hot = ui.hovered(cb);
                if (ui.button("ai-copy-" + std::to_string(k), cb, "", BTN_FLAT)) {
                    SDL_SetClipboardText(it.raw.c_str());
                    ui.toast(tr("ai.copied"));
                }
                g.fillRoundRect(cb, 6 * s, hot ? th.buttonHover : th.button);
                g.strokeRoundRect(cb, 6 * s, std::max(1.f, s), th.border);
                ui.drawIcon("copy", cb.inset(5 * s), hot ? th.accent : th.textDim);
                ui.tooltip(cb, tr("ai.copy"));
            }
        }
        if (running) {
            float wy = top + L.total + 18 * s;
            Uint64 now = SDL_GetTicks();
            for (int d = 0; d < 3; d++) {
                float ph = std::sin((float)now / 180.f - (float)d * 0.9f) * 0.5f + 0.5f;
                g.fillCircle({inner.x + 6 * s + (float)d * 9 * s, wy}, 3 * s, withAlpha(th.accent, 90 + (int)(ph * 165)));
            }
            int secs = (int)((now - agentStartTicks) / 1000);
            std::string el = secs < 60 ? std::to_string(secs) + "s" : std::to_string(secs / 60) + "m " + std::to_string(secs % 60) + "s";
            g.text({inner.x + 34 * s, wy}, trf("ai.working", {agentName(agentKind), "  " + el}), 12.5f * s, th.textDim, 0);
        }
        ui.endScroll();

        // jump to the latest output when scrolled up
        if (-oy < aiPrevMax - 40 * s) {
            float bw = 110 * s;
            Rect jb(list.center().x - bw / 2, list.b() - 36 * s, bw, 26 * s);
            if (ui.button("ai-latest", jb, "", BTN_FLAT)) ui.scrollTo("ai-chat", 1e9f);
            g.fillRoundRect(jb, 13 * s, ui.hovered(jb) ? mixColor(th.accent, rgba(0, 0, 0), 0.12f) : th.accent);
            ui.drawIcon("chevron", Rect(jb.x + 10 * s, jb.y + 6 * s, 14 * s, 14 * s), th.accentText);
            g.text({jb.x + 30 * s, jb.center().y}, tr("ai.latest"), 12.5f * s, th.accentText, 0);
        }
    }
    aiSelText = selA != selB ? L.flat.substr(std::min(selA, selB), std::max(selA, selB) - std::min(selA, selB)) : "";

    // ---- input ----
    float iy = list.b() + 8 * s;
    float bw = sendW, bh = sendH;
    Rect box(x, iy, w, inputH);
    bool enter = ui.textArea("ai-input", box, agentInput, tr(running ? "ai.placeholder.busy" : "ai.placeholder.idle"), bw + 4 * s);
    Rect btn(box.r() - bw - 8 * s, box.b() - bh - 8 * s, bw, bh);
    if (running) {
        if (ui.button("ai-stop", btn, tr("tb.stop"))) stopAgent();
    } else {
        bool can = ready && agentInput.find_first_not_of(" \t\n") != std::string::npos;
        if ((ui.button("ai-send", btn, tr("code.send"), BTN_PRIMARY, false, can) || (enter && can))) {
            std::string p = agentInput;
            agentInput.clear();
            startAgent(p);
        }
    }
    float fy = iy + inputH + 4*s;
    float btnW = w/3;
    if (!msgs.empty()) {
        if (ui.button("ai-new", {x, fy, btnW, footH}, tr("ai.new_chat"), BTN_FLAT, false, !running)) {
            newAgentChat();
            aiToolOpen.clear();
            aiSelText.clear();
            aiSelecting = false;
            selA = selB = agentSeen = 0;
            aiPrevMax = aiPrevTotal = 0;
            ui.scrollTo("ai-chat", 0);
        }
        if (ui.button("ai-copyall", {x+btnW, fy, btnW, footH}, tr("ai.copy_short"), BTN_FLAT)) {
            SDL_SetClipboardText(transcriptText(msgs, agentName(agentKind)).c_str());
            ui.toast(tr("ai.copied"));
        }
    }
    Rect mcp(x+2*btnW, fy, btnW, footH);
    if (ui.button("ai-mcp", mcp, "MCP", BTN_FLAT)) aiMcpTab = true;
    ui.tooltip(mcp, tr("ai.mcp_copy"));
}

void App::drawAIPMcpPanel(Rect view, bool ready, bool running) {
    float s = ui.s;
    auto& th = ui.th;
    const std::string prompt = tr("ai.mcp_guided_prompt");
    const std::string config = standaloneMcpConfig();
    const bool customNoMcp = agentKind == "custom" && agentCustomCommand.find("{mcp_config}") == std::string::npos;
    const bool canSend = ready && !running && !customNoMcp;

    float px = 13 * s, bodyPx = 12.5f * s, promptPx = 12.5f * s, codePx = 11.5f * s;
    float cardPad = 12 * s, innerW = view.w - 2 * cardPad;
    float titleH = 20 * s, btnH = 30 * s;
    float introH = ui.wrappedText(Rect(0, 0, view.w, 0), tr("ai.mcp_intro"), th.textDim, px, false);
    float gBodyH = ui.wrappedText(Rect(0, 0, innerW, 0), trf("ai.mcp_guided_body", {agentName(agentKind)}), th.textDim, bodyPx, false);
    float gPromptH = ui.wrappedText(Rect(0, 0, innerW - 16 * s, 0), prompt, th.text, promptPx, false);
    float gPromptBoxH = gPromptH + 16 * s;
    float customHintH = customNoMcp ? ui.wrappedText(Rect(0, 0, innerW, 0), tr("ai.mcp_custom_hint"), th.textDim, bodyPx, false) + 6 * s : 0;
    float gCardH = cardPad + titleH + 4 * s + gBodyH + 8 * s + gPromptBoxH + 10 * s + btnH + customHintH + cardPad;

    std::vector<std::string> codeLines = wrapText(g, config, codePx, innerW - 16 * s, FONT_MONO);
    float codeLh = codePx * 1.35f;
    float mBodyH = ui.wrappedText(Rect(0, 0, innerW, 0), tr("ai.mcp_manual_body"), th.textDim, bodyPx, false);
    float mCodeBoxH = codeLines.size() * codeLh + 16 * s;
    float mCardH = cardPad + titleH + 4 * s + mBodyH + 8 * s + mCodeBoxH + 10 * s + btnH + cardPad;

    float contentH = introH + 12 * s + gCardH + 12 * s + mCardH + 4 * s;
    float oy = ui.beginScroll("ai-mcp-page", view, contentH);
    float top = view.y + oy;
    float cy = 0;
    auto at = [&](float x0, float y0, float w0, float h0) { return Rect(view.x + x0, top + y0, w0, h0); };

    ui.wrappedText(Rect(view.x, top + cy, view.w, 0), tr("ai.mcp_intro"), th.textDim, px);
    cy += introH + 12 * s;

    // ---- guided prompt: attach MCP to the active chat for one run ----
    Rect gCard = at(0, cy, view.w, gCardH);
    g.fillRoundRect(gCard, 10 * s, th.panel2);
    g.strokeRoundRect(gCard, 10 * s, std::max(1.f, s), withAlpha(th.border, 180));
    float ix = cardPad, ty = cy + cardPad;
    g.text({view.x + ix, top + ty + titleH / 2}, tr("ai.mcp_guided_title"), 14 * s, th.text, 0);
    ty += titleH + 4 * s;
    ui.wrappedText(Rect(view.x + ix, top + ty, innerW, 0),
                   trf("ai.mcp_guided_body", {agentName(agentKind)}), th.textDim, bodyPx);
    ty += gBodyH + 8 * s;
    Rect promptBox = at(ix, ty, innerW, gPromptBoxH);
    g.fillRoundRect(promptBox, 8 * s, th.field);
    g.strokeRoundRect(promptBox, 8 * s, std::max(1.f, s), withAlpha(th.border, 160));
    ui.wrappedText(Rect(promptBox.x + 8 * s, promptBox.y + 8 * s, innerW - 16 * s, 0), prompt, th.text, promptPx);
    ty += gPromptBoxH + 10 * s;
    float sendW = (innerW - 8 * s) * 0.55f;
    Rect sendRect = at(ix, ty, sendW, btnH);
    Rect copyPromptRect = at(ix + sendW + 8 * s, ty, innerW - sendW - 8 * s, btnH);
    if (ui.button("ai-mcp-send", sendRect, tr("ai.mcp_send_chat"), BTN_PRIMARY, false, canSend)) {
        aiMcpTab = false;
        startAgent(prompt);
    }
    std::string sendTip = !ready ? tr("ai.mcp_need_agent") : running ? tr("ai.mcp_busy")
                         : customNoMcp ? tr("ai.mcp_custom_hint") : tr("ai.mcp_send_tip");
    ui.tooltip(sendRect, sendTip);
    if (ui.button("ai-mcp-copy-prompt", copyPromptRect, tr("ai.mcp_copy_prompt"), BTN_NORMAL)) {
        SDL_SetClipboardText(prompt.c_str());
        ui.toast(tr("ai.copied"));
    }
    ty += btnH;
    if (customNoMcp) {
        ty += 6 * s;
        ui.wrappedText(Rect(view.x + ix, top + ty, innerW, 0), tr("ai.mcp_custom_hint"), th.textDim, bodyPx);
    }
    cy += gCardH + 12 * s;

    // ---- manual configuration for other MCP clients ----
    Rect mCard = at(0, cy, view.w, mCardH);
    g.fillRoundRect(mCard, 10 * s, th.panel2);
    g.strokeRoundRect(mCard, 10 * s, std::max(1.f, s), withAlpha(th.border, 180));
    ix = cardPad;
    ty = cy + cardPad;
    g.text({view.x + ix, top + ty + titleH / 2}, tr("ai.mcp_manual_title"), 14 * s, th.text, 0);
    ty += titleH + 4 * s;
    ui.wrappedText(Rect(view.x + ix, top + ty, innerW, 0), tr("ai.mcp_manual_body"), th.textDim, bodyPx);
    ty += mBodyH + 8 * s;
    Rect codeBox = at(ix, ty, innerW, mCodeBoxH);
    g.fillRoundRect(codeBox, 8 * s, th.field);
    g.strokeRoundRect(codeBox, 8 * s, std::max(1.f, s), withAlpha(th.border, 160));
    for (size_t i = 0; i < codeLines.size(); i++)
        g.text({codeBox.x + 8 * s, codeBox.y + 8 * s + codeLh * ((float)i + 0.5f)}, codeLines[i], codePx, th.text, 0, FONT_MONO);
    ty += mCodeBoxH + 10 * s;
    Rect copyConfigRect = at(ix, ty, innerW, btnH);
    if (ui.button("ai-mcp-copy-config", copyConfigRect, tr("ai.mcp_copy_config"), BTN_NORMAL)) {
        SDL_SetClipboardText(config.c_str());
        ui.toast(tr("toast.mcp_copied"));
    }
    ui.endScroll();
}
