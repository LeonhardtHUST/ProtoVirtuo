#include "doc.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <set>

#include "history.h"  // base64 for the picture store

// ---------------------------------------------------------------------------
// File helpers (SDL IO works with Android assets / content URIs too)
// ---------------------------------------------------------------------------

std::string readTextFile(const std::string& path, bool* ok) {
    size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (!data) { if (ok) *ok = false; return {}; }
    std::string s((const char*)data, size);
    SDL_free(data);
    if (ok) *ok = true;
    return s;
}

bool writeTextFile(const std::string& path, const std::string& data) {
    return SDL_SaveFile(path.c_str(), data.data(), data.size());
}

std::string fileBaseName(const std::string& path) {
    size_t s = path.find_last_of("/\\");
    std::string n = s == std::string::npos ? path : path.substr(s + 1);
    size_t d = n.find_last_of('.');
    return d == std::string::npos ? n : n.substr(0, d);
}

// ---------------------------------------------------------------------------
// Document
// ---------------------------------------------------------------------------

std::string PartInst::pinAddress(int index) const {
    if (!def || index < 0 || index >= (int)def->pins.size()) return label + ".?";
    const PinDef& pin = def->pins[(size_t)index];
    if (def->isBreadboard) {
        bool tiled = prop("size") == "HUST EIC Lesson" || def->title == "HUST EIC Lesson";
        if (tiled && pin.id.size() >= 3 && pin.id[0] >= '1' && pin.id[0] <= '4' &&
            std::string("abcdefghijul").find(pin.id[1]) != std::string::npos) {
            bool numbered = true;
            for (size_t digit = 2; digit < pin.id.size(); ++digit)
                if (pin.id[digit] < '0' || pin.id[digit] > '9') numbered = false;
            if (numbered) return label + ".T" + pin.id.substr(0, 1) + "." + pin.id.substr(1);
        }
        return label + "." + pin.id;
    }
    return label + "." + (pin.name.empty() ? pin.id : pin.name);
}

std::string PartInst::schematicLabel() const {
    if (!def || def->valueProp.empty() || def->valueProp == "pins") return label;
    std::string value = prop(def->valueProp);
    if (value.empty()) return label;
    for (const auto& primitive : def->gfx[SCH])
        if (primitive.kind == Prim::TEXT && primitive.text == value) return label;
    return label + "  " + value;
}

void Document::clear() {
    uid.clear();
    git = GitLink();
    title = "Untitled";
    author.clear();
    notesText.clear();
    nextId = 1;
    nextGroup = 1;
    parts.clear();
    wires.clear();
    notes.clear();
    annos.clear();
    netLabels.clear();  // a new design starts with no named nets
    images.clear();     // a new design starts with no pictures
    rules = DesignRules();
    touch();
}

PartInst* Document::part(int id) {
    for (auto& p : parts) if (p.id == id) return &p;
    return nullptr;
}
const PartInst* Document::part(int id) const {
    for (auto& p : parts) if (p.id == id) return &p;
    return nullptr;
}
Wire* Document::wire(int id) {
    for (auto& w : wires) if (w.id == id) return &w;
    return nullptr;
}
Note* Document::note(int id) {
    for (auto& n : notes) if (n.id == id) return &n;
    return nullptr;
}
Anno* Document::anno(int id) {
    for (auto& a : annos) if (a.id == id) return &a;
    return nullptr;
}
const Anno* Document::anno(int id) const {
    for (auto& a : annos) if (a.id == id) return &a;
    return nullptr;
}
int Document::partIndex(int id) const {
    for (size_t i = 0; i < parts.size(); i++) if (parts[i].id == id) return (int)i;
    return -1;
}

std::string Document::addImage(const ImageBlob& blob) {
    std::string key = imageKey(blob);
    images[key] = blob;  // identical content has the same key: stored once
    return key;
}

const ImageBlob* Document::image(const std::string& key) const {
    auto it = images.find(key);
    return it == images.end() ? nullptr : &it->second;
}

int Document::pruneImages() {
    std::set<std::string> used;
    for (auto& a : annos)
        if (!a.image.empty()) used.insert(a.image);
    int dropped = 0;
    for (auto it = images.begin(); it != images.end();) {
        if (used.count(it->first)) { ++it; continue; }
        it = images.erase(it);
        dropped++;
    }
    return dropped;
}

// ---------------------------------------------------------------------------
// Hierarchy: levels are runs of neighbouring parts in `parts` (back to front).
// A group id marks such a run; -partId marks a part on a level of its own.
// ---------------------------------------------------------------------------

int Document::levelKey(int partId) const {
    const PartInst* p = part(partId);
    if (!p) return 0;
    return p->group > 0 ? p->group : -p->id;
}

std::vector<int> Document::groupMembers(int gid) const {
    std::vector<int> out;
    if (gid <= 0) return out;
    for (auto& p : parts) if (p.group == gid) out.push_back(p.id);
    return out;
}

// Moves the members of `gid` into one run at the place of its front-most member.
static void makeGroupContiguous(std::vector<PartInst>& parts, int gid) {
    int first = -1, last = -1, count = 0;
    for (size_t i = 0; i < parts.size(); i++)
        if (parts[i].group == gid) {
            if (first < 0) first = (int)i;
            last = (int)i;
            count++;
        }
    if (first < 0 || last - first + 1 == count) return;  // already one run
    std::vector<PartInst> block, rest;
    size_t at = 0;
    for (size_t i = 0; i < parts.size(); i++) {
        if (parts[i].group == gid) block.push_back(parts[i]);
        else {
            if ((int)i < last) at++;
            rest.push_back(parts[i]);
        }
    }
    rest.insert(rest.begin() + (long)at, block.begin(), block.end());
    parts.swap(rest);
}

