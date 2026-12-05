// designElectronics — breadboard autorouter.
//
// Routes the connections a breadboard view is still missing (one jumper wire per
// ratsnest pair) as neat orthogonal runs on the breadboard grid: around part bodies,
// other nets' pins and hand-drawn wires, preferring short paths with few bends and
// crossings. Wires it made itself are re-laid on the next run (Wire::autorouted), the
// rest stay put and become obstacles.
#include <algorithm>
#include <cmath>
#include <map>
#include <queue>
#include <set>
#include <vector>
#include <cstdlib>

#include "i18n.h"
#include "tools.h"

namespace {

constexpr float kPitch = 50.f;  // half the 100 mil hole pitch: routes may pass between holes
constexpr int kMargin = 12;     // cells of head-room around the two pins
constexpr int kMaxCells = 120000;  // ~8 MB of A* state at most; a full breadboard is ~10k

struct Occ {
    int hNet = -1, vNet = -1;  // which net runs through this cell horizontally / vertically
    bool corner = false;       // another wire bends or ends here
    float body = 0;            // cost of crossing a part body
    bool pinOther = false;     // another net's pin (a hole) sits here
};

struct Search {
    int x0 = 0, y0 = 0, w = 0, h = 0;
    std::vector<Occ> occ;
    bool in(int x, int y) const { return x >= x0 && y >= y0 && x < x0 + w && y < y0 + h; }
    Occ& at(int x, int y) { return occ[(size_t)((y - y0) * w + (x - x0))]; }
    const Occ& at(int x, int y) const { return occ[(size_t)((y - y0) * w + (x - x0))]; }
    Vec2 pos(int x, int y) const { return Vec2((float)x * kPitch, (float)y * kPitch); }
    int cx(float wx) const { return (int)std::lround(wx / kPitch); }
    int cy(float wy) const { return (int)std::lround(wy / kPitch); }
};

void addNet(int& slot, int net) { slot = slot == -1 || slot == net ? net : -2; }

const int DX[4] = {1, 0, -1, 0};
const int DY[4] = {0, 1, 0, -1};

struct Node {
    float f = 0;
    int state = 0;
    bool operator<(const Node& o) const { return f > o.f; }
};

// Costs are relaxed on the second attempt: a run that would be ugly beats no wire.
struct Costs {
    float turn = 6, body = 25, ownBody = 6, alongOther = 40, alongSame = 3, across = 2, corner = 4;
    void relax() {
        turn *= 0.25f;
        body *= 0.25f;
        ownBody *= 0.25f;
        alongOther *= 0.25f;
        alongSame *= 0.25f;
        across *= 0.25f;
        corner *= 0.25f;
    }
};

class BbRouter {
public:
    BbRouter(const Document& doc, const Connectivity& conn, const std::map<int, int>& wireNet, int net, int skipWire,
             Costs costs)
        : doc_(doc), conn_(conn), wireNet_(wireNet), net_(net), skipWire_(skipWire), costs_(costs) {}

