// ProtoVirtuo — net management: names, logical nets made from a pin selection,
// and the Nets panel.
//
// The document stores one name per pin (Document::netLabels). Equal names are one net
// even without a wire — see Connectivity::build — and they merge with the netProp names
// of GND/VCC-style parts, so naming a net never disagrees with a power symbol.
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "app.h"
#include "i18n.h"
#include "tools.h"

namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool interestingNet(const Document& doc, const Connectivity& conn, int net, int selected) {
    // Nets made only of breadboard holes are not a net the user manages: they appear
    // once something is plugged into them. A name (user label or GND/VCC symbol) always
    // makes a net worth listing.
    if (net == selected) return true;
    if (conn.netHasLabel(net) || !conn.netSymbolName(net).empty()) return true;
    int real = 0;
    for (auto& pr : conn.netPins(net)) {
        const PartInst* p = doc.part(pr.part);
        if (!p || !p->def || p->def->isBreadboard || p->type == "via" || p->type == "hole") continue;
        real++;
    }
    return real >= 2;
}

}  // namespace

// Breadboard variants do not share pin indices or contact positions. For
// example, pin 1 is 1e1 on HUST EIC and 1i1 on SYB-500. Retaining its index
// could silently short two previously independent strips.
bool wouldResizeConnectedBreadboard(const Document& doc, const PartInst& part, const Props& changes) {
    const auto size = changes.find("size");
    if (!part.def || !part.def->isBreadboard || size == changes.end() || size->second == part.prop("size")) return false;
    for (const auto& label : doc.netLabels) if (label.part == part.id) return true;
    for (const auto& port : doc.ports) if (port.pin.part == part.id) return true;
    Connectivity physical;
    physical.build(doc, Connectivity::Semantics::Breadboard);
    for (int i = 0; i < (int)part.def->pins.size(); ++i)
        if (physical.pinConnectedInView(BB, part.id, i)) return true;
    return false;
}

// ---------------------------------------------------------------------------
// Net picking: the user clicks pins on the canvas (or "Add to new net" in the
// context menu) and confirms a name in the Nets panel.
// ---------------------------------------------------------------------------

void App::startNetPick() {
    netPickMode = true;
    netPick.clear();
    netDraftName.clear();
    rightTab = 2;
}

void App::cancelNetPick() {
    netPickMode = false;
    netPick.clear();
    netDraftName.clear();
}

void App::toggleNetPickPin(int partId, int pinIndex) {
    const PartInst* p = doc.part(partId);
    if (!p || !p->def || pinIndex < 0 || pinIndex >= (int)p->def->pins.size()) return;
    for (auto it = netPick.begin(); it != netPick.end(); ++it)
        if (it->part == partId && it->pin == pinIndex) {
            netPick.erase(it);
            return;
        }
    netPick.push_back({partId, pinIndex, std::string()});
}

// Pin selection -> the same naming flow the panel uses: the pins land in netPick and
// the name field gets the focus, so "create a net from these pins" is one click away.
void App::startNetFromPins() {
    if (selPins.empty()) return;
    ensureConn();
    netPick.clear();
    for (auto& pr : selPins) {
        const PartInst* p = doc.part(pr.part);
        if (p && p->def && pr.pin >= 0 && pr.pin < (int)p->def->pins.size()) netPick.push_back({pr.part, pr.pin, std::string()});
    }
    if (netPick.empty()) return;
    netPickMode = true;
    netDraftName.clear();
    rightTab = 2;
    if (compact) { drawerNets = true; drawerParts = drawerInspector = drawerLayers = drawerAI = false; }
    selPins.clear();
    ui.focusField("net-name-new", true);
}

// Pin selection -> put those pins on an existing named net. Only nets that already
// carry a name (user label or GND/VCC symbol) are offered, so no generated N<k> gets
// turned into a new label by accident.
void App::openJoinNetMenu() {
    if (selPins.empty()) return;
    ensureConn();
    std::vector<MenuItem> menu;
    for (int n = 0; n < conn.numNets() && menu.size() < 24; n++) {
        if (!conn.netHasLabel(n) && conn.netSymbolName(n).empty()) continue;
        MenuItem it;
        it.label = conn.netDisplayName(n);
        it.action = [this, n]() {
            ensureConn();
            if (n < 0 || n >= conn.numNets()) return;
            std::string name = conn.netName(n);
            if (name.empty()) return;
            std::vector<NetLabel> pins;
            for (auto& pr : selPins) pins.push_back({pr.part, pr.pin, std::string()});
            if (pins.empty()) return;
            checkpoint();
            doc.labelPins(pins, name);
            changed();
            ensureConn();
            netSel = conn.netByName(name);
            rememberNetAnchor();
            ui.toast(trf(doc.multiView ? "toast.net_joined" : "toast.pin_label", {name}));
        };
        menu.push_back(it);
    }
    if (menu.empty()) {
        ui.toast(tr("toast.net_no_targets"));
        return;
    }
    ui.openMenu(Rect(in.mouse.x, in.mouse.y, 0, 0), menu);
}