bool Document::groupParts(const std::vector<int>& ids) {
    std::vector<int> uniq;
    for (int id : ids) if (std::find(uniq.begin(), uniq.end(), id) == uniq.end()) uniq.push_back(id);
    if (uniq.size() < 2) return false;
    for (int id : uniq) {
        const PartInst* p = part(id);
        if (!p || p->group > 0) return false;  // no nesting, no regrouping
    }
    int gid = newGroupId();
    for (auto& p : parts) if (std::find(uniq.begin(), uniq.end(), p.id) != uniq.end()) p.group = gid;
    makeGroupContiguous(parts, gid);
    touch();
    return true;
}

void Document::ungroup(int gid) {
    if (gid <= 0) return;
    bool any = false;
    for (auto& p : parts) if (p.group == gid) { p.group = 0; any = true; }
    if (any) touch();
}

bool Document::moveLevel(int partId, int dir) {
    int i = partIndex(partId);
    if (i < 0 || dir == 0) return false;
    int gid = parts[(size_t)i].group;
    int s = i, e = i + 1;
    if (gid > 0) {
        while (s > 0 && parts[(size_t)s - 1].group == gid) s--;
        while (e < (int)parts.size() && parts[(size_t)e].group == gid) e++;
    }
    if (dir > 0) {
        if (e >= (int)parts.size()) return false;
        int e2 = e + 1;
        int nextGid = parts[(size_t)e].group;
        if (nextGid > 0) while (e2 < (int)parts.size() && parts[(size_t)e2].group == nextGid) e2++;
        std::rotate(parts.begin() + s, parts.begin() + e, parts.begin() + e2);
    } else {
        if (s <= 0) return false;
        int s2 = s - 1;
        int prevGid = parts[(size_t)s2].group;
        if (prevGid > 0) while (s2 > 0 && parts[(size_t)s2 - 1].group == prevGid) s2--;
        std::rotate(parts.begin() + s2, parts.begin() + s, parts.begin() + e);
    }
    touch();
    return true;
}

bool Document::canMoveLevel(int partId, int dir) const {
    int i = partIndex(partId);
    if (i < 0 || dir == 0) return false;
    int gid = parts[(size_t)i].group;
    if (dir > 0) {
        int e = i + 1;
        if (gid > 0) while (e < (int)parts.size() && parts[(size_t)e].group == gid) e++;
        return e < (int)parts.size();
    }
    int s = i;
    if (gid > 0) while (s > 0 && parts[(size_t)s - 1].group == gid) s--;
    return s > 0;
}

static int noteIndex(const std::vector<Note>& v, int id) {
    for (size_t i = 0; i < v.size(); i++) if (v[i].id == id) return (int)i;
    return -1;
}
static int annoIndex(const std::vector<Anno>& v, int id) {
    for (size_t i = 0; i < v.size(); i++) if (v[i].id == id) return (int)i;
    return -1;
}

int Document::levelCount(int view) const {
    // Boards and breadboards are the backdrop, not a level: decorations can sit above them.
    if (view == PCB) {
        for (auto& p : parts) if (p.inView(PCB) && p.def && !p.def->isBoard && !p.def->isBreadboard) return 1;
        return 0;
    }
    int levels = 0, gid = 0;
    for (auto& p : parts) {
        if (!p.inView(view) || !p.def || p.def->isBoard || p.def->isBreadboard) continue;
        if (p.group > 0) {
            if (p.group != gid) { levels++; gid = p.group; }
        } else {
            levels++;
            gid = 0;
        }
    }
    return levels;
}

static int slotOf(int layer, int levels) { return std::clamp(layer, 0, levels); }

// Within one slot the array order decides (later = in front). Moving past the slot's last
// decoration crosses the next component level instead.
bool Document::moveNote(int id, int dir) {
    int i = noteIndex(notes, id);
    if (i < 0 || dir == 0) return false;
    int view = notes[(size_t)i].view;
    int levels = levelCount(view);
    int slot = slotOf(notes[(size_t)i].layer, levels);
    int best = -1;
    for (int j = 0; j < (int)notes.size(); j++) {
        if (j == i || notes[(size_t)j].view != view || slotOf(notes[(size_t)j].layer, levels) != slot) continue;
        if ((dir > 0 && j > i) || (dir < 0 && j < i)) {
            if (best < 0 || (dir > 0 ? j < best : j > best)) best = j;
        }
    }
    if (best >= 0) {
        std::swap(notes[(size_t)i], notes[(size_t)best]);
        touch();
        return true;
    }
    if (dir > 0 && slot < levels) { notes[(size_t)i].layer = slot + 1; touch(); return true; }
    if (dir < 0 && slot > 0) { notes[(size_t)i].layer = slot - 1; touch(); return true; }
    return false;
}

bool Document::canMoveNote(int id, int dir) const {
    int i = noteIndex(notes, id);
    if (i < 0 || dir == 0) return false;
    int view = notes[(size_t)i].view;
    int levels = levelCount(view);
    int slot = slotOf(notes[(size_t)i].layer, levels);
    for (int j = 0; j < (int)notes.size(); j++) {
        if (j == i || notes[(size_t)j].view != view || slotOf(notes[(size_t)j].layer, levels) != slot) continue;
        if ((dir > 0 && j > i) || (dir < 0 && j < i)) return true;
    }
    return dir > 0 ? slot < levels : slot > 0;
}

bool Document::moveAnno(int id, int dir) {
    int i = annoIndex(annos, id);
    if (i < 0 || dir == 0) return false;
    int view = annos[(size_t)i].view;
    int levels = levelCount(view);
    int slot = slotOf(annos[(size_t)i].layer, levels);
    int best = -1;
    for (int j = 0; j < (int)annos.size(); j++) {
        if (j == i || annos[(size_t)j].view != view || slotOf(annos[(size_t)j].layer, levels) != slot) continue;
        if ((dir > 0 && j > i) || (dir < 0 && j < i)) {
            if (best < 0 || (dir > 0 ? j < best : j > best)) best = j;
        }
    }
    if (best >= 0) {
        std::swap(annos[(size_t)i], annos[(size_t)best]);
        touch();
        return true;
    }
    if (dir > 0 && slot < levels) { annos[(size_t)i].layer = slot + 1; touch(); return true; }
    if (dir < 0 && slot > 0) { annos[(size_t)i].layer = slot - 1; touch(); return true; }
    return false;
}