    // Builds the occupancy window around the two pins. False when the run is out of
    // reach (a huge window or a pin that is not on the breadboard).
    bool prepare(Vec2 a, Vec2 b) {
        a_ = a;
        b_ = b;
        int ax = S_.cx(a.x), ay = S_.cy(a.y), bx = S_.cx(b.x), by = S_.cy(b.y);
        S_.x0 = std::min(ax, bx) - kMargin;
        S_.y0 = std::min(ay, by) - kMargin;
        S_.w = std::abs(ax - bx) + 2 * kMargin + 1;
        S_.h = std::abs(ay - by) + 2 * kMargin + 1;
        if ((long)S_.w * S_.h > kMaxCells) return false;
        S_.occ.assign((size_t)S_.w * S_.h, Occ());
        start_ = (ay - S_.y0) * S_.w + (ax - S_.x0);
        goal_ = (by - S_.y0) * S_.w + (bx - S_.x0);

        // part bodies and pins of other nets
        for (auto& p : doc_.parts) {
            if (!p.inView(BB) || !p.def) continue;
            if (!p.def->isBreadboard && !p.def->isBoard) {
                Rect r = p.worldBounds(BB);
                bool mine = p.id == paId_ || p.id == pbId_;
                int xa = std::max(S_.x0, S_.cx(r.x + 10)), xb = std::min(S_.x0 + S_.w - 1, S_.cx(r.r() - 10));
                int ya = std::max(S_.y0, S_.cy(r.y + 10)), yb = std::min(S_.y0 + S_.h - 1, S_.cy(r.b() - 10));
                for (int y = ya; y <= yb; y++)
                    for (int x = xa; x <= xb; x++) {
                        Vec2 q = S_.pos(x, y);
                        if (r.inset(10).contains(q)) S_.at(x, y).body = std::max(S_.at(x, y).body, mine ? costs_.ownBody : costs_.body);
                    }
            }
            for (size_t i = 0; i < p.def->pins.size(); i++) {
                int pn = conn_.netOf(p.id, (int)i);
                if (pn == net_ && net_ >= 0) continue;
                int x = S_.cx(p.pinPos((int)i, BB).x), y = S_.cy(p.pinPos((int)i, BB).y);
                if (S_.in(x, y)) S_.at(x, y).pinOther = true;
            }
        }
        // other wires: remember which net runs along each cell, and where wires bend/end
        for (auto& wr : doc_.wires) {
            if (wr.view != BB || wr.id == skipWire_ || wr.pts.size() < 2) continue;
            auto it = wireNet_.find(wr.id);
            int on = it == wireNet_.end() ? -1 : it->second;
            for (size_t i = 0; i + 1 < wr.pts.size(); i++) {
                Vec2 p = wr.pts[i], q = wr.pts[i + 1];
                bool horiz = std::fabs(p.y - q.y) < 1, vert = std::fabs(p.x - q.x) < 1;
                float len = dist(p, q);
                int n = std::max(1, (int)std::ceil(len / (kPitch / 2)));
                for (int k = 0; k <= n; k++) {
                    Vec2 t = p + (q - p) * ((float)k / (float)n);
                    int x = S_.cx(t.x), y = S_.cy(t.y);
                    if (!S_.in(x, y)) continue;
                    Occ& c = S_.at(x, y);
                    if (horiz || !vert || !horiz) addNet(c.hNet, on);  // diagonals count both ways
                    if (vert || !horiz) addNet(c.vNet, on);
                }
            }
            for (size_t i = 0; i < wr.pts.size(); i++) {
                int x = S_.cx(wr.pts[i].x), y = S_.cy(wr.pts[i].y);
                if (S_.in(x, y)) S_.at(x, y).corner = true;
            }
        }
        return true;
    }

    void setPins(int pa, int pb) { paId_ = pa; pbId_ = pb; }

    bool route(std::vector<Vec2>& out) {
        const int W = S_.w, H = S_.h;
        auto sid = [&](int x, int y, int d) { return (((y - S_.y0) * W + (x - S_.x0)) * 5) + d; };
        int ax = start_ % W + S_.x0, ay = start_ / W + S_.y0;
        int bx = goal_ % W + S_.x0, by = goal_ / W + S_.y0;
        auto heur = [&](int x, int y) { return (float)(std::abs(bx - x) + std::abs(by - y)); };
        size_t nst = (size_t)W * H * 5;
        std::vector<float> cost(nst, 1e30f);
        std::vector<int> from(nst, -1);
        std::priority_queue<Node> pq;
        cost[(size_t)sid(ax, ay, 4)] = 0;
        pq.push({heur(ax, ay), sid(ax, ay, 4)});
        int found = -1, expanded = 0;
        auto otherNet = [&](int slot) { return slot != -1 && !(slot == net_ && net_ >= 0); };
        while (!pq.empty() && expanded < 300000) {
            Node nd = pq.top();
            pq.pop();
            int s = nd.state, d = s % 5;
            int cell = s / 5;
            int x = cell % W + S_.x0, y = cell / W + S_.y0;
            float c = cost[(size_t)s];
            if (nd.f - heur(x, y) > c + 1e-3f) continue;
            expanded++;
            if (x == bx && y == by) { found = s; break; }
            for (int k = 0; k < 4; k++) {
                if (d != 4 && k == (d + 2) % 4) continue;  // no U-turn
                int nx = x + DX[k], ny = y + DY[k];
                if (!S_.in(nx, ny)) continue;
                bool goal = nx == bx && ny == by;
                const Occ& o = S_.at(nx, ny);
                if (o.pinOther && !goal) continue;
                float step = 1.f + o.body;
                if (d != 4 && d != k) {
                    step += costs_.turn;
                    const Occ& here = S_.at(x, y);
                    if (otherNet(here.hNet) || otherNet(here.vNet)) step += costs_.corner * 2;
                }
                bool horiz = k % 2 == 0;
                int along = horiz ? o.hNet : o.vNet, through = horiz ? o.vNet : o.hNet;
                if (otherNet(along)) step += costs_.alongOther;
                else if (along != -1) step += costs_.alongSame;
                if (otherNet(through)) step += costs_.across;
                if (o.corner && !goal) step += costs_.corner;
                int ns = sid(nx, ny, k);
                if (c + step < cost[(size_t)ns]) {
                    cost[(size_t)ns] = c + step;
                    from[(size_t)ns] = s;
                    pq.push({c + step + heur(nx, ny), ns});
                }
            }
        }
        if (found < 0) return false;
        std::vector<Vec2> path;
        for (int s = found; s >= 0; s = from[(size_t)s]) {
            int cell = s / 5;
            path.push_back(S_.pos(cell % W + S_.x0, cell / W + S_.y0));
        }
        std::reverse(path.begin(), path.end());
        // merge collinear runs
        std::vector<Vec2> pts;
        for (Vec2 p : path) {
            if (!pts.empty() && dist(pts.back(), p) < 0.5f) continue;
            if (pts.size() >= 2) {
                Vec2 d1 = pts.back() - pts[pts.size() - 2], d2 = p - pts.back();
                if (std::fabs(cross(d1, d2)) < 1e-3f && dot(d1, d2) > 0) {
                    pts.back() = p;
                    continue;
                }
            }
            pts.push_back(p);
        }
        if (pts.size() < 2) pts = {a_, b_};
        pts.front() = a_;
        pts.back() = b_;
        out = pts;
        return true;
    }

private:
    const Document& doc_;
    const Connectivity& conn_;
    const std::map<int, int>& wireNet_;
    int net_ = -1, skipWire_ = -1;
    Costs costs_;
    Search S_;
    Vec2 a_, b_;
    int start_ = 0, goal_ = 0;
    int paId_ = -1, pbId_ = -1;
};

std::vector<uint32_t> palette() {
    return {rgba(65, 140, 225), rgba(220, 50, 50), rgba(40, 170, 80), rgba(240, 200, 40),
            rgba(245, 140, 30), rgba(140, 70, 190), rgba(40, 40, 40), rgba(150, 150, 150)};
}

}  // namespace