// Pin selection -> remove the user labels from those pins (a symbol's own name stays).
void App::clearPinNames() {
    if (selPins.empty()) return;
    bool any = false;
    for (auto& pr : selPins)
        if (!doc.netLabel(pr.part, pr.pin).empty()) { any = true; break; }
    if (!any) {
        ui.toast(tr("toast.net_no_labels"));
        return;
    }
    checkpoint();
    for (auto& pr : selPins) doc.setNetLabel(pr.part, pr.pin, std::string());
    changed();
    ensureConn();
    ui.toast(tr("toast.net_cleared"));
}

void App::finishNetPick(const std::string& name) {
    std::string clean = name;
    while (!clean.empty() && (clean.front() == ' ' || clean.front() == '\t')) clean.erase(clean.begin());
    while (!clean.empty() && (clean.back() == ' ' || clean.back() == '\t')) clean.pop_back();
    if ((int)clean.size() > Document::kNetNameMax) clean = clean.substr(0, (size_t)Document::kNetNameMax);
    if (clean.empty()) {
        ui.toast(tr("toast.net_no_name"));
        return;
    }
    if (netPick.empty()) {
        ui.toast(tr("toast.net_pick_empty"));
        return;
    }
    checkpoint();
    doc.labelPins(netPick, clean);
    changed();
    // A name that already exists just joins that net, which is what a net label means.
    ensureConn();
    netSel = conn.netByName(clean);
    netPickMode = false;
    netPick.clear();
    netDraftName.clear();
    rememberNetAnchor();
    ui.toast(trf("toast.net_made", {clean}));
}

// ---------------------------------------------------------------------------
// Naming an existing net: label its free pins, so the name survives editing and
// reaches the inspector, the netlist and the SPICE export.
// ---------------------------------------------------------------------------

bool App::setNetName(int net, const std::string& raw) {
    std::string clean = raw;
    while (!clean.empty() && (clean.front() == ' ' || clean.front() == '\t')) clean.erase(clean.begin());
    while (!clean.empty() && (clean.back() == ' ' || clean.back() == '\t')) clean.pop_back();
    if ((int)clean.size() > Document::kNetNameMax) clean = clean.substr(0, (size_t)Document::kNetNameMax);
    if (clean.empty() || net < 0) return false;
    ensureConn();
    if (net >= conn.numNets()) return false;
    // A net named by a GND/VCC symbol keeps that name: rewriting the symbol property
    // would rename every ground in the design and break the simulator's reference net.
    if (!conn.netSymbolName(net).empty() && conn.netSymbolName(net) != clean) return false;
    std::vector<NetLabel> todo;
    for (auto& pr : conn.netPins(net)) {
        const PartInst* p = doc.part(pr.part);
        if (!p || !p->def || !p->def->netProp.empty()) continue;
        if (doc.netLabel(pr.part, pr.pin) != clean) todo.push_back({pr.part, pr.pin, clean});
    }
    if (todo.empty()) return false;
    checkpoint();
    doc.labelPins(todo, clean);
    changed();
    ensureConn();
    netSel = conn.netByName(clean);
    rememberNetAnchor();
    netRenameFor = -1;
    return true;
}

bool App::clearNetName(int net) {
    ensureConn();
    if (net < 0 || net >= conn.numNets()) return false;
    if (conn.netLabelsOf(net).empty()) return false;
    checkpoint();
    for (auto& name : conn.netLabelsOf(net)) doc.clearNetLabels(name);
    changed();
    ensureConn();
    netSel = -1;
    netAnchorPart = netAnchorPin = -1;
    netRenameFor = -1;
    return true;
}

void App::selectNet(int net) {
    ensureConn();
    if (net < 0 || net >= conn.numNets()) return;
    netSel = net;
    netRenameFor = -1;
    selWires.clear();
    selParts.clear();
    selNotes.clear();
    selAnnos.clear();
    for (auto& pr : conn.netPins(net)) selParts.insert(pr.part);
    for (auto& w : doc.wires)
        if (w.view == view && conn.wireNet(w.id) == net) selWires.insert(w.id);
    rememberNetAnchor();
    returnPathRev = -1;
}

// A pin of the selected net, so a connectivity rebuild (a new net numbering) can find
// the same net again instead of pointing at a different one.
void App::rememberNetAnchor() {
    netAnchorPart = netAnchorPin = -1;
    if (netSel < 0 || netSel >= conn.numNets()) return;
    for (auto& pr : conn.netPins(netSel)) {
        netAnchorPart = pr.part;
        netAnchorPin = pr.pin;
        return;
    }
}

// ---------------------------------------------------------------------------
// Canvas badges: net names, the selected net and the pins collected for a new one.
// ---------------------------------------------------------------------------