bool Document::canMoveAnno(int id, int dir) const {
    int i = annoIndex(annos, id);
    if (i < 0 || dir == 0) return false;
    int view = annos[(size_t)i].view;
    int levels = levelCount(view);
    int slot = slotOf(annos[(size_t)i].layer, levels);
    for (int j = 0; j < (int)annos.size(); j++) {
        if (j == i || annos[(size_t)j].view != view || slotOf(annos[(size_t)j].layer, levels) != slot) continue;
        if ((dir > 0 && j > i) || (dir < 0 && j < i)) return true;
    }
    return dir > 0 ? slot < levels : slot > 0;
}

void Document::normalizeGroups() {
    std::map<int, int> count;
    for (auto& p : parts) if (p.group > 0) count[p.group]++;
    for (auto& p : parts) if (p.group > 0 && count[p.group] < 2) p.group = 0;
    for (auto& kv : count) if (kv.second >= 2) makeGroupContiguous(parts, kv.first);
    for (auto& p : parts) if (p.group > 0) nextGroup = std::max(nextGroup, p.group + 1);
}

std::string Document::nextLabel(const std::string& prefix) const {
    int maxN = 0;
    for (auto& p : parts) {
        if (p.label.size() > prefix.size() && p.label.compare(0, prefix.size(), prefix) == 0) {
            int n = std::atoi(p.label.c_str() + prefix.size());
            maxN = std::max(maxN, n);
        }
    }
    return prefix + std::to_string(maxN + 1);
}

PartInst& Document::addPart(const std::string& type, const Props& props, Vec2 pos) {
    PartInst p;
    p.id = newId();
    p.type = type;
    p.props = props;
    p.refresh();
    p.label = nextLabel(p.def ? p.def->labelPrefix : "U");
    for (int v = 0; v < NUM_VIEWS; v++) p.place[v].pos = pos;
    // Boards and breadboards go to the back so parts sit on top of them.
    if (p.def && (p.def->isBoard || p.def->isBreadboard)) parts.insert(parts.begin(), p);
    else parts.push_back(p);
    touch();
    return *part(p.id);
}

void Document::removePart(int id) {
    parts.erase(std::remove_if(parts.begin(), parts.end(), [&](const PartInst& p) { return p.id == id; }), parts.end());
    for (auto& w : wires)
        for (auto& e : w.ends)
            if (e.part == id) e = WireEnd();
    netLabels.erase(std::remove_if(netLabels.begin(), netLabels.end(), [&](const NetLabel& l) { return l.part == id; }), netLabels.end());
    normalizeGroups();  // a group that lost a member may no longer be one
    touch();
}

// ---------------------------------------------------------------------------
// Named nets: a name on a pin, shared by every pin that carries it.
// ---------------------------------------------------------------------------

static std::string lowerNetName(const std::string& s) {
    std::string o = s;
    for (char& c : o) c = (char)std::tolower((unsigned char)c);
    return o;
}

static std::string cleanNetName(const std::string& raw) {
    std::string s;
    for (char c : raw) {
        if ((unsigned char)c < ' ') continue;     // never store control characters
        if (c == '\t') c = ' ';
        s += c;
    }
    size_t a = s.find_first_not_of(' '), b = s.find_last_not_of(' ');
    s = a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
    if ((int)s.size() > Document::kNetNameMax) s = s.substr(0, (size_t)Document::kNetNameMax);
    return s;
}

std::string Document::netLabel(int partId, int pin) const {
    for (auto& l : netLabels)
        if (l.part == partId && l.pin == pin) return l.name;
    return std::string();
}

static bool sameNameFold(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++)
        if (std::tolower((unsigned char)a[i]) != std::tolower((unsigned char)b[i])) return false;
    return true;
}

void Document::setNetLabel(int partId, int pinIndex, const std::string& raw) {
    const PartInst* p = part(partId);
    if (!p || !p->def || pinIndex < 0 || pinIndex >= (int)p->def->pins.size()) return;
    std::string name = cleanNetName(raw);
    // Net names are case-insensitive in this tool: naming a pin "gnd" when "GND"
    // exists joins that net instead of creating a second, nearly identical one. Power
    // symbols are the strongest spelling, so their capitalisation is reused.
    for (auto& l : netLabels)
        if (l.name != name && sameNameFold(l.name, name)) { name = l.name; break; }
    for (auto& p : parts) {
        if (!p.def || p.def->netProp.empty()) continue;
        std::string sym = p.prop(p.def->netProp);
        if (!sym.empty() && sameNameFold(sym, name)) { name = sym; break; }
    }
    for (auto it = netLabels.begin(); it != netLabels.end(); ++it)
        if (it->part == partId && it->pin == pinIndex) {
            if (name.empty()) { netLabels.erase(it); touch(); }
            else if (it->name != name) { it->name = name; touch(); }
            return;
        }
    if (name.empty()) return;
    netLabels.push_back({partId, pinIndex, name});
    touch();
}

void Document::labelPins(const std::vector<NetLabel>& pins, const std::string& name) {
    std::string clean = cleanNetName(name);
    if (clean.empty()) return;
    for (auto& l : pins) setNetLabel(l.part, l.pin, clean);
}

void Document::clearNetLabels(const std::string& name) {
    std::string clean = cleanNetName(name);
    if (clean.empty()) return;
    netLabels.erase(std::remove_if(netLabels.begin(), netLabels.end(), [&](const NetLabel& l) { return l.name == clean; }),
                    netLabels.end());
    touch();
}


void Document::removeWire(int id) {
    wires.erase(std::remove_if(wires.begin(), wires.end(), [&](const Wire& w) { return w.id == id; }), wires.end());
    touch();
}

void Document::removeNote(int id) {
    notes.erase(std::remove_if(notes.begin(), notes.end(), [&](const Note& n) { return n.id == id; }), notes.end());
    touch();
}

