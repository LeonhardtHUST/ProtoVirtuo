// designElectronics — return-path analysis.
//
// While a circuit runs, the simulator exposes the current each part pushes into each
// net (SimResult::partNetCurrent). From those currents this file answers "where does
// the current that leaves this net go on its way to ground?", decomposes the flow into
// branches, spreads the flow inside each net over the actual wires (a small Laplacian
// solve per net, so parallel paths split like resistors instead of all-or-nothing) and
// highlights the wires on the canvas — the biggest branch brighter than the rest.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <queue>
#include <set>
#include <unordered_map>
#include <vector>

#include "app.h"
#include "i18n.h"
#include "tools.h"

namespace {

constexpr double kAmpEps = 1e-9;
constexpr float kPinTol = 15.f;   // pins within this distance touch (same as doc.cpp)
constexpr int kMaxSolveNodes = 320;  // a wire graph larger than this is not analysed visually

std::string fmtCurrent(double amps) {
    double m = std::fabs(amps);
    if (m >= 1.0) return num(amps, 2) + " A";
    if (m >= 1e-3) return num(amps * 1e3, 1) + " mA";
    if (m >= 1e-6) return num(amps * 1e6, 0) + " µA";
    return num(amps * 1e9, 0) + " nA";
}

// Dense solver for the per-net Laplacian. The diagonal leak added by the caller keeps
// it invertible, so a net that is not perfectly balanced still gets a stable answer.
std::vector<double> solveDense(std::vector<double> A, std::vector<double> b, int n) {
    for (int c = 0; c < n; c++) {
        int piv = c;
        for (int r = c + 1; r < n; r++)
            if (std::fabs(A[(size_t)r * n + c]) > std::fabs(A[(size_t)piv * n + c])) piv = r;
        if (std::fabs(A[(size_t)piv * n + c]) < 1e-20) continue;
        if (piv != c) {
            for (int k = 0; k < n; k++) std::swap(A[(size_t)c * n + k], A[(size_t)piv * n + k]);
            std::swap(b[(size_t)c], b[(size_t)piv]);
        }
        double d = A[(size_t)c * n + c];
        for (int r = c + 1; r < n; r++) {
            double f = A[(size_t)r * n + c] / d;
            if (f == 0) continue;
            for (int k = c; k < n; k++) A[(size_t)r * n + k] -= f * A[(size_t)c * n + k];
            b[(size_t)r] -= f * b[(size_t)c];
        }
    }
    std::vector<double> x((size_t)n, 0);
    for (int r = n - 1; r >= 0; r--) {
        double s = b[(size_t)r];
        for (int k = r + 1; k < n; k++) s -= A[(size_t)r * n + k] * x[(size_t)k];
        double d = A[(size_t)r * n + r];
        x[(size_t)r] = std::fabs(d) < 1e-20 ? 0 : s / d;
    }
    return x;
}

struct UF {
    std::vector<int> p;
    explicit UF(int n) : p((size_t)n) { for (int i = 0; i < n; i++) p[(size_t)i] = i; }
    int find(int x) { while (p[(size_t)x] != x) { p[(size_t)x] = p[(size_t)p[(size_t)x]]; x = p[(size_t)x]; } return x; }
    void unite(int a, int b) { a = find(a); b = find(b); if (a != b) p[(size_t)b] = a; }
};

// One current-carrying connection from net A to net B through a part.
struct NetEdge {
    int part = -1;
    int from = -1, to = -1;
    double current = 0;  // amps, always > 0
};

// ---- per-net wire graph: nodes on the wires, edges are wire pieces, current is
// carried by conductances proportional to 1/length (so a 30 mil and a 60 mil parallel
// run take 2:1, not 100:0). ---------------------------------------------------------
struct WireGraph {
    struct Seg { int u = -1, v = -1, wire = -1; double g = 0; };
    std::vector<Vec2> nodes;
    std::vector<Seg> segs;
    std::vector<std::pair<int, int>> joins;  // ideal connections (buses, pin contact, labels)