void App::drawNetBadges(int v, const Camera& c, float zoom) {
    if (v == PCB) return;
    ensureConn();
    float s = ui.s;
    auto S = [&](Vec2 w) { return c.pan + w * zoom; };
    // 1 — the pins collected for the net under construction, numbered in click order
    if (netPickMode) {
        int idx = 0;
        for (auto& l : netPick) {
            const PartInst* p = doc.part(l.part);
            if (!p || !p->def || !p->inView(v) || l.pin < 0 || l.pin >= (int)p->def->pins.size()) continue;
            idx++;
            Vec2 pos = S(p->pinPos(l.pin, v));
            float rr = std::max(9.f, 16.f * zoom);
            g.strokeCircle(pos, rr, std::max(1.5f, 2.f * s), rgba(64, 108, 220));
            g.strokeCircle(pos, rr * 0.55f, std::max(1.f, s), withAlpha(rgba(64, 108, 220), 160));
            Vec2 tag = pos + Vec2(rr * 0.85f, -rr * 0.85f);
            g.fillCircle(tag, 8 * s, rgba(64, 108, 220));
            g.text(tag, std::to_string(idx), 10 * s, rgba(255, 255, 255), 1);
        }
    }
    // 2 — the selected net: ring every pin and trace its wires with a soft halo
    if (netSel >= 0 && netSel < conn.numNets()) {
        for (auto& pr : conn.netPins(netSel)) {
            const PartInst* p = doc.part(pr.part);
            if (!p || !p->def || !p->inView(v) || pr.pin < 0 || pr.pin >= (int)p->def->pins.size()) continue;
            Vec2 pos = S(p->pinPos(pr.pin, v));
            float rr = std::max(7.f, 12.f * zoom);
            g.fillCircle(pos, rr * 0.55f, withAlpha(rgba(64, 108, 220), 160));
            g.strokeCircle(pos, rr, std::max(1.f, 1.6f * s), rgba(64, 108, 220));
        }
        for (auto& w : doc.wires) {
            if (w.view != v || conn.wireNet(w.id) != netSel || w.pts.size() < 2) continue;
            std::vector<Vec2> pts;
            for (auto& p : w.pts) pts.push_back(S(p));
            g.polyline(pts, std::max(1.f, 3.f * s), withAlpha(rgba(64, 108, 220), 120));
        }
    }
    // 3 — net names next to the wire (or pin) that represents them
    if (showNetNames) {
        std::vector<Rect> placed;
        auto freeRect = [&](const Rect& r) {
            for (auto& u : placed)
                if (r.overlaps(u.inset(-2 * s))) return false;
            return true;
        };
        int shown = 0;
        for (int net = 0; net < conn.numNets() && shown < 24; net++) {
            if (!conn.netHasLabel(net) && net != netSel) continue;
            if (conn.netPins(net).size() < 2) continue;
            // representative point: the middle of this net's longest wire in the view
            Vec2 at;
            bool has = false;
            float best = 0;
            for (auto& w : doc.wires) {
                if (w.view != v || w.pts.size() < 2 || conn.wireNet(w.id) != net) continue;
                float len = 0;
                for (size_t i = 0; i + 1 < w.pts.size(); i++) len += dist(w.pts[i], w.pts[i + 1]);
                if (!has || len > best) {
                    has = true;
                    best = len;
                    Vec2 mid = w.pts[w.pts.size() / 2];
                    at = S(mid);
                }
            }
            if (!has) {
                for (auto& pr : conn.netPins(net)) {
                    const PartInst* p = doc.part(pr.part);
                    if (!p || !p->def || !p->inView(v)) continue;
                    at = S(p->pinPos(pr.pin, v));
                    has = true;
                    break;
                }
            }
            if (!has) continue;
            float px = 11.5f * s;
            std::string name = g.ellipsize(conn.netDisplayName(net), px, 260 * s);
            float tw = g.textWidth(name, px);
            Rect box(at.x + 8 * s, at.y - 26 * s, tw + 16 * s, 21 * s);
            if (!freeRect(box)) continue;
            placed.push_back(box);
            shown++;
            bool sel = net == netSel;
            g.fillRoundRect(box, 6 * s, sel ? rgba(42, 86, 180, 235) : rgba(28, 34, 48, 210));
            g.strokeRoundRect(box, 6 * s, std::max(1.f, s), sel ? rgba(150, 190, 255, 240) : rgba(255, 255, 255, 60));
            g.text({box.x + 8 * s, box.center().y}, name, px, rgba(240, 245, 255), 0, FONT_MONO);
        }
    }
}

// ---------------------------------------------------------------------------
// The Nets panel (right side, tab 2 / compact drawer)
// ---------------------------------------------------------------------------