void Document::removeAnno(int id) {
    annos.erase(std::remove_if(annos.begin(), annos.end(), [&](const Anno& a) { return a.id == id; }), annos.end());
    touch();
}

void Document::syncWireEnds() {
    for (auto& w : wires) {
        for (int e = 0; e < 2; e++) {
            WireEnd& end = w.ends[e];
            if (!end.attached()) continue;
            const PartInst* p = part(end.part);
            if (!p || !p->def || end.pin >= (int)p->def->pins.size() || !p->inView(w.view)) { end = WireEnd(); continue; }
            Vec2 pos = p->pinPos(end.pin, w.view);
            if (e == 0) w.pts.front() = pos; else w.pts.back() = pos;
        }
    }
}

static Json vec(Vec2 v) { Json a = Json::array(); a.push(Json(std::round(v.x * 100) / 100)); a.push(Json(std::round(v.y * 100) / 100)); return a; }
static Vec2 vecOf(const Json& j) { return {j[(size_t)0].f(), j[(size_t)1].f()}; }

Json Document::toJson(bool full, bool withImages) const {
    Json j = Json::object();
    j.set("format", kFileFormat);
    // Only designs that actually use named nets claim the newer format; the rest stay
    // readable by older builds.
    j.set("version", netLabels.empty() ? 3 : kFileVersion);
    j.set("app", std::string("designElectronics ") + kAppVersion);
    if (!uid.empty()) j.set("uid", uid);
    j.set("title", title);
    if (!author.empty()) j.set("author", author);
    if (!notesText.empty()) j.set("notes", notesText);
    if (full) {
        char buf[64];
        time_t t = time(nullptr);
        strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", gmtime(&t));
        j.set("saved", buf);
    }
    if (!git.repo.empty()) {
        Json g = Json::object();
        g.set("repo", git.repo);
        g.set("path", git.path);
        if (!git.branch.empty()) g.set("branch", git.branch);
        j.set("github", g);
    }
    Json rj = Json::object();
    rj.set("traceWidth", rules.traceWidth);
    rj.set("clearance", rules.clearance);
    rj.set("viaPad", rules.viaPad);
    rj.set("viaDrill", rules.viaDrill);
    j.set("rules", rj);
    j.set("nextId", nextId);
    if (nextGroup > 1) j.set("nextGroup", nextGroup);

    Json parr = Json::array();
    for (auto& p : parts) {
        Json o = Json::object();
        o.set("id", p.id);
        o.set("type", p.type);
        o.set("label", p.label);
        Json props = Json::object();
        for (auto& kv : mergedProps(p.type, p.props)) props.set(kv.first, kv.second);
        o.set("props", props);
        Json views = Json::object();
        for (int v = 0; v < NUM_VIEWS; v++) {
            if (!p.inView(v)) continue;
            Json pv = Json::object();
            pv.set("at", vec(p.place[v].pos));
            if (p.place[v].rot) pv.set("rot", p.place[v].rot * 90);
            if (p.place[v].flip) pv.set("flip", true);
            if (p.hiddenIn(v)) pv.set("hidden", true);
            views.set(viewKey(v), pv);
        }
        o.set("views", views);
        if (p.locked) o.set("locked", true);
        if (p.group > 0) o.set("group", p.group);
        if (!p.code.empty()) o.set("code", p.code);
        parr.push(o);
    }
    j.set("parts", parr);

    Json warr = Json::array();
    for (auto& w : wires) {
        Json o = Json::object();
        o.set("id", w.id);
        o.set("view", viewKey(w.view));
        Json pts = Json::array();
        for (auto& p : w.pts) pts.push(vec(p));
        o.set("points", pts);
        for (int e = 0; e < 2; e++) {
            const WireEnd& end = w.ends[e];
            const PartInst* p = end.attached() ? part(end.part) : nullptr;
            if (p && p->def && end.pin < (int)p->def->pins.size()) {
                Json c = Json::object();
                c.set("part", end.part);
                c.set("pin", p->def->pins[end.pin].id);
                o.set(e == 0 ? "from" : "to", c);
            }
        }
        if (w.view == BB) o.set("color", colorToHex(w.color));
        if (w.view == PCB) {
            o.set("width", w.width);
            o.set("layer", w.layer == TOP ? "top" : "bottom");
            if (w.autorouted) o.set("autorouted", true);
        }
        if (w.tidy) o.set("tidy", true);
        warr.push(o);
    }
    j.set("wires", warr);

    // Named nets: written sorted so two saves of the same design are byte-identical.
    if (!netLabels.empty()) {
        std::vector<NetLabel> nl = netLabels;
        std::sort(nl.begin(), nl.end(), [](const NetLabel& a, const NetLabel& b) {
            return a.part < b.part || (a.part == b.part && a.pin < b.pin);
        });
        Json nla = Json::array();
        for (auto& l : nl) {
            Json o = Json::object();
            o.set("part", l.part);
            o.set("pin", l.pin);
            o.set("name", l.name);
            nla.push(o);
        }
        j.set("netLabels", nla);
    }

    Json narr = Json::array();
    for (auto& n : notes) {
        Json o = Json::object();
        o.set("id", n.id);
        o.set("view", viewKey(n.view));
        o.set("at", vec(n.pos));
        o.set("size", vec(n.size));
        o.set("text", n.text);
        if (std::fabs(n.textSize - kNoteTextSize) > 0.01f) o.set("textSize", (double)n.textSize);
        if (n.hidden) o.set("hidden", true);
        if (n.layer) o.set("layer", n.layer);
        narr.push(o);
    }
    j.set("notes_", narr);

    // Annotations are part of the design, so they are written by both the full and the
    // compact form: undo snapshots and share links would otherwise lose the markup.
    Json aarr = Json::array();
    for (auto& a : annos) aarr.push(annoToJson(a));
    j.set("annos", aarr);

    // Pictures: the bytes that image annotations point at. Written only for pictures
    // something still refers to. A full save always carries them; an undo snapshot
    // (full == false, withImages == false) keeps just the keys inside its annotations,
    // so a 150-deep undo stack never holds 150 copies of every photo. The internal
    // clipboard asks for them without the rest of the full form (see copySelection).
    // Share links (compactJson) leave the bytes out on purpose: the whole design is
    // deflated into a URL fragment and a picture would push it far past what browsers
    // and chat apps accept, so a shared design shows its markup but not its pictures.
    if (full || withImages) {
        std::set<std::string> used;
        for (auto& a : annos)
            if (!a.image.empty()) used.insert(a.image);
        Json imgs = Json::object();
        for (auto& kv : images) {
            if (!used.count(kv.first)) continue;
            Json o = Json::object();
            o.set("mime", kv.second.mime);
            o.set("w", kv.second.w);
            o.set("h", kv.second.h);
            o.set("data", github::base64Encode(kv.second.bytes));
            imgs.set(kv.first, o);
        }
        if (imgs.size()) j.set("images", imgs);
    }

    // Embed every part definition used so the file opens anywhere, offline,
    // even on an install that doesn't have these parts.
    if (!full) return j;
    Json lib = Json::array();
    std::set<std::string> seen;
    for (auto& p : parts) {
        if (!p.def || seen.count(p.type)) continue;
        seen.insert(p.type);
        lib.push(partDefToJson(*p.def));
    }
    j.set("library", lib);
    return j;
}