RouteResult autorouteBreadboard(Document& doc, const Connectivity& conn, bool ripUp) {
    RouteResult res;
    if (ripUp) {
        doc.wires.erase(std::remove_if(doc.wires.begin(), doc.wires.end(),
                                       [](const Wire& w) { return w.view == BB && w.autorouted; }),
                        doc.wires.end());
        doc.touch();
    }
    Connectivity fresh;
    fresh.build(doc);
    std::vector<RatLine> rats = fresh.ratsnest(doc, BB);
    if (rats.empty()) {
        res.message = tr("bbroute.none");
        return res;
    }
    std::sort(rats.begin(), rats.end(), [&](const RatLine& x, const RatLine& y) {
        const PartInst* pa = doc.part(x.pa.part);
        const PartInst* pb = doc.part(x.pb.part);
        const PartInst* qa = doc.part(y.pa.part);
        const PartInst* qb = doc.part(y.pb.part);
        if (!pa || !pb || !qa || !qb) return false;
        return dist(pa->pinPos(x.pa.pin, BB), pb->pinPos(x.pb.pin, BB)) <
               dist(qa->pinPos(y.pa.pin, BB), qb->pinPos(y.pb.pin, BB));
    });

    // Wire colours follow the net, so a net's jumpers read as one colour.
    std::map<int, int> wireNet;
    for (auto& w : doc.wires)
        if (w.view == BB) wireNet[w.id] = fresh.wireNet(w.id);
    std::map<int, uint32_t> netColor;
    std::vector<uint32_t> colors = palette();

    for (auto& rl : rats) {
        const PartInst* pa = doc.part(rl.pa.part);
        const PartInst* pb = doc.part(rl.pb.part);
        if (!pa || !pb || !pa->def || !pb->def) continue;
        if (rl.pa.pin < 0 || rl.pa.pin >= (int)pa->def->pins.size()) continue;
        if (rl.pb.pin < 0 || rl.pb.pin >= (int)pb->def->pins.size()) continue;
        Vec2 a = pa->pinPos(rl.pa.pin, BB), b = pb->pinPos(rl.pb.pin, BB);
        int net = fresh.netOf(pa->id, rl.pa.pin);
        auto cit = netColor.find(net);
        if (cit == netColor.end()) cit = netColor.emplace(net, colors[netColor.size() % colors.size()]).first;

        Wire w;
        w.id = doc.newId();
        w.view = BB;
        w.ends[0] = {pa->id, rl.pa.pin};
        w.ends[1] = {pb->id, rl.pb.pin};
        w.pts = {a, b};
        w.color = cit->second;
        w.autorouted = true;

        Costs costs;
        costs.turn = 6;
        bool ok = false;
        for (int attempt = 0; attempt < 2 && !ok; attempt++) {
            BbRouter router(doc, fresh, wireNet, net, w.id, costs);
            router.setPins(pa->id, pb->id);
            if (!router.prepare(a, b)) break;
            ok = router.route(w.pts);
            if (!ok) costs.relax();
        }
        if (!ok) {
            res.failed++;
            continue;
        }
        doc.wires.push_back(w);
        wireNet[w.id] = net;
        res.routed++;
    }
    doc.syncWireEnds();
    doc.touch();
    if (res.failed > 0)
        res.message = trf("bbroute.done", {std::to_string(res.routed), std::to_string(res.failed)});
    else
        res.message = trf("bbroute.done_clear", {std::to_string(res.routed)});
    return res;
}