    int nodeAt(Vec2 p, float tol) {
        for (size_t i = 0; i < nodes.size(); i++)
            if (dist(nodes[i], p) <= tol) return (int)i;
        nodes.push_back(p);
        return (int)nodes.size() - 1;
    }
    void addSeg(int u, int v, int wire, float len) {
        if (u == v) return;
        segs.push_back({u, v, wire, 1.0 / std::max(1.0, (double)len)});
    }
    void join(int a, int b) { if (a >= 0 && b >= 0 && a != b) joins.push_back({a, b}); }
};

// Adds the wires of `net` in one view to the graph. Returns the node of every pin that
// lies on a wire (or is otherwise part of this physical connection).
void buildWireGraph(const Document& doc, const Connectivity& conn, int net, int view, WireGraph& g,
                    std::map<std::pair<int, int>, int>& pinNode, std::vector<int>& wires) {
    std::vector<std::pair<int, int>> pins;
    for (auto& pr : conn.netPins(net)) {
        const PartInst* p = doc.part(pr.part);
        if (!p || !p->def || !p->inView(view)) continue;
        if (pr.pin < 0 || pr.pin >= (int)p->def->pins.size()) continue;
        pins.push_back({pr.part, pr.pin});
    }
    // wire vertices and the pin points themselves
    for (auto& w : doc.wires) {
        if (w.view != view || w.pts.size() < 2) continue;
        if (conn.wireNet(w.id) != net) continue;
        wires.push_back(w.id);
        std::vector<int> vn;
        for (auto& pt : w.pts) vn.push_back(g.nodeAt(pt, 6.f));
        // A pin in the middle of a segment cuts the segment there, so current enters and
        // leaves at the right point instead of jumping to the nearest vertex.
        for (size_t i = 0; i + 1 < w.pts.size(); i++) {
            Vec2 a = w.pts[i], b = w.pts[i + 1];
            float len = dist(a, b);
            if (len < 1e-3f) continue;
            std::vector<std::pair<float, int>> cuts;
            for (auto& pn : pins) {
                Vec2 p = doc.part(pn.first)->pinPos(pn.second, view);
                float t = dot(p - a, b - a) / (len * len);
                if (t <= 0.02f || t >= 0.98f) continue;
                Vec2 q = a + (b - a) * t;
                if (dist(q, p) > 8.f) continue;
                cuts.push_back({t, g.nodeAt(q, 4.f)});
            }
            std::sort(cuts.begin(), cuts.end());
            int u = vn[i];
            float prevT = 0;
            for (auto& cut : cuts) {
                if (cut.second == u) { prevT = cut.first; continue; }
                g.addSeg(u, cut.second, w.id, (cut.first - prevT) * len);
                u = cut.second;
                prevT = cut.first;
            }
            g.addSeg(u, vn[i + 1], w.id, (1.f - prevT) * len);
        }
    }
    if (wires.empty()) return;
    // pins themselves (a pin is a node even when it sits on a bus rather than a wire)
    for (auto& pn : pins) {
        const PartInst* p = doc.part(pn.first);
        pinNode[pn] = g.nodeAt(p->pinPos(pn.second, view), kPinTol);
    }
    // ideal connections inside one part (breadboard rows, header strips…)
    for (auto& p : doc.parts) {
        if (!p.inView(view) || !p.def) continue;
        for (auto& bus : p.def->buses) {
            int first = -1;
            for (int pin : bus) {
                auto it = pinNode.find({p.id, pin});
                if (it == pinNode.end()) continue;
                if (first < 0) first = it->second;
                else g.join(first, it->second);
            }
        }
    }
    // parts plugged straight into each other (pin on pin)
    for (size_t i = 0; i < pins.size(); i++)
        for (size_t j = i + 1; j < pins.size(); j++) {
            const PartInst* pa = doc.part(pins[i].first);
            const PartInst* pb = doc.part(pins[j].first);
            if (dist(pa->pinPos(pins[i].second, view), pb->pinPos(pins[j].second, view)) < kPinTol)
                g.join(pinNode[pins[i]], pinNode[pins[j]]);
        }
    // net labels are logical shorts: current may cross them without a wire
    std::map<std::string, int> byName;
    for (auto& pn : pins) {
        std::string name = doc.netLabel(pn.first, pn.second);
        if (name.empty()) continue;
        auto it = byName.find(name);
        if (it == byName.end()) byName[name] = pinNode[pn];
        else g.join(it->second, pinNode[pn]);
    }
}

// Solves the wire graph of one net and adds the current of each wire to `out`.
void flowNet(const Document& doc, const Connectivity& conn, const SimResult& sim, int net, int view,
             std::map<int, float>& out) {
    WireGraph g;
    std::map<std::pair<int, int>, int> pinNode;
    std::vector<int> wires;
    buildWireGraph(doc, conn, net, view, g, pinNode, wires);
    if (wires.empty() || g.nodes.size() < 2) return;

    UF uf((int)g.nodes.size());
    for (auto& j : g.joins) uf.unite(j.first, j.second);
    std::map<int, int> compact;
    std::vector<int> nodeId(g.nodes.size(), -1);
    int count = 0;
    for (size_t i = 0; i < g.nodes.size(); i++) {
        int r = uf.find((int)i);
        auto it = compact.find(r);
        if (it == compact.end()) { compact[r] = count; nodeId[i] = count; count++; }
        else nodeId[i] = it->second;
    }
    if (count == 0 || count > kMaxSolveNodes) return;

    struct E { int u, v, wire; double g; };
    std::vector<E> edges;
    std::vector<double> inject((size_t)count, 0.0);
    for (auto& s : g.segs) {
        int u = nodeId[(size_t)s.u], v = nodeId[(size_t)s.v];
        if (u == v) continue;
        edges.push_back({u, v, s.wire, s.g});
    }
    // current enters/leaves this net at the pins of each part; a part with several pins
    // on the net has no unique split, so its current is shared evenly between them.
    for (auto& kv : sim.partNetCurrent) {
        auto it = kv.second.find(net);
        if (it == kv.second.end() || std::fabs(it->second) < kAmpEps) continue;
        const PartInst* p = doc.part(kv.first);
        if (!p || !p->def || !p->inView(view)) continue;
        std::vector<int> nodes;
        for (int pin = 0; pin < (int)p->def->pins.size(); pin++) {
            if (conn.netOf(p->id, pin) != net) continue;
            auto pn = pinNode.find({p->id, pin});
            if (pn != pinNode.end()) nodes.push_back(nodeId[(size_t)pn->second]);
        }
        if (nodes.empty()) continue;
        double share = it->second / (double)nodes.size();
        for (int nd : nodes) inject[(size_t)nd] += share;
    }

    std::vector<double> A((size_t)count * count, 0.0), b(inject);
    for (auto& e : edges) {
        A[(size_t)e.u * count + e.u] += e.g;
        A[(size_t)e.v * count + e.v] += e.g;
        A[(size_t)e.u * count + e.v] -= e.g;
        A[(size_t)e.v * count + e.u] -= e.g;
    }
    for (int i = 0; i < count; i++) A[(size_t)i * count + i] += 1e-9;  // leak: never singular
    std::vector<double> phi = solveDense(std::move(A), std::move(b), count);
    for (auto& e : edges) {
        double amps = e.g * (phi[(size_t)e.u] - phi[(size_t)e.v]);
        if (std::fabs(amps) < kAmpEps) continue;
        // A wire is a chain of segments; report the most loaded one (its sign follows
        // pts.front() → pts.back()), not the sum, which would count every segment.
        float& slot = out[e.wire];
        if (std::fabs(amps) > std::fabs(slot)) slot = (float)amps;
    }
}

// One residual edge of the widest-path flow used to split the branches.
struct FlowEdge {
    int to = -1, rev = -1;
    double cap = 0;
    int part = -1;  // the part this direction belongs to (-1 on reverse edges)
};

}  // namespace