std::string Document::compactJson() const {
    Json j = toJson(false);
    Json lib = Json::array();
    std::set<std::string> seen;
    for (auto& p : parts) {
        if (!p.def || seen.count(p.type) || !isCustomType(p.type)) continue;
        seen.insert(p.type);
        lib.push(partDefToJson(*p.def));
    }
    if (lib.size()) j.set("library", lib);
    return j.dump(-1);
}

static int viewFromKey(const std::string& s) {
    for (int v = 0; v < NUM_VIEWS; v++) if (s == viewKey(v)) return v;
    return -1;
}

bool Document::fromJson(const Json& j, std::string* err) {
    if (!j.isObject() || j["format"].str() != kFileFormat) {
        if (err) *err = "Not a designElectronics file.";
        return false;
    }
    if (j["version"].i() > kFileVersion) {
        // Newer files are still read best-effort; unknown fields are ignored.
        SDL_Log("File version %d is newer than supported %d", j["version"].i(), kFileVersion);
    }
    Document d;
    d.uid = j["uid"].str();
    d.git.repo = j["github"]["repo"].str();
    d.git.path = j["github"]["path"].str();
    d.git.branch = j["github"]["branch"].str();
    d.title = j["title"].str("Untitled");
    d.author = j["author"].str();
    d.notesText = j["notes"].str();
    const Json& rj = j["rules"];
    d.rules.traceWidth = rj["traceWidth"].f(24);
    d.rules.clearance = rj["clearance"].f(12);
    d.rules.viaPad = rj["viaPad"].f(40);
    d.rules.viaDrill = rj["viaDrill"].f(20);

    // Register embedded definitions for parts this install doesn't know,
    // and always for custom parts (the file is their source of truth).
    for (auto& lj : j["library"].items()) {
        std::string type = lj["type"].str();
        if (type.empty()) continue;
        if (!isKnownType(type) || isCustomType(type)) {
            PartDef def;
            std::string e;
            if (partDefFromJson(lj, def, &e)) registerCustomPart(def);
        }
    }

    int maxId = 0;
    for (auto& o : j["parts"].items()) {
        PartInst p;
        p.id = o["id"].i();
        p.type = o["type"].str();
        p.label = o["label"].str();
        for (auto& kv : o["props"].members()) p.props[kv.first] = kv.second.isString() ? kv.second.str() : kv.second.dump();
        p.refresh();
        if (!p.def) { SDL_Log("Skipping unknown part type '%s'", p.type.c_str()); continue; }
        for (auto& kv : o["views"].members()) {
            int v = viewFromKey(kv.first);
            if (v < 0) continue;
            p.place[v].pos = vecOf(kv.second["at"]);
            p.place[v].rot = ((kv.second["rot"].i() / 90) % 4 + 4) % 4;
            p.place[v].flip = kv.second["flip"].boolean();
            if (kv.second["hidden"].boolean()) p.hidden |= 1u << v;
        }
        p.locked = o["locked"].boolean();
        p.group = o["group"].i(0);
        p.code = o["code"].str();
        if (p.code.empty() && p.props.count("code")) { p.code = p.props["code"]; p.props.erase("code"); }
        maxId = std::max(maxId, p.id);
        d.parts.push_back(p);
    }
    for (auto& o : j["wires"].items()) {
        Wire w;
        w.id = o["id"].i();
        w.view = std::max(0, viewFromKey(o["view"].str("breadboard")));
        for (auto& pt : o["points"].items()) w.pts.push_back(vecOf(pt));
        if (w.pts.size() < 2) continue;
        const char* keys[2] = {"from", "to"};
        for (int e = 0; e < 2; e++) {
            const Json& c = o[keys[e]];
            if (!c.isObject()) continue;
            const PartInst* p = d.part(c["part"].i());
            if (!p) continue;
            int pin = p->def->pinIndex(c["pin"].str());
            if (pin >= 0) { w.ends[e].part = p->id; w.ends[e].pin = pin; }
        }
        if (o.has("color")) w.color = parseColor(o["color"].str(), w.color);
        w.width = o["width"].f(24);
        w.layer = o["layer"].str() == "bottom" ? BOTTOM : TOP;
        w.autorouted = o["autorouted"].boolean();
        w.tidy = o["tidy"].boolean();
        maxId = std::max(maxId, w.id);
        d.wires.push_back(w);
    }
    for (auto& o : j["notes_"].items()) {
        Note n;
        n.id = o["id"].i();
        n.view = std::max(0, viewFromKey(o["view"].str("breadboard")));
        n.pos = vecOf(o["at"]);
        n.size = o.has("size") ? vecOf(o["size"]) : Vec2(1500, 800);
        n.text = o["text"].str();
        n.textSize = o.has("textSize") ? std::clamp(o["textSize"].f(kNoteTextSize), 24.f, 400.f) : kNoteTextSize;
        n.hidden = o["hidden"].boolean();
        n.layer = std::max(0, o["layer"].i());
        maxId = std::max(maxId, n.id);
        d.notes.push_back(n);
    }
    // Older files have no "annos": an empty list, not an error.
    for (auto& o : j["annos"].items()) {
        Anno a;
        if (!annoFromJson(o, &a)) {
            SDL_Log("Skipping annotation %d (kind '%s' is not supported)", o["id"].i(), o["kind"].str().c_str());
            continue;
        }
        maxId = std::max(maxId, a.id);
        d.annos.push_back(a);
    }
    // Named nets (v4). Older files have none; entries whose part or pin is gone are
    // dropped, and a pin keeps at most one name (the last one in the file wins).
    for (auto& o : j["netLabels"].items()) {
        const PartInst* p = d.part(o["part"].i());
        int pin = o["pin"].i();
        if (!p || !p->def || pin < 0 || pin >= (int)p->def->pins.size()) continue;
        std::string name = cleanNetName(o["name"].str());
        if (name.empty()) continue;
        bool replaced = false;
        for (auto& l : d.netLabels)
            if (l.part == p->id && l.pin == pin) { l.name = name; replaced = true; break; }
        if (!replaced) d.netLabels.push_back({p->id, pin, name});
    }
    // Pictures: read the bytes an image annotation refers to. The store is content
    // addressed and immutable within a session, so entries already in memory are
    // kept (an undo snapshot carries keys only — dropping the bytes here would blank
    // every picture on the canvas after one undo).
    std::map<std::string, ImageBlob> keptImages = std::move(images);
    for (auto& kv : j["images"].members()) {
        ImageBlob blob;
        blob.mime = kv.second["mime"].str();
        blob.w = std::max(1, kv.second["w"].i());
        blob.h = std::max(1, kv.second["h"].i());
        blob.vector = blob.mime == "image/svg+xml";
        blob.bytes = github::base64Decode(kv.second["data"].str());
        // Never trust a file: the bytes must be a picture we read (the declared mime only
        // matters for TGA, which has no signature) and within the import limits.
        if (!blob.bytes.empty()) {
            const char* sniffed = imageMimeFromBytes(blob.bytes, blob.mime == "image/x-tga" ? "x.tga" : "");
            if (!sniffed || !*sniffed) blob.bytes.clear();
            else {
                blob.mime = sniffed;
                blob.vector = blob.mime == "image/svg+xml";
                if (blob.bytes.size() > (blob.vector ? kMaxSvgBytes : kMaxImageBytes)) blob.bytes.clear();
            }
        }
        if (blob.bytes.empty()) {
            SDL_Log("Skipping picture '%s' (empty or damaged data)", kv.first.c_str());
            continue;
        }
        std::string key = kv.first.empty() ? imageKey(blob) : kv.first;
        if (imageKey(blob) != key) SDL_Log("Picture '%s' does not match its content key (file edited by hand?)", key.c_str());
        d.images[key] = std::move(blob);
    }
    for (auto& kv : keptImages) d.images.emplace(kv.first, std::move(kv.second));
    d.nextId = std::max(j["nextId"].i(1), maxId + 1);
    d.nextGroup = j["nextGroup"].i(1);
    d.normalizeGroups();  // hand-edited files: drop single-member groups, keep runs together
    d.syncWireEnds();
    d.revision = revision + 1;
    *this = std::move(d);
    return true;
}