void App::drawNetManager(Rect r) {
    float s = ui.s;
    auto& th = ui.th;
    g.fillRect(r, th.panel);
    g.fillRect({r.x, r.y, std::max(1.f, s), r.h}, th.border);
    float pad = 10 * s;
    float y = r.y + pad;
    if (compact) {
        g.text({r.x + pad + 2 * s, y + 11 * s}, tr("nets.heading"), 16 * s, th.text, 0);
        Rect cb(r.r() - 40 * s, y - 4 * s, 32 * s, 32 * s);
        if (ui.iconButton("closenets", cb, "close", "")) drawerNets = false;
    } else {
        drawRightTabs(r, y);
    }
    y += 32 * s;
    ensureConn();

    // ---- hint + "show net names" ----
    float hintW = r.w - 2 * pad - 30 * s;
    float hintH = ui.wrappedText(Rect(r.x + pad, y, hintW, 0), tr(doc.multiView ? "nets.hint" : "nets.physical_hint"), th.textDim, 12.5f * s);
    Rect eye(r.r() - pad - 24 * s, y - 2 * s, 24 * s, 24 * s);
    if (ui.iconButton("netnames", eye, showNetNames ? "eye" : "eyeoff", "", showNetNames, true, tr("nets.show_names")))
        showNetNames = !showNetNames;
    y += std::max(hintH, 26 * s) + 8 * s;

    // ---- pick pins: start / confirm ----
    if (!netPickMode) {
        if (ui.button("net-pick", Rect(r.x + pad, y, r.w - 2 * pad, 30 * s), tr("nets.pick"), BTN_NORMAL, false, !readOnly))
            startNetPick();
        y += 36 * s;
    } else {
        y += ui.wrappedText(Rect(r.x + pad, y, r.w - 2 * pad, 0), trf("nets.pick_hint", {std::to_string(netPick.size())}),
                            th.text, 12.5f * s);
        y += 8 * s;
        ui.textField("net-name-new", Rect(r.x + pad, y, r.w - 2 * pad, 30 * s), netDraftName, tr("nets.name_ph"), true);
        y += 36 * s;
        float bw = (r.w - 2 * pad - 8 * s) / 2;
        if (ui.button("net-create", Rect(r.x + pad, y, bw, 28 * s), tr("nets.create"), BTN_PRIMARY)) {
            if (netPick.empty()) ui.toast(tr("toast.net_pick_empty"));
            else if (netDraftName.empty()) ui.toast(tr("toast.net_no_name"));
            else finishNetPick(netDraftName);
        }
        if (ui.button("net-cancel", Rect(r.x + pad + bw + 8 * s, y, bw, 28 * s), tr("nets.cancel"))) cancelNetPick();
        y += 36 * s;
    }

    g.fillRect({r.x + pad, y, r.w - 2 * pad, std::max(1.f, s)}, th.border);
    y += 8 * s;

    // ---- filter + list ----
    ui.textField("net-filter", Rect(r.x + pad, y, r.w - 2 * pad, 30 * s), netFilter, tr("nets.filter_ph"), true);
    y += 36 * s;

    struct Row { int net; int pins; int real; };
    std::vector<Row> rows;
    std::string f = lower(netFilter);
    for (int net = 0; net < conn.numNets(); net++) {
        if (!interestingNet(doc, conn, net, netSel)) continue;
        if (!f.empty() && lower(conn.netDisplayName(net)).find(f) == std::string::npos) continue;
        int real = 0;
        for (auto& pr : conn.netPins(net)) {
            const PartInst* p = doc.part(pr.part);
            if (p && p->def && !p->def->isBreadboard && p->type != "via" && p->type != "hole") real++;
        }
        rows.push_back({net, (int)conn.netPins(net).size(), real});
    }
    std::sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) {
        bool na = conn.netHasLabel(a.net) || !conn.netSymbolName(a.net).empty();
        bool nb = conn.netHasLabel(b.net) || !conn.netSymbolName(b.net).empty();
        if (na != nb) return na;
        if (a.real != b.real) return a.real > b.real;
        return conn.netDisplayName(a.net) < conn.netDisplayName(b.net);
    });
    g.text({r.x + pad, y + 9 * s}, trf("nets.count", {std::to_string(rows.size())}), 11.5f * s, th.textDim, 0);
    y += 24 * s;

    bool detail = netSel >= 0 && netSel < conn.numNets();
    float detailH = detail ? 76 * s : 0;
    float rowH = 40 * s;
    Rect list(r.x + pad, y, r.w - 2 * pad, std::max(70 * s, r.b() - y - detailH - pad));
    if (rows.empty()) {
        ui.wrappedText(list.inset(2 * s), tr("nets.empty"), th.textDim, 13 * s);
    } else {
        float oy = ui.beginScroll("nets-list", list, (float)rows.size() * rowH);
        for (size_t i = 0; i < rows.size(); i++) {
            const Row& row = rows[i];
            Rect rr(list.x + 2 * s, list.y + oy + (float)i * rowH, list.w - 4 * s, rowH - 3 * s);
            if (rr.b() < list.y || rr.y > list.b()) continue;
            bool sel = row.net == netSel;
            bool editing = netRenameFor == row.net && conn.netSymbolName(row.net).empty();
            if (sel) g.fillRoundRect(rr, 6 * s, withAlpha(th.accent, 40));
            if (editing) {
                // File-manager rename: the row itself becomes the text field. Enter or
                // clicking elsewhere applies the name, Esc leaves it unchanged.
                if (ui.textField("net-rename-row", Rect(rr.x + 4 * s, rr.y + 5 * s, rr.w - 8 * s, 28 * s), netRenameDraft,
                                 tr("nets.name_ph"), true)) {
                    std::string want = netRenameDraft;
                    if (want.empty()) ui.toast(tr("toast.net_no_name"));
                    else if (setNetName(row.net, want)) ui.toast(trf("toast.net_renamed", {want}));
                    else if (conn.netName(row.net) != want) ui.toast(tr("toast.net_symbol"));
                    netRenameFor = -1;
                } else if (!ui.fieldFocused("net-rename-row")) {
                    netRenameFor = -1;  // Esc (or the field lost focus) drops the edit
                }
            } else {
                if (ui.button("netrow-" + std::to_string(row.net), rr, "", BTN_FLAT, sel)) {
                    if (sel) {
                        netRenameFor = row.net;
                        netRenameDraft = conn.netName(row.net);
                        ui.focusField("net-rename-row", true);
                    } else {
                        selectNet(row.net);
                    }
                }
                std::string name = conn.netDisplayName(row.net);
                g.text({rr.x + 8 * s, rr.y + 14 * s}, g.ellipsize(name, 13 * s, rr.w - 76 * s), 13 * s, th.text, 0);
                g.text({rr.r() - 8 * s, rr.y + 14 * s}, trf("nets.pins", {std::to_string(row.pins)}), 11 * s, th.textDim, 2);
                std::string sub;
                if (simOn && row.net >= 0 && row.net < (int)sim.netVoltage.size())
                    sub = trf("nets.voltage", {num(sim.netVoltage[(size_t)row.net], 2)});
                if (!conn.netSymbolName(row.net).empty())
                    sub += (sub.empty() ? "" : " / ") + conn.netSymbolName(row.net);
                if (!sub.empty()) g.text({rr.x + 8 * s, rr.y + 29 * s}, g.ellipsize(sub, 10.5f * s, rr.w - 18 * s), 10.5f * s, th.textDim, 0);
                // Right-click a row: the actions that used to be permanent buttons.
                if (ui.in->rightPressed && rr.contains(ui.in->mouse)) {
                    ui.in->rightPressed = false;
                    std::vector<MenuItem> menu;
                    MenuItem pick;
                    pick.label = tr("ctx.net_select");
                    pick.action = [this, n = row.net]() { selectNet(n); };
                    menu.push_back(pick);
                    MenuItem clear;
                    clear.label = tr("nets.clear");
                    clear.enabled = !conn.netLabelsOf(row.net).empty();
                    clear.action = [this, n = row.net]() {
                        if (clearNetName(n)) ui.toast(tr("toast.net_cleared"));
                    };
                    menu.push_back(clear);
                    ui.openMenu(Rect(ui.in->mouse.x, ui.in->mouse.y, 0, 0), menu);
                }
            }
        }
        ui.endScroll();
    }

    // ---- selected net: a summary, the rename hint and the return-path switch ----
    if (!detail) { netRenameFor = -1; return; }
    Rect d(r.x + pad, list.b() + 8 * s, r.w - 2 * pad, detailH - 12 * s);
    g.fillRoundRect(d, 8 * s, withAlpha(th.field, 210));
    g.strokeRoundRect(d, 8 * s, std::max(1.f, s), th.border);
    float dy = d.y + 8 * s;
    int net = netSel;
    // Reserve the right edge for readings so a long net name cannot
    // displace the live voltage. Keep the dividers out of the text metrics.
    const float left = d.x + 10 * s, midY = dy + 9 * s, font = 12.5f * s;
    float right = d.r() - 10 * s;
    auto metric = [&](const std::string& label) {
        const float width = g.textWidth(label, font);
        if (right - left < width + 48 * s) return;
        g.text({right, midY}, label, font, th.textDim, 2);
        right -= width + 8 * s;
        g.fillRect({right, midY - 6 * s, std::max(1.f, s), 12 * s}, th.border);
        right -= 8 * s;
    };
    if (simOn && net < (int)sim.netVoltage.size()) metric(trf("nets.voltage", {num(sim.netVoltage[(size_t)net], 2)}));
    metric(trf("nets.pins", {std::to_string((int)conn.netPins(net).size())}));
    g.text({left, midY}, g.ellipsize(conn.netDisplayName(net), font, right - left), font, th.text, 0);
    dy += 26 * s;
    bool flow = returnPathOn;
    if (ui.checkbox("net-flow", Rect(d.x + 6 * s, dy + 2 * s, d.w - 12 * s, 24 * s), tr("nets.flow"), flow)) toggleReturnPath();
}