ReturnPath analyseReturnPath(const Document& doc, const Connectivity& conn, const SimResult& sim, int net) {
    ReturnPath r;
    r.net = net;
    r.gnd = sim.gndNet;
    if (net < 0 || net >= conn.numNets()) { r.message = tr("flow.no_net"); return r; }
    if (!sim.ran || !sim.currentsValid) { r.message = tr("flow.not_running"); return r; }
    if (sim.gndNet < 0 || sim.gndNet >= conn.numNets()) { r.message = tr("flow.no_gnd"); return r; }
    if (net == sim.gndNet) { r.message = tr("flow.no_current"); return r; }

    // ---- device graph: current leaves the net that sources it and enters the one it
    // sinks into. A multi-terminal part is split greedily between its nets. ----
    std::vector<NetEdge> edges;
    for (auto& kv : sim.partNetCurrent) {
        if (!doc.part(kv.first)) continue;
        std::vector<std::pair<int, double>> src, dst;  // (net, amps)
        for (auto& n : kv.second) {
            if (n.second < -kAmpEps) src.push_back({n.first, -n.second});
            else if (n.second > kAmpEps) dst.push_back({n.first, n.second});
        }
        std::sort(src.begin(), src.end(), [](auto& a, auto& b) { return a.second > b.second; });
        std::sort(dst.begin(), dst.end(), [](auto& a, auto& b) { return a.second > b.second; });
        size_t si = 0, di = 0;
        while (si < src.size() && di < dst.size()) {
            double amps = std::min(src[si].second, dst[di].second);
            if (amps > kAmpEps) edges.push_back({kv.first, src[si].first, dst[di].first, amps});
            src[si].second -= amps;
            dst[di].second -= amps;
            if (src[si].second <= kAmpEps) si++;
            if (dst[di].second <= kAmpEps) di++;
        }
    }
    if (edges.empty()) { r.message = tr("flow.no_current"); return r; }

    // ---- widest-path decomposition from the selected net to the reference net ----
    int nodes = conn.numNets();
    std::vector<std::vector<FlowEdge>> g((size_t)nodes);
    for (auto& e : edges) {
        if (e.from < 0 || e.to < 0 || e.from >= nodes || e.to >= nodes) continue;
        FlowEdge f{e.to, (int)g[(size_t)e.to].size(), e.current, e.part};
        FlowEdge rev{e.from, (int)g[(size_t)e.from].size(), 0.0, -1};
        g[(size_t)e.from].push_back(f);
        g[(size_t)e.to].push_back(rev);
    }
    struct Br { std::vector<int> parts, nets; double current = 0; };
    std::vector<Br> found;
    double total = 0;
    for (int round = 0; round < 512; round++) {
        std::vector<double> best((size_t)nodes, -1.0);
        std::vector<int> prevV((size_t)nodes, -1), prevE((size_t)nodes, -1);
        std::priority_queue<std::pair<double, int>> pq;
        best[(size_t)net] = 1e300;
        pq.push({best[(size_t)net], net});
        while (!pq.empty()) {
            auto [b, v] = pq.top();
            pq.pop();
            if (b < best[(size_t)v] - 1e-18) continue;
            for (int i = 0; i < (int)g[(size_t)v].size(); i++) {
                auto& e = g[(size_t)v][(size_t)i];
                if (e.cap <= kAmpEps || e.to < 0) continue;
                double nb = std::min(b, e.cap);
                if (nb > best[(size_t)e.to] + 1e-18) {
                    best[(size_t)e.to] = nb;
                    prevV[(size_t)e.to] = v;
                    prevE[(size_t)e.to] = i;
                    pq.push({nb, e.to});
                }
            }
        }
        if (best[(size_t)sim.gndNet] <= kAmpEps) break;
        double push = best[(size_t)sim.gndNet];
        Br br;
        br.current = push;
        int v = sim.gndNet;
        std::vector<int> pathNets{v};
        while (v != net && prevV[(size_t)v] >= 0) {
            int u = prevV[(size_t)v];
            auto& e = g[(size_t)u][(size_t)prevE[(size_t)v]];
            if (e.part >= 0) br.parts.push_back(e.part);
            g[(size_t)u][(size_t)prevE[(size_t)v]].cap -= push;
            g[(size_t)v][(size_t)e.rev].cap += push;
            v = u;
            pathNets.push_back(v);
        }
        std::reverse(pathNets.begin(), pathNets.end());
        std::reverse(br.parts.begin(), br.parts.end());
        br.nets = pathNets;
        found.push_back(std::move(br));
        total += push;
        if (found.size() >= 256) break;
    }
    if (found.empty() || total <= kAmpEps) { r.message = tr("flow.no_current"); return r; }
    // Merge augmentations that took the same path, then report the biggest first.
    std::map<std::vector<int>, int> byParts;
    for (auto& b : found) {
        auto it = byParts.find(b.parts);
        if (it == byParts.end()) {
            byParts[b.parts] = (int)r.branches.size();
            ReturnBranch rb;
            rb.current = (float)b.current;
            rb.parts = b.parts;
            rb.nets = b.nets;
            rb.part = b.parts.empty() ? -1 : b.parts.front();
            r.branches.push_back(rb);
        } else {
            r.branches[(size_t)it->second].current += (float)b.current;
        }
        for (int n : b.nets) r.nets.insert(n);
        for (int p : b.parts) r.parts.insert(p);
    }
    std::sort(r.branches.begin(), r.branches.end(), [](const ReturnBranch& a, const ReturnBranch& b) {
        return a.current > b.current;
    });
    r.total = (float)total;
    r.maxCurrent = r.branches.empty() ? 0.f : r.branches.front().current;

    // ---- current through the wires: one Laplacian per net and view ----
    // A large design can put many nets on the paths; the overlay only needs the ones
    // near the selected branch, so cap the work (the legend still shows the totals).
    int budget = 32;
    for (int n : r.nets) {
        if (budget-- <= 0) break;
        for (int v = 0; v < NUM_VIEWS; v++) flowNet(doc, conn, sim, n, v, r.wireCurrent);
    }
    float bestWire = 0;
    for (auto& kv : r.wireCurrent) {
        if (std::fabs(kv.second) > bestWire) { bestWire = std::fabs(kv.second); r.maxWire = kv.first; }
    }
    for (auto& b : r.branches) {
        for (int n : b.nets) {
            for (auto& w : doc.wires) {
                if (conn.wireNet(w.id) != n) continue;
                auto it = r.wireCurrent.find(w.id);
                if (it == r.wireCurrent.end()) continue;
                if (b.wire < 0 || std::fabs(it->second) > std::fabs(r.wireCurrent[b.wire])) b.wire = w.id;
            }
        }
    }
    (void)bestWire;
    for (auto& b : r.branches) {
        for (int n : b.nets) r.netCurrent[n] += b.current;
    }
    if (r.wireCurrent.empty()) { r.message = tr("flow.no_wires"); return r; }
    r.ok = true;
    return r;
}