bool Document::deserialize(const std::string& text, std::string* err) {
    std::string perr;
    Json j = Json::parse(text, &perr);
    if (!perr.empty()) { if (err) *err = "Could not read file: " + perr; return false; }
    return fromJson(j, err);
}

// ---------------------------------------------------------------------------
// Connectivity
// ---------------------------------------------------------------------------

namespace {
struct UF {
    std::vector<int> p;
    explicit UF(int n) : p((size_t)n) { for (int i = 0; i < n; i++) p[(size_t)i] = i; }
    int find(int x) { while (p[(size_t)x] != x) { p[(size_t)x] = p[(size_t)p[(size_t)x]]; x = p[(size_t)x]; } return x; }
    void unite(int a, int b) { a = find(a); b = find(b); if (a != b) p[(size_t)std::max(a, b)] = std::min(a, b); }
};

struct SpatialHash {
    float cell;
    std::unordered_map<long long, std::vector<std::pair<Vec2, int>>> m;
    explicit SpatialHash(float c) : cell(c) {}
    static long long key(int x, int y) { return ((long long)x << 32) ^ (unsigned)y; }
    void add(Vec2 p, int id) { m[key((int)std::floor(p.x / cell), (int)std::floor(p.y / cell))].push_back({p, id}); }
    template <class F> void query(Vec2 p, float r, F f) const {
        int x0 = (int)std::floor((p.x - r) / cell), x1 = (int)std::floor((p.x + r) / cell);
        int y0 = (int)std::floor((p.y - r) / cell), y1 = (int)std::floor((p.y + r) / cell);
        for (int x = x0; x <= x1; x++)
            for (int y = y0; y <= y1; y++) {
                auto it = m.find(key(x, y));
                if (it == m.end()) continue;
                for (auto& e : it->second) if (dist(e.first, p) <= r) f(e.second);
            }
    }
};

constexpr float kPinSnap = 15;   // pins within this distance (mils) touch
}  // namespace

int Connectivity::node(int partId, int pin) const {
    auto it = partBase_.find(partId);
    return it == partBase_.end() ? -1 : it->second + pin;
}