// ---------------------------------------------------------------------------
// Self-test
// ---------------------------------------------------------------------------

void runNetTests(const TestFn& check) {
    printf("Nets\n");
    {
        App bench;
        bench.scratchSession = true;
        auto& project = bench.doc;
        auto& board = project.addPart("breadboard", {{"size","HUST EIC Lesson"}}, {0,0});
        const int id = board.id;
        Wire wire;
        wire.id = project.newId();
        wire.ends[0] = {id,1};
        wire.pts = {board.pinPos(1,BB), {-1000,0}};
        project.wires.push_back(wire);
        const Props target{{"size","SYB-500"}};
        const int before = project.revision;
        bench.setPartProps(id,target);
        check(before == project.revision && board.def->pins[1].id == "1e1" &&
              project.wires[0].pts.front() == board.pinPos(1,BB),
              "a wired HUST board cannot silently move its 1e1 lead to SYB-500 1i1");
        project.wires[0].ends[0] = {};
        check(wouldResizeConnectedBreadboard(project,board,target), "a free wire end in a socket also protects the breadboard");
        project.wires.clear();
        project.setNetLabel(id,1,"VCC");
        check(wouldResizeConnectedBreadboard(project,board,target), "named breadboard pins retain their identities");
        project.setNetLabel(id,1,"");
        bench.setPartProps(id,target);
        check(board.prop("size") == "SYB-500", "an unused HUST board can be replaced with SYB-500");
        const Vec2 socket = board.pinPos(0,BB);
        auto& resistor = project.addPart("resistor", {}, socket);
        resistor.place[BB].pos += socket - resistor.pinPos(0,BB);
        check(wouldResizeConnectedBreadboard(project,*project.part(id),{{"size","mini"}}),
              "directly plugged-in components protect the board without explicit wires");
    }
    {
        App bench;
        bench.scratchSession = true;
        Document& project = bench.doc;
        examples()[0].build(project);  // battery, resistor and LED, wired in both views
        int led = -1;
        for (const auto& part : project.parts) if (part.type == "led") led = part.id;
        auto lit = [&]() {
            bench.ensureConn();
            return led >= 0 && simulate(project, bench.conn, {}, .05).brightness[led] > .1f;
        };
        bench.setView(SCH);
        bench.setView(PCB);
        check(!project.multiView && bench.view == BB && lit(), "breadboard mode starts with a working physical LED circuit");
        project.wires.erase(std::remove_if(project.wires.begin(), project.wires.end(),
                                         [](const Wire& w) { return w.view == BB; }), project.wires.end());
        project.touch();
        check(!lit(), "removing physical jumpers opens the circuit despite the schematic");
        check(simulate(project, bench.conn, {}, .05).damaged.empty(), "a floating battery is not a short circuit");
        const auto menu = bench.viewMenu();
        auto toggle = std::find_if(menu.begin(), menu.end(), [](const MenuItem& item) {
            return item.label == tr("menu.view.multi_view");
        });
        if (toggle != menu.end() && toggle->action) toggle->action();
        bench.setView(SCH);
        check(project.multiView && bench.view == SCH && lit(), "enabling schematic and PCB restores the shared netlist");
        Document copy;
        std::string error;
        check(copy.deserialize(project.serialize(), &error) && copy.multiView, "multi-view opt-in survives a native save");
        bench.undo();
        check(!project.multiView && bench.view == BB && !lit(), "undo restores breadboard mode and electrical isolation");
        bench.redo();
        check(project.multiView && lit(), "redo restores shared connections");
    }
    {
        Document shorted;
        const PartInst& battery = shorted.addPart("battery", {{"voltage", "9V"}}, {0, 0});
        Wire jumper;
        jumper.id = shorted.newId();
        jumper.ends[0] = {battery.id, 0};
        jumper.ends[1] = {battery.id, 1};
        jumper.pts = {battery.pinPos(0, BB), battery.pinPos(1, BB)};
        shorted.wires.push_back(jumper);
        Connectivity c;
        c.buildForProject(shorted);
        check(simulate(shorted, c, {}, .05).damaged.count(battery.id), "a direct jumper across a battery still reports overload");
    }
    // Two pins that carry the same name are one net without a wire.
    Document d;
    int r1 = d.addPart("resistor", {}, {0, 0}).id;
    int r2 = d.addPart("resistor", {}, {3000, 0}).id;
    int r3 = d.addPart("resistor", {}, {6000, 0}).id;
    Connectivity before;
    before.build(d);
    int netsBefore = before.numNets();
    d.labelPins({{r1, 0, "VBUS"}, {r2, 0, "VBUS"}}, "VBUS");
    Connectivity c;
    c.build(d);
    Connectivity physical;
    physical.buildForProject(d);
    check(physical.netOf(r1, 0) != physical.netOf(r2, 0), "identical labels do not act as physical jumpers");
    d.part(r1)->place[PCB] = d.part(r2)->place[PCB];
    physical.buildForProject(d);
    check(physical.netOf(r1, 1) != physical.netOf(r2, 1), "PCB pad overlaps cannot short the breadboard");
    d.part(r1)->place[PCB] = d.part(r1)->place[BB];
    int vbus = c.netOf(r1, 0);
    check(c.numNets() == netsBefore - 1, "two pins named the same are one net");
    check(c.netOf(r1, 0) == c.netOf(r2, 0), "named pins share their net");
    check(c.netName(vbus) == "VBUS", "the net takes the user's name");
    check(c.netLabelsOf(vbus).size() == 1 && c.netLabelsOf(vbus)[0] == "VBUS", "the net reports its label");
    bool routed = false;
    for (auto& rl : c.ratsnest(d, SCH))
        if (rl.net == vbus) routed = true;
    check(!routed, "a named net needs no ratsnest line");
    // Case-insensitive canonicalisation
    d.setNetLabel(r1, 1, "vbus");
    check(d.netLabel(r1, 1) == "VBUS", "net names are case-insensitive");
    d.setNetLabel(r1, 1, "");
    // A label that matches a power symbol joins that symbol's net.
    int gnd = d.addPart("ground", {{"net", "GND"}}, {9000, 0}).id;
    d.setNetLabel(r3, 0, "gnd");
    c.build(d);
    check(c.netOf(gnd, 0) == c.netOf(r3, 0), "a pin labelled GND joins the ground symbol's net");
    check(c.netName(c.netOf(r3, 0)) == "GND", "the symbol name wins over its label spelling");
    check(c.netDisplayName(c.netOf(r3, 0)).find("GND") != std::string::npos, "the ground net is displayed as GND");

    // A wired net can be named and renamed; clearing the label keeps the wire.
    Document w;
    int a = w.addPart("resistor", {}, {0, 0}).id;
    int b = w.addPart("resistor", {}, {3000, 0}).id;
    Wire wire;
    wire.id = w.newId();
    wire.view = SCH;
    wire.ends[0] = {a, 0};
    wire.ends[1] = {b, 0};
    wire.pts = {w.part(a)->pinPos(0, SCH), w.part(b)->pinPos(0, SCH)};
    w.wires.push_back(wire);
    Connectivity cw;
    cw.build(w);
    int wiredNet = cw.netOf(a, 0);
    // App owns the naming actions (they create undo steps and keep the panel in sync).
    App app;
    app.scratchSession = true;
    app.doc = w;
    app.doc.multiView = true;  // this fixture tests logical naming on a schematic wire
    app.ensureConn();
    int appNet = app.conn.netOf(a, 0);
    check(app.setNetName(appNet, "OUT"), "naming a wired net succeeds");
    app.ensureConn();
    int outNet = app.conn.netOf(a, 0);
    check(app.conn.netName(outNet) == "OUT", "the wired net takes the new name");
    check(app.conn.netPins(outNet).size() >= 2, "naming does not split the wired net");
    check(app.clearNetName(outNet), "clearing a net name succeeds");
    app.ensureConn();
    check(app.conn.netLabelsOf(app.conn.netOf(a, 0)).empty(), "the label is gone after clearing");
    check(app.conn.netOf(a, 0) == app.conn.netOf(b, 0), "the wire still holds the net together");
    // A symbol-named net cannot be renamed behind the symbol's back
    int g2 = app.doc.addPart("ground", {}, {6000, 0}).id;
    app.ensureConn();
    check(!app.setNetName(app.conn.netOf(g2, 0), "0V"), "a symbol-named net refuses a rename");

    // Selection covers the net's pins and its wire.
    app.view = SCH;
    app.ensureConn();
    app.selectNet(app.conn.netOf(a, 0));
    check(app.selParts.count(a) && app.selParts.count(b), "selecting a net selects its pins");
    check(!app.selWires.empty(), "selecting a net selects its wires");

    // Two labels on one net: displayed together, but netName stays one token.
    Document multi;
    int m1 = multi.addPart("resistor", {}, {0, 0}).id;
    int m2 = multi.addPart("resistor", {}, {3000, 0}).id;
    Wire mw;
    mw.id = multi.newId();
    mw.view = SCH;
    mw.ends[0] = {m1, 0};
    mw.ends[1] = {m2, 0};
    mw.pts = {multi.part(m1)->pinPos(0, SCH), multi.part(m2)->pinPos(0, SCH)};
    multi.wires.push_back(mw);
    multi.setNetLabel(m1, 0, "ALPHA");
    multi.setNetLabel(m2, 0, "BETA");
    Connectivity cm;
    cm.build(multi);
    int mn = cm.netOf(m1, 0);
    check(cm.netLabelsOf(mn).size() == 2, "a short between two named nets keeps both names");
    check(cm.netName(mn).find('/') == std::string::npos, "netName stays a single token");
    check(cm.netDisplayName(mn).find("ALPHA") != std::string::npos && cm.netDisplayName(mn).find("BETA") != std::string::npos,
          "the display name shows both labels");

    // Serialisation: labels survive a save/load, older files stay version 3.
    Document round;
    std::string err;
    check(round.deserialize(d.serialize(true), &err) && round.netLabel(r1, 0) == "VBUS",
          "net labels survive a save and load");
    Json j = Json::parse(d.serialize(true));
    check(j["format"].str() == "ProtoVirtuo" && j["version"].i() == 4,
          "the default save writes the native ProtoVirtuo v4 format");
    Document plain;
    plain.addPart("resistor", {}, {0, 0});
    Json plainJson = Json::parse(plain.serialize(true));
    check(plainJson["format"].str() == "ProtoVirtuo" && plainJson["version"].i() == 4,
          "a design without labels also writes native v4, not the legacy marker");
    Document hand;
    hand.deserialize(R"({"format":"designElectronics","version":4,"parts":[],"netLabels":[{"part":99,"pin":0,"name":"X"}]})", nullptr);
    check(hand.netLabels.empty(), "labels of unknown parts or pins are dropped");
    d.removePart(r2);
    check(d.netLabel(r2, 0).empty(), "deleting a part drops its labels");

    // netSel follows its pin when an edit shifts the net numbering (here: a breadboard
    // is inserted at the front of the parts list and adds many nets before ours).
    {
        App anchored;
        anchored.scratchSession = true;
        anchored.doc = w;
        anchored.ensureConn();
        anchored.selectNet(anchored.conn.netOf(a, 0));
        anchored.doc.addPart("breadboard", {{"size", "mini"}}, {0, 0});
        anchored.ensureConn();
        check(anchored.netSel >= 0 && anchored.conn.netOf(a, 0) == anchored.netSel,
              "the selected net follows its pin when net ids shift");
    }

    // A new project must not inherit names from the design that was open before.
    Document keep;
    keep.addPart("resistor", {}, {0, 0});
    keep.setNetLabel(keep.parts[0].id, 0, "STALE");
    keep.clear();
    check(keep.netLabels.empty(), "clear() drops the previous design's net names");
    Json cleared = Json::parse(keep.serialize(true));
    check(cleared["format"].str() == "ProtoVirtuo" && cleared["version"].i() == 4 && cleared["netLabels"].size() == 0,
          "a cleared design still writes native v4 with no saved labels");

    // Selection modifiers follow the setting, and pin-mode actions work on the selection.
    {
        App sel;
        sel.scratchSession = true;
        sel.in.mods = SDL_KMOD_LCTRL;
        sel.preferCtrlForParts = true;
        check(sel.selectionModifierMode() == 1, "Ctrl selects components with the default setting");
        sel.in.mods = SDL_KMOD_LSHIFT;
        check(sel.selectionModifierMode() == 2, "Shift selects pins with the default setting");
        sel.preferCtrlForParts = false;
        sel.in.mods = SDL_KMOD_LCTRL;
        check(sel.selectionModifierMode() == 2, "the setting swaps the modifiers (Ctrl = pins)");
        sel.in.mods = SDL_KMOD_LSHIFT;
        check(sel.selectionModifierMode() == 1, "the setting swaps the modifiers (Shift = components)");
        sel.in.mods = SDL_KMOD_NONE;
        check(sel.selectionModifierMode() == 0, "no modifier means a plain click");
    }
    {
        Document pd;
        int pr = pd.addPart("resistor", {}, {0, 0}).id;
        pd.setNetLabel(pr, 0, "P1");
        App app;
        app.scratchSession = true;
        app.doc = pd;
        app.ensureConn();
        app.selPins = {PinRef{pr, 0}};
        app.clearPinNames();
        check(app.doc.netLabel(pr, 0).empty(), "clearing pin names removes the label");
        app.selPins = {PinRef{pr, 0}, PinRef{pr, 1}};
        app.startNetFromPins();
        check(app.netPickMode && app.netPick.size() == 2 && app.rightTab == 2, "pin mode starts a net from the selection");
        check(app.selPins.empty(), "starting a net hands the pins to the naming flow");
    }

    // A user net called N1 must not make the generated names collide with it.
    Document clash;
    int c1 = clash.addPart("resistor", {}, {0, 0}).id;
    int c2 = clash.addPart("resistor", {}, {3000, 0}).id;
    clash.setNetLabel(c1, 0, "N1");
    Connectivity cc;
    cc.build(clash);
    int named = 0;
    for (int n = 0; n < cc.numNets(); n++)
        if (cc.netName(n) == "N1") named++;
    check(named == 1, "generated net names skip a name the user already used");
    check(cc.netOf(c2, 0) != cc.netOf(c1, 0), "the user's N1 stays its own net");
}