// ---------------------------------------------------------------------------
// Canvas overlay: glowing wires, dots moving in the current direction, and a badge
// with the current on the biggest branch.
// ---------------------------------------------------------------------------

void App::drawReturnPathOverlay(int v, const Camera& c, float zoom) {
    if (!returnPathOn || !returnPath.ok || !simOn || v == PCB) return;
    float s = ui.s;
    float t = (float)SDL_GetTicks() / 1000.f;
    auto walkDots = [&](const std::vector<Vec2>& pts, float spacing, float phase, float radius, uint32_t col) {
        float acc = 0, next = phase;
        for (size_t i = 0; i + 1 < pts.size(); i++) {
            Vec2 a = pts[i], b = pts[i + 1];
            float len = dist(a, b);
            if (len < 0.5f) continue;
            while (next <= acc + len) {
                float u = (next - acc) / len;
                g.fillCircle(a + (b - a) * u, radius, col);
                next += spacing;
            }
            acc += len;
        }
    };
    // The biggest return branch can be wired in another view; mark the most loaded
    // wire of *this* view, which is the same branch as far as the user can see.
    int viewMaxWire = -1;
    double viewMax = 0;
    for (auto& kv : returnPath.wireCurrent) {
        const Wire* w = doc.wire(kv.first);
        if (!w || w->view != v) continue;
        if (std::fabs(kv.second) > viewMax) { viewMax = std::fabs(kv.second); viewMaxWire = kv.first; }
    }
    for (auto& kv : returnPath.wireCurrent) {
        const Wire* w = doc.wire(kv.first);
        if (!w || w->view != v || w->pts.size() < 2) continue;
        double amps = kv.second;
        if (std::fabs(amps) < 1e-8) continue;
        std::vector<Vec2> pts;
        for (auto& p : w->pts) pts.push_back(c.pan + p * zoom);
        bool isMax = kv.first == viewMaxWire;
        float strength = std::clamp((float)(std::log10(std::fabs(amps) / 1e-6 + 1.0) / 3.0), 0.18f, 1.0f);
        uint32_t base = isMax ? rgba(255, 168, 40) : rgba(0, 200, 255);
        // glow + core
        g.polyline(pts, (14 + 16 * strength) * s + (isMax ? 10 * s : 0), withAlpha(base, isMax ? 90 : 55));
        g.polyline(pts, (4 + 6 * strength) * s, withAlpha(base, isMax ? 230 : 160));
        // dots run along the wire in the direction the current actually flows
        std::vector<Vec2> dir = pts;
        if (amps < 0) std::reverse(dir.begin(), dir.end());
        float spacing = std::max(30.f * s, 40.f);
        float phase = std::fmod(t * 110.f * s, spacing);
        walkDots(dir, spacing, phase, (isMax ? 4.5f : 3.f) * s, isMax ? rgba(255, 245, 210, 240) : rgba(235, 252, 255, 220));
        // the biggest return branch carries a current badge
        if (isMax) {
            Vec2 mid = dir[dir.size() / 2];
            std::string txt = fmtCurrent(amps);
            float px = 12.5f * s;
            float tw = g.textWidth(txt, px, FONT_MONO);
            Rect box(mid.x + 12 * s, mid.y + 10 * s, tw + 22 * s, 24 * s);
            if (box.r() > rCanvas.r() - 6 * s) box.x = mid.x - box.w - 12 * s;
            g.fillRoundRect(box, 7 * s, rgba(38, 32, 18, 235));
            g.strokeRoundRect(box, 7 * s, std::max(1.f, s), withAlpha(base, 230));
            g.text({box.x + 11 * s, box.center().y}, txt, px, rgba(255, 238, 200), 0, FONT_MONO);
        }
    }
}