void Connectivity::build(const Document& doc) {
    partBase_.clear();
    wireNode_.clear();
    int n = 0;
    for (auto& p : doc.parts) {
        partBase_[p.id] = n;
        n += p.def ? (int)p.def->pins.size() : 0;
    }
    for (auto& w : doc.wires) wireNode_[w.id] = n++;

    UF global(n);
    for (int v = 0; v < NUM_VIEWS; v++) {
        UF uf(n);
        touched_[v].assign((size_t)n, 0);
        auto both = [&](int a, int b) { uf.unite(a, b); global.unite(a, b); };
        SpatialHash pins(100);
        for (auto& p : doc.parts) {
            if (!p.inView(v)) continue;
            int base = partBase_[p.id];
            for (auto& bus : p.def->buses)
                for (size_t i = 1; i < bus.size(); i++) both(base + bus[0], base + bus[i]);
            for (size_t i = 0; i < p.def->pins.size(); i++) pins.add(p.pinPos((int)i, v), base + (int)i);
        }
        // pins touching pins of other parts (parts plugged into breadboards/headers)
        for (auto& p : doc.parts) {
            if (!p.inView(v)) continue;
            int base = partBase_[p.id];
            int cnt = (int)p.def->pins.size();
            for (int i = 0; i < cnt; i++) {
                int me = base + i;
                pins.query(p.pinPos(i, v), kPinSnap, [&](int other) {
                    if (other >= base && other < base + cnt) return;
                    both(me, other);
                    touched_[v][(size_t)me] = touched_[v][(size_t)other] = 1;
                });
            }
        }
        // named nets (ground / power symbols) and user net labels are connected
        // within the view too: same name = same net, no wire needed.
        // Net names are case-insensitive: "gnd" and "GND" are the same net, so a user
        // label spelled casually still joins the ground symbol.
        std::map<std::string, int> namedInView;
        for (auto& p : doc.parts) {
            if (!p.inView(v) || p.def->netProp.empty() || p.def->pins.empty()) continue;
            std::string name = lowerNetName(p.prop(p.def->netProp));
            int nd = partBase_[p.id];
            auto it = namedInView.find(name);
            if (it == namedInView.end()) namedInView[name] = nd;
            else both(it->second, nd);
        }
        for (auto& l : doc.netLabels) {
            const PartInst* p = doc.part(l.part);
            if (!p || !p->def || !p->inView(v) || l.pin < 0 || l.pin >= (int)p->def->pins.size() || l.name.empty()) continue;
            int nd = partBase_[l.part] + l.pin;
            std::string key = lowerNetName(l.name);
            auto it = namedInView.find(key);
            if (it == namedInView.end()) namedInView[key] = nd;
            else both(it->second, nd);
        }
        // wires
        SpatialHash ends(100);
        for (auto& w : doc.wires) {
            if (w.view != v) continue;
            int wn = wireNode_[w.id];
            for (int e = 0; e < 2; e++) {
                Vec2 pt = e == 0 ? w.pts.front() : w.pts.back();
                ends.add(pt, wn);
                if (w.ends[e].attached()) {
                    int pn = node(w.ends[e].part, w.ends[e].pin);
                    if (pn >= 0) { both(wn, pn); touched_[v][(size_t)pn] = 1; }
                } else {
                    pins.query(pt, kPinSnap, [&](int pn) { both(wn, pn); touched_[v][(size_t)pn] = 1; });
                }
            }
        }
        for (auto& w : doc.wires) {
            if (w.view != v) continue;
            int wn = wireNode_[w.id];
            for (int e = 0; e < 2; e++)
                ends.query(e == 0 ? w.pts.front() : w.pts.back(), 3, [&](int other) { both(wn, other); });
        }
        viewRoot_[v].resize((size_t)n);
        for (int i = 0; i < n; i++) viewRoot_[v][(size_t)i] = uf.find(i);
    }
    // Named nets (ground symbols, power labels, net labels). The key is case-folded,
    // so "gnd" and "GND" are one net; the display spelling is chosen separately below.
    std::map<std::string, int> named;
    for (auto& p : doc.parts) {
        if (!p.def || p.def->netProp.empty() || p.def->pins.empty()) continue;
        std::string key = lowerNetName(p.prop(p.def->netProp));
        int nd = partBase_[p.id];
        auto it = named.find(key);
        if (it == named.end()) named[key] = nd;
        else global.unite(it->second, nd);
    }
    // User labels join the same name map, so a pin labelled GND really is the ground
    // net of the GND symbols, and a label shared by two views is one net everywhere.
    for (auto& l : doc.netLabels) {
        const PartInst* p = doc.part(l.part);
        if (!p || !p->def || l.pin < 0 || l.pin >= (int)p->def->pins.size() || l.name.empty()) continue;
        int nd = partBase_[l.part] + l.pin;
        std::string key = lowerNetName(l.name);
        auto it = named.find(key);
        if (it == named.end()) named[key] = nd;
        else global.unite(it->second, nd);
    }

    // compact net ids
    std::unordered_map<int, int> rootToNet;
    globalNet_.assign((size_t)n, -1);
    netPins_.clear();
    for (auto& p : doc.parts) {
        if (!p.def) continue;
        int base = partBase_[p.id];
        for (size_t i = 0; i < p.def->pins.size(); i++) {
            int r = global.find(base + (int)i);
            auto it = rootToNet.find(r);
            int net;
            if (it == rootToNet.end()) { net = (int)netPins_.size(); rootToNet[r] = net; netPins_.emplace_back(); }
            else net = it->second;
            globalNet_[(size_t)(base + (int)i)] = net;
            netPins_[(size_t)net].push_back({p.id, (int)i});
        }
    }
    for (auto& w : doc.wires) {
        int wn = wireNode_[w.id];
        auto it = rootToNet.find(global.find(wn));
        globalNet_[(size_t)wn] = it == rootToNet.end() ? -1 : it->second;
    }
    numNets_ = (int)netPins_.size();
    // User labels per net: sorted and de-duplicated, so a net shorted to two labels
    // can be reported (and shown joined) instead of silently dropping one.
    netLabelsOf_.assign((size_t)numNets_, {});
    for (auto& l : doc.netLabels) {
        const PartInst* p = doc.part(l.part);
        if (!p || !p->def || l.pin < 0 || l.pin >= (int)p->def->pins.size() || l.name.empty()) continue;
        int nd = partBase_[l.part] + l.pin;
        int net = globalNet_[(size_t)nd];
        if (net < 0) continue;
        auto& names = netLabelsOf_[(size_t)net];
        if (std::find(names.begin(), names.end(), l.name) == names.end()) names.push_back(l.name);
    }
    for (auto& names : netLabelsOf_) std::sort(names.begin(), names.end());
    // Symbol names (GND / VCC / netProp parts) win over labels: the simulator looks
    // for "GND" by name and exports use the name as a node/key, so netName() must stay
    // a single token. All user labels of the net are still available (netLabelsOf) and
    // the UI shows them through netDisplayName().
    netNames_.assign((size_t)numNets_, "");
    netSymbolName_.assign((size_t)numNets_, "");
    for (auto& p : doc.parts) {
        if (!p.def || p.def->netProp.empty() || p.def->pins.empty()) continue;
        int net = globalNet_[(size_t)partBase_[p.id]];
        if (net >= 0 && netSymbolName_[(size_t)net].empty()) netSymbolName_[(size_t)net] = p.prop(p.def->netProp);
    }
    // The generated N<k> names must not collide with a name the user (or a symbol)
    // already gave another net: "N1" is a common net name in datasheets.
    std::set<std::string> taken;
    for (auto& names : netLabelsOf_) for (auto& n : names) taken.insert(lowerNetName(n));
    for (auto& n : netSymbolName_) if (!n.empty()) taken.insert(lowerNetName(n));
    int k = 1;
    for (int i = 0; i < numNets_; i++) {
        if (!netSymbolName_[(size_t)i].empty()) { netNames_[(size_t)i] = netSymbolName_[(size_t)i]; continue; }
        const auto& labels = netLabelsOf_[(size_t)i];
        if (labels.empty()) {
            std::string name;
            do { name = "N" + std::to_string(k++); } while (taken.count(lowerNetName(name)) > 0);
            netNames_[(size_t)i] = name;
            taken.insert(lowerNetName(name));
            continue;
        }
        netNames_[(size_t)i] = labels.front();  // sorted: one deterministic token
    }
}