// ---------------------------------------------------------------------------
// Self-test
// ---------------------------------------------------------------------------

void runBbRouteTests(const TestFn& check) {
    printf("Breadboard autorouting\n");
    Document d;
    int bb = d.addPart("breadboard", {{"size", "half+"}}, {0, 0}).id;
    // Read the hole positions before adding parts (the parts vector reallocates).
    Vec2 at1, at2, holeJ3;
    int pinJ3 = -1;
    {
        const PartInst* board = d.part(bb);
        at1 = board->pinPos(board->def->pinIndex("j1"), BB);
        at2 = board->pinPos(board->def->pinIndex("j10"), BB);
        pinJ3 = board->def->pinIndex("j3");
        holeJ3 = board->pinPos(pinJ3, BB);
    }
    // Two resistors across different column buses: pin 0 sits on a hole, pin 1 four
    // holes to the right (still a different column bus, so nothing is shorted).
    int r1 = d.addPart("resistor", {{"resistance", "220Ω"}}, at1).id;
    int r2 = d.addPart("resistor", {{"resistance", "220Ω"}}, at2).id;
    // join the far pin of r1 with the near pin of r2 in the schematic
    Wire sel;
    sel.id = d.newId();
    sel.view = SCH;
    sel.ends[0] = {r1, 1};
    sel.ends[1] = {r2, 0};
    sel.pts = {d.part(r1)->pinPos(1, SCH), d.part(r2)->pinPos(0, SCH)};
    d.wires.push_back(sel);
    // a hand-drawn breadboard wire must survive the autorouter
    Wire manual;
    manual.id = d.newId();
    manual.view = BB;
    manual.ends[0] = {r1, 0};
    manual.ends[1] = {bb, pinJ3};
    manual.pts = {d.part(r1)->pinPos(0, BB), holeJ3};
    manual.color = rgba(65, 140, 225);
    d.wires.push_back(manual);

    Connectivity c;
    c.build(d);
    RouteResult rr = autorouteBreadboard(d, c, true);
    if (rr.failed) printf("    autoroute: %s\n", rr.message.c_str());
    check(rr.routed >= 1 && rr.failed == 0, "the breadboard connection is routed");
    int made = -1;
    for (auto& w : d.wires)
        if (w.view == BB && w.autorouted) made = w.id;
    check(made >= 0, "an autorouted breadboard wire exists");
    const Wire* mw = d.wire(made);
    bool attached = mw && mw->ends[0].attached() && mw->ends[1].attached();
    check(attached, "the autorouted wire ends on the two pins");
    bool ortho = mw && mw->pts.size() >= 2;
    if (mw)
        for (size_t i = 0; i + 1 < mw->pts.size(); i++)
            if (std::fabs(mw->pts[i].x - mw->pts[i + 1].x) > 0.5f && std::fabs(mw->pts[i].y - mw->pts[i + 1].y) > 0.5f) ortho = false;
    check(ortho, "the autorouted wire is made of horizontal and vertical runs");
    int autoroutedBefore = 0;
    for (auto& w : d.wires)
        if (w.view == BB && w.autorouted) autoroutedBefore++;
    Connectivity c2;
    c2.build(d);
    RouteResult again = autorouteBreadboard(d, c2, true);
    int autoroutedAfter = 0;
    for (auto& w : d.wires)
        if (w.view == BB && w.autorouted) autoroutedAfter++;
    check(again.routed == autoroutedBefore && autoroutedAfter == autoroutedBefore,
          "running the autorouter again re-lays its own wires without stacking them");
    bool manualKept = false;
    for (auto& w : d.wires)
        if (w.id == manual.id) manualKept = true;
    check(manualKept, "hand-drawn breadboard wires are kept");
    Connectivity c3;
    c3.build(d);
    RoutingStatus st;
    c3.ratsnest(d, BB, &st);
    check(st.connectionsToRoute == 0, "the breadboard is fully connected after routing");
    check(!rr.message.empty(), "the autorouter reports what it did");
}