// ---------------------------------------------------------------------------
// Status pill under the simulation badge
// ---------------------------------------------------------------------------

void App::drawReturnPathLegend(Rect c, float& y) {
    if (!returnPathOn) return;
    ensureConn();
    float s = ui.s;
    std::vector<std::string> lines;
    bool good = returnPath.ok;
    if (!good) {
        std::string msg = returnPath.message.empty() ? tr("flow.no_net") : returnPath.message;
        lines.push_back(tr("flow.heading") + "  ·  " + msg);
    } else {
        lines.push_back(tr("flow.heading") + "  ·  " + trf("flow.sel_net", {conn.netDisplayName(returnPath.net)}));
        lines.push_back(trf("flow.total", {fmtCurrent(returnPath.total)}));
        if (!returnPath.branches.empty()) {
            std::string chain;
            const ReturnBranch& b = returnPath.branches.front();
            for (size_t i = 0; i < b.parts.size(); i++) {
                const PartInst* p = doc.part(b.parts[i]);
                chain += (i ? " → " : "") + (p ? p->label : std::string("?"));
            }
            if (chain.empty()) chain = tr("flow.branch");
            chain += " " + tr("flow.to_gnd");
            lines.push_back(trf("flow.max_branch", {chain + "  ·  " + fmtCurrent(b.current)}));
        }
    }
    for (auto& line : lines) {
        float px = 12.5f * s;
        float w = g.textWidth(line, px) + 26 * s;
        if (w > c.w - 30 * s) w = c.w - 30 * s;
        Rect box(c.x + 12 * s, y, w, 25 * s);
        g.fillRoundRect(box, 12 * s, good ? rgba(20, 96, 120, 235) : rgba(100, 104, 112, 225));
        std::string shown = g.textWidth(line, px) > box.w - 20 * s ? g.ellipsize(line, px, box.w - 20 * s) : line;
        g.text({box.x + 13 * s, box.center().y}, shown, px, rgba(255, 255, 255), 0);
        y += 29 * s;
    }
}