std::string Connectivity::netDisplayName(int net) const {
    if (net < 0) return "?";
    std::string base = netName(net);
    const auto& labels = netLabelsOf(net);
    if (labels.empty()) return base;
    std::string joined;
    for (size_t i = 0; i < labels.size(); i++) joined += (i ? " / " : "") + labels[i];
    return joined == base ? base : base + " (" + joined + ")";
}

int Connectivity::netByName(const std::string& name) const {
    if (name.empty()) return -1;
    for (int i = 0; i < numNets_; i++)
        for (auto& l : netLabelsOf_[(size_t)i]) if (l == name) return i;
    for (int i = 0; i < numNets_; i++) if (netNames_[(size_t)i] == name) return i;
    return -1;
}

int Connectivity::netOf(int partId, int pin) const {
    int nd = node(partId, pin);
    return nd < 0 || nd >= (int)globalNet_.size() ? -1 : globalNet_[(size_t)nd];
}

int Connectivity::wireNet(int wireId) const {
    auto it = wireNode_.find(wireId);
    return it == wireNode_.end() ? -1 : globalNet_[(size_t)it->second];
}

int Connectivity::viewGroup(int view, int partId, int pin) const {
    int nd = node(partId, pin);
    return nd < 0 || nd >= (int)viewRoot_[view].size() ? -1 : viewRoot_[view][(size_t)nd];
}

bool Connectivity::pinConnectedInView(int view, int partId, int pin) const {
    int nd = node(partId, pin);
    return nd >= 0 && nd < (int)touched_[view].size() && touched_[view][(size_t)nd];
}

std::vector<RatLine> Connectivity::ratsnest(const Document& doc, int view, RoutingStatus* status) const {
    std::vector<RatLine> out;
    RoutingStatus st;
    std::unordered_map<int, const PartInst*> byId;
    for (auto& p : doc.parts) byId[p.id] = &p;
    for (int net = 0; net < numNets_; net++) {
        // Group the net's pins (in this view) by their in-view connectivity.
        std::map<int, std::vector<PinRef>> groups;
        int count = 0;
        for (auto& pr : netPins_[(size_t)net]) {
            auto it = byId.find(pr.part);
            if (it == byId.end() || !it->second->inView(view)) continue;
            // Breadboards only matter in breadboard view, and their unused holes never need routing.
            if (it->second->def->isBreadboard) continue;
            groups[viewGroup(view, pr.part, pr.pin)].push_back(pr);
            count++;
        }
        if (count < 2) continue;
        st.nets++;
        if (groups.size() <= 1) { st.routedNets++; continue; }
        // Prim's MST over groups using closest pin pairs.
        std::vector<std::vector<PinRef>> g;
        for (auto& kv : groups) g.push_back(kv.second);
        std::vector<bool> in(g.size(), false);
        in[0] = true;
        for (size_t added = 1; added < g.size(); added++) {
            float best = 1e30f;
            RatLine bl;
            size_t bj = 0;
            for (size_t i = 0; i < g.size(); i++) {
                if (!in[i]) continue;
                for (size_t jj = 0; jj < g.size(); jj++) {
                    if (in[jj]) continue;
                    for (auto& a : g[i])
                        for (auto& b : g[jj]) {
                            Vec2 pa = byId[a.part]->pinPos(a.pin, view), pb = byId[b.part]->pinPos(b.pin, view);
                            float dd = dist(pa, pb);
                            if (dd < best) { best = dd; bl = {pa, pb, a, b, net}; bj = jj; }
                        }
                }
            }
            in[bj] = true;
            out.push_back(bl);
            st.connectionsToRoute++;
        }
    }
    if (status) *status = st;
    return out;
}