// ---------------------------------------------------------------------------
// Self-test
// ---------------------------------------------------------------------------

void runReturnPathTests(const TestFn& check) {
    printf("Return-path analysis\n");
    Document d;
    auto pin = [&](int id, const char* name) {
        const PartInst* p = d.part(id);
        return p && p->def ? p->def->pinIndex(name) : -1;
    };
    int bat = d.addPart("battery", {{"voltage", "9"}}, {0, 0}).id;
    int res = d.addPart("resistor", {{"resistance", "220"}}, {3000, 0}).id;
    int led = d.addPart("led", {{"color", "Red"}}, {6000, 0}).id;
    auto wire = [&](int a, const char* pa, int b, const char* pb) {
        Wire w;
        w.id = d.newId();
        w.view = SCH;
        w.ends[0] = {a, pin(a, pa)};
        w.ends[1] = {b, pin(b, pb)};
        w.pts = {d.part(a)->pinPos(w.ends[0].pin, SCH), d.part(b)->pinPos(w.ends[1].pin, SCH)};
        d.wires.push_back(w);
        return w.id;
    };
    int feedWire = wire(bat, "plus", res, "pin0");
    int ledWire = wire(res, "pin1", led, "anode");
    int returnWire = wire(led, "cathode", bat, "minus");
    (void)feedWire;
    Connectivity conn;
    conn.build(d);
    SimResult sim = simulate(d, conn, {}, 0.2);
    check(sim.currentsValid, "a simulated circuit exposes per-part currents");
    check(sim.gndNet >= 0, "the simulated circuit has a reference net");
    // KCL: every net's injections add up to zero
    std::map<int, double> sum;
    for (auto& kv : sim.partNetCurrent)
        for (auto& n : kv.second) sum[n.first] += n.second;
    double worst = 0;
    for (auto& kv : sum) worst = std::max(worst, std::fabs(kv.second));
    check(worst < 1e-6, "the replayed currents obey KCL at every net");
    int batPlus = conn.netOf(bat, pin(bat, "plus"));
    int ledAnode = conn.netOf(led, pin(led, "anode"));
    double batCurrent = sim.partNetCurrent[bat][batPlus];
    double ledCurrent = std::fabs(sim.partNetCurrent[led][ledAnode]);
    check(batCurrent > 0.02 && batCurrent < 0.05, "battery current is right for 9V through 220Ω and an LED");
    check(std::fabs(batCurrent - ledCurrent) < 2e-3, "the battery and the LED carry the same series current");

    ReturnPath rp = analyseReturnPath(d, conn, sim, ledAnode);
    if (!rp.ok) printf("    return path: %s\n", rp.message.c_str());
    check(rp.ok, "the return path from the LED anode to GND is found");
    check(rp.total > 0.02 && rp.total < 0.05, "the return current matches the series current");
    check(!rp.branches.empty() && rp.maxWire >= 0, "a biggest return branch and wire are reported");
    check(rp.wireCurrent.count(ledWire) && std::fabs(rp.wireCurrent[ledWire]) > 0.02,
          "the wire from the resistor into the LED carries the current");
    check(rp.wireCurrent.count(returnWire) && std::fabs(rp.wireCurrent[returnWire]) > 0.02,
          "the return wire into the battery carries the current");
    check(rp.wireCurrent.count(ledWire) == 0 || rp.wireCurrent[ledWire] > 0,
          "wire current is signed along the way the current flows");
    check(!analyseReturnPath(d, conn, SimResult(), ledAnode).ok, "an idle simulation has no return path");
    check(analyseReturnPath(d, conn, sim, -1).message == tr("flow.no_net"), "no selected net is reported");
    // A circuit where current cannot reach ground: the resistor's far end floats.
    Document open;
    int b2 = open.addPart("battery", {{"voltage", "9"}}, {0, 0}).id;
    int r2 = open.addPart("resistor", {{"resistance", "220"}}, {3000, 0}).id;
    Wire ow;
    ow.id = open.newId();
    ow.view = SCH;
    ow.ends[0] = {b2, open.part(b2)->def->pinIndex("plus")};
    ow.ends[1] = {r2, open.part(r2)->def->pinIndex("pin0")};
    ow.pts = {open.part(b2)->pinPos(ow.ends[0].pin, SCH), open.part(r2)->pinPos(ow.ends[1].pin, SCH)};
    open.wires.push_back(ow);
    Connectivity c2;
    c2.build(open);
    SimResult s2 = simulate(open, c2, {}, 0.1);
    int rNet = c2.netOf(r2, open.part(r2)->def->pinIndex("pin1"));
    ReturnPath none = analyseReturnPath(open, c2, s2, rNet);
    check(!none.ok && none.message == tr("flow.no_current"), "a net with no path to GND reports no current");
}
