#include "doc.h"
#include "wire_path.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <iterator>
#include <set>
#include <limits>
#include <stdexcept>
#include <random>
#include <cstdlib>

#include "partmodels.h"

#include "history.h"  // base64 for the picture store
#include "connectivity_graph.h"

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

namespace {
std::string newIdentity() {
    std::random_device random;
    static constexpr char hex[] = "0123456789abcdef";
    std::string id;
    for (int i = 0; i < 8; ++i) {
        const unsigned value = random();
        for (int shift = 0; shift < 16; shift += 4) id += hex[(value >> shift) & 15];
    }
    return id;
}
}

Props PartInst::effectiveProps() const {
    Props out = def ? def->defaults : Props{};
    for (const auto& kv : props) out[kv.first] = kv.second;
    return out;
}

std::string PartInst::prop(const std::string& key) const {
    auto override = props.find(key);
    if (override != props.end()) return override->second;
    if (def) {
        auto value = def->defaults.find(key);
        if (value != def->defaults.end()) return value->second;
    }
    return {};
}

bool PartInst::bindDefinition(const pv::DocumentDefinition& exact) {
    if (!exact.descriptor() || !exact.part()) return false;
    definition = exact.descriptor();
    def = exact.part();
    type = def->type;
    return true;
}

bool PartInst::bindSnapshot(const pv::ResourceSnapshot& snapshot, std::string* err) {
    if (!snapshot || !snapshot->projection()["part"].isObject()) {
        if (err) *err = "resource has no part definition";
        return false;
    }
    auto model = std::make_shared<PartDef>();
    if (!partDefFromJson(snapshot->projection()["part"], *model)) {
        if (err) *err = "resource part definition is unreadable";
        return false;
    }
    definition = snapshot;
    def = std::move(model);
    type = def->type;
    return true;
}

const pv::ResourceSnapshot* Document::storedResource(const pv::DefinitionRef& ref) const {
    auto it = storedResources.find(ref);
    return it == storedResources.end() ? nullptr : &it->second;
}

void Document::storeResource(const pv::ResourceSnapshot& snapshot) {
    if (snapshot) storedResources.emplace(snapshot->ref(), snapshot);
}

Document::Document() : uid(newIdentity()), epoch_(newIdentity()) {}

void Document::touch() { revision = revision == std::numeric_limits<int>::max() ? 0 : revision + 1; }

int Document::newId() {
    if (nextId < 1 || nextId > kMaxObjectId) throw std::overflow_error("OBJECT_ID_EXHAUSTED");
    return nextId++;
}
int Document::newGroupId() {
    if (nextGroup < 1 || nextGroup > kMaxObjectId) throw std::overflow_error("GROUP_ID_EXHAUSTED");
    return nextGroup++;
}

std::string PartInst::pinAddress(int index) const {
    if (!def || index < 0 || index >= (int)def->pins.size()) return label + ".?";
    const PinDef& pin = def->pins[(size_t)index];
    if (def->isBreadboard) {
        bool tiled = prop("size") == "SYB-500" || def->title == "SYB-500" ||
                     prop("size") == "HUST EIC Lesson" || def->title == "HUST EIC Lesson";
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
    Document replacement;
    replacement.revision = revision;
    replacement.touch();
    *this = std::move(replacement);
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

PartInst& Document::addBoundPart(const pv::ResourceSnapshot& snapshot, Vec2 pos) {
    PartInst p;
    p.id = newId();
    std::string err;
    if (!p.bindSnapshot(snapshot, &err)) throw std::runtime_error("BOUND_PART_INVALID: " + err);
    p.label = nextLabel(p.def ? p.def->labelPrefix : "U");
    for (int v = 0; v < NUM_VIEWS; v++) p.place[v].pos = pos;
    if (p.def && (p.def->isBoard || p.def->isBreadboard)) parts.insert(parts.begin(), p);
    else parts.push_back(p);
    storeResource(snapshot);
    touch();
    return *part(p.id);
}

void Document::removeMembership(AssemblyInstance::ObjectKind kind, int id) {
    for (auto& assembly : assemblyInstances) {
        auto& ids = assembly.members[kind];
        ids.erase(std::remove(ids.begin(), ids.end(), id), ids.end());
    }
}

void Document::removePart(int id) {
    removeMembership(AssemblyInstance::Parts, id);
    ports.erase(std::remove_if(ports.begin(), ports.end(), [&](const DocumentPort& port) {
        if (!port.pin.attached() || port.pin.part != id) return false;
        removeMembership(AssemblyInstance::Ports, port.id);
        return true;
    }), ports.end());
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

static std::string lowerNetName(const std::string& s) { return pv::foldNetName(s); }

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
    return lowerNetName(a) == lowerNetName(b);
}

namespace { bool netNameValid(const std::string& name); }

static std::string trimNetName(const std::string& name) {
    const auto begin = name.find_first_not_of(' ');
    return begin == std::string::npos ? std::string() : name.substr(begin, name.find_last_not_of(' ') - begin + 1);
}

void Document::setNetLabel(int partId, int pinIndex, const std::string& raw) {
    const PartInst* p = part(partId);
    if (!p || !p->def || pinIndex < 0 || pinIndex >= (int)p->def->pins.size()) return;
    std::string name = trimNetName(raw);
    if (!name.empty() && !netNameValid(name)) return;
    const auto existing = std::find_if(netLabels.begin(), netLabels.end(), [&](const NetLabel& label) {
        return label.part == partId && label.pin == pinIndex;
    });
    const pv::NetScope scope = existing == netLabels.end() ? pv::NetScope{} : existing->scope;
    // Net names are case-insensitive in this tool: naming a pin "gnd" when "GND"
    // exists joins that net instead of creating a second, nearly identical one. Power
    // symbols are the strongest spelling, so their capitalisation is reused.
    for (auto& l : netLabels)
        if (l.scope.localId == scope.localId && l.name != name && sameNameFold(l.name, name)) { name = l.name; break; }
    for (auto& p : parts) {
        if (!p.def || p.def->netProp.empty() || p.netScope.localId != scope.localId) continue;
        std::string sym = p.prop(p.def->netProp);
        if (netNameValid(sym) && sameNameFold(sym, name)) { name = sym; break; }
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
    std::string clean = trimNetName(name);
    if (clean.empty()) return;
    for (auto& l : pins) setNetLabel(l.part, l.pin, clean);
}

void Document::clearNetLabels(const std::string& name) {
    std::string clean = trimNetName(name);
    if (clean.empty()) return;
    const auto before = netLabels.size();
    netLabels.erase(std::remove_if(netLabels.begin(), netLabels.end(), [&](const NetLabel& label) {
        return label.scope.global() && sameNameFold(label.name, clean);
    }), netLabels.end());
    if (netLabels.size() != before) touch();
}


void Document::removeWire(int id) {
    removeMembership(AssemblyInstance::Wires, id);
    ports.erase(std::remove_if(ports.begin(), ports.end(), [&](const DocumentPort& port) {
        if (port.wire != id) return false;
        removeMembership(AssemblyInstance::Ports, port.id);
        return true;
    }), ports.end());
    wires.erase(std::remove_if(wires.begin(), wires.end(), [&](const Wire& w) { return w.id == id; }), wires.end());
    touch();
}

void Document::removeNote(int id) {
    removeMembership(AssemblyInstance::Notes, id);
    notes.erase(std::remove_if(notes.begin(), notes.end(), [&](const Note& n) { return n.id == id; }), notes.end());
    touch();
}

void Document::removeAnno(int id) {
    removeMembership(AssemblyInstance::Annotations, id);
    annos.erase(std::remove_if(annos.begin(), annos.end(), [&](const Anno& a) { return a.id == id; }), annos.end());
    touch();
}

namespace {
bool sameTerminal(const WireEnd& a, const WireEnd& b) {
    if (a.attached()) return a.part == b.part && a.pin == b.pin;
    return a.junction != 0 && a.junction == b.junction;
}

// A single straight run has no freehand shape. Bow it gently in a
// consistent direction, independent of which terminal was drawn first.
std::vector<Vec2> bowWire(Vec2 a, Vec2 b) {
    float chord = dist(a,b);
    if (chord<.01f) return {a,b};
    Vec2 normal = perp(b-a)/chord;
    if (normal.y>0 || (normal.y==0 && normal.x<0)) normal = normal*-1;
    const float sag = std::min(180.f,.16f*chord);
    std::vector<Vec2> result{a};
    for (int i=1; i<16; ++i) {
        float t = i/16.f;
        Vec2 p = lerp(a,b,t) + normal*(4*sag*t*(1-t));
        // Native files limit board coordinates to ten million mil.
        result.push_back({std::clamp(p.x,-1e7f,1e7f),std::clamp(p.y,-1e7f,1e7f)});
    }
    result.push_back(b);
    return result;
}
} // namespace

bool defaultFreehand(const Document& doc, const WireEnd& end, int view) {
    if (end.free() || (view != -1 && !supportsFreehand(view))) return false;
    const Wire* newest = nullptr;
    int order = -1;
    for (const Wire& wire : doc.wires) {
        if (!supportsFreehand(wire.view) || (view != -1 && wire.view != view)) continue;
        for (const auto& other : wire.ends) {
            // Older saves lack explicit order. Use document order to break ties.
            if (sameTerminal(end, other) && other.attachmentOrder >= order) {
                newest = &wire;
                order = other.attachmentOrder;
            }
        }
    }
    if (newest) return newest->freehand;
    const auto* part = end.attached() ? doc.part(end.part) : nullptr;
    return part && defaultFreehand(*part);
}

void markWireAttached(Document& doc, Wire& wire, int end) {
    if (end < 0 || end > 1 || !supportsFreehand(wire.view)) return;
    WireEnd& current = wire.ends[end];
    current.attachmentOrder = 0;
    if (current.free()) return;
    int last = 0;
    std::vector<WireEnd*> prior;
    for (Wire& existing : doc.wires) {
        if (existing.view != wire.view) continue;
        for (auto& other : existing.ends) {
            if (&other == &current || !sameTerminal(current, other)) continue;
            last = std::max(last, other.attachmentOrder);
            prior.push_back(&other);
        }
    }
    if (last >= Document::kMaxObjectId) {
        // Compact only this terminal's timeline before it can overflow.
        std::stable_sort(prior.begin(), prior.end(), [](const WireEnd* a, const WireEnd* b) {
            return a->attachmentOrder < b->attachmentOrder;
        });
        last = 0;
        for (auto* earlier : prior) earlier->attachmentOrder = ++last;
    }
    current.attachmentOrder = last + 1;
}

bool setWireFreehand(const Document& doc, Wire& wire, bool freehand) {
    const auto& pts = wire.pts;
    if (!supportsFreehand(wire.view) || wire.freehand==freehand || pts.size()<2) return false;

    // Native T branches already have split hosts with bound endpoints.
    // Keep legacy visual T contacts in place too, without creating new
    // junctions, bindings or conductive edges. Order taps along the host.
    std::map<double,Vec2> anchors{{0,pts.front()},{double(pts.size()-1),pts.back()}};
    auto preserve = [&](Vec2 at) {
        float best = pv::visualWireJoinTolerance(wire.view);
        if (dist(at,pts.front())<=best || dist(at,pts.back())<=best) return;
        double index = 0;
        Vec2 foot;
        for (size_t i=1; i<pts.size(); ++i) {
            Vec2 p = closestOnSeg(at,pts[i-1],pts[i]);
            float d = dist(at,p);
            if (d>best) continue;
            float segment = dist(pts[i-1],pts[i]);
            if (segment==0) continue;
            best = d;
            foot = p;
            index = double(i-1) + std::min(1.f,dist(pts[i-1],p)/segment);
            if (!d) break;
        }
        if (index>0) anchors.emplace(index,foot);
    };
    for (const auto& other : doc.wires) {
        if (&other==&wire || (wire.id>0 && other.id==wire.id) ||
            other.view!=wire.view || other.pts.size()<2) continue;
        preserve(other.pts.front());
        preserve(other.pts.back());
    }
    for (const auto& junction : doc.junctions)
        if (junction.view==wire.view) preserve(junction.at);

    std::vector<Vec2> result{pts.front()};
    auto previous = anchors.begin();
    for (auto end=std::next(previous); end!=anchors.end(); previous=end++) {
        if (!freehand) {
            result.push_back(end->second);
            continue;
        }
        std::vector<Vec2> span{previous->second};
        for (size_t i=size_t(previous->first)+1; i<end->first; ++i) span.push_back(pts[i]);
        span.push_back(end->second);
        auto path = smoothWirePath(span);
        if (path.empty()) return false;
        if (path.size()==2) path=bowWire(span.front(),span.back());
        result.insert(result.end(),std::next(path.begin()),path.end());
    }
    wire.pts.swap(result);
    wire.freehand = freehand;
    wire.tidy = false;
    wire.autorouted = false;
    return true;
}

void Document::syncWireEnds() {
    for (auto& w : wires) {
        if (w.pts.size() < 2) continue;
        for (int e = 0; e < 2; e++) {
            WireEnd& end = w.ends[e];
            if (end.junction) {
                const auto junction = std::find_if(junctions.begin(), junctions.end(), [&](const Junction& j) { return j.id == end.junction; });
                if (junction == junctions.end() || junction->view != w.view) end = WireEnd();
                else (e == 0 ? w.pts.front() : w.pts.back()) = junction->at;
                continue;
            }
            if (!end.attached()) continue;
            const PartInst* p = part(end.part);
            if (!p || !p->def || end.pin >= (int)p->def->pins.size() || !p->inView(w.view)) { end = WireEnd(); continue; }
            Vec2 pos = p->pinPos(end.pin, w.view);
            if (e == 0) w.pts.front() = pos; else w.pts.back() = pos;
        }
    }
}

namespace {
constexpr const char* memberKeys[] = {"parts", "wires", "notes", "annotations", "junctions", "ports"};
constexpr double coordLimit = 10000000;
Json vec(Vec2 p) { Json a = Json::array(); a.push(p.x); a.push(p.y); return a; }
Vec2 vecOf(const Json& j) { return {j[size_t(0)].f(), j[size_t(1)].f()}; }
bool integer(const Json& j, double min, double max) { return j.exactSafeInteger() && j.num() >= min && j.num() <= max; }
bool real(const Json& j, double min, double max) { return j.isNumber() && j.num() >= min && j.num() <= max; }
bool point(const Json& j) {
    return j.isArray() && j.size() == 2 && real(j[size_t(0)], -coordLimit, coordLimit) &&
           real(j[size_t(1)], -coordLimit, coordLimit);
}
bool colorHex(const Json& value) {
    const auto& color = value.str();
    return (color.size() == 7 || color.size() == 9) && color.front() == '#' &&
           std::all_of(color.begin() + 1, color.end(), [](unsigned char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
           });
}
Json scopeJson(const pv::NetScope& scope) {
    Json j = Json::object();
    j.set("kind", scope.global() ? "global" : "local");
    if (!scope.global()) j.set("id", scope.localId);
    return j;
}
bool readScope(const Json& j, pv::NetScope& scope) {
    if (!j.isObject()) return false;
    if (j["kind"].str() == "global" && j.size() == 1) { scope = {}; return true; }
    if (j["kind"].str() == "local" && j.size() == 2 && pv::logicalId(j["id"].str())) {
        scope.localId = j["id"].str();
        return true;
    }
    return false;
}
bool netNameValid(const std::string& name) {
    std::string canonical;
    return !name.empty() && name.size() <= Document::kNetNameMax && name.front() != ' ' && name.back() != ' ' &&
           std::none_of(name.begin(), name.end(), [](unsigned char c) { return c < 32 || c == 127; }) &&
           Json(name).canonicalize(canonical);
}
Json stringProps(const Props& props) {
    Json j = Json::object();
    for (const auto& kv : props) j.set(kv.first, kv.second);
    return j;
}
std::string exactJson(const Json& j) {
    std::string result;
    if (!j.canonicalize(result)) throw std::runtime_error("DOCUMENT_CANONICAL_JSON");
    return result;
}
const char* legacyBoardId(const std::string& size) {
    if (size == "half+") return "breadboard-half-plus";
    if (size == "full+") return "breadboard-full-plus";
    if (size == "mini") return "breadboard-mini";
    if (size == "SYB-500") return "breadboard-syb-500";
    if (size == "HUST EIC Lesson") return "breadboard-hust-eic-lesson";
    return nullptr;
}

// T07 interop boundary: same ResourceValidationOptions::normalizeTemplate signature.
// Rows are verified by T04 after this projection (never by trusting a supplied hash).
bool normalizeDocumentTemplate(Json& j, pv::ResourceIssues& issues, const std::string& path) {
    auto fail = [&] { issues.add("INVALID_DOCUMENT_TEMPLATE", path); return false; };
    auto& part = *j.findMember("part");
    const auto& grid = j["grid"];
    if (!part["isBreadboard"].boolean() || grid["unit"].str() != "mil" ||
        !integer(grid["pitch_mil"], 100, 100) || !grid["anchor_pin"].isString() ||
        grid["mirror"].type() != Json::Bool || !grid["rotations"].isArray() || !grid["rotations"].size()) return fail();
    std::set<int> rotations;
    for (const auto& rot : grid["rotations"].items())
        if (!integer(rot, 0, 270) || rot.i() % 90 || !rotations.insert(rot.i()).second) return fail();
    std::set<std::string> connected, isolated;
    for (const auto& bus : part["buses"].items()) for (const auto& id : bus.items()) connected.insert(id.str());
    // Current templates declare isolated sockets in part. Keep the old document spelling readable.
    if (part.has("isolated_pins") && j.has("isolated_pins")) return fail();
    const auto& socketsOwner = part.has("isolated_pins") ? part : j;
    if (socketsOwner.has("isolated_pins")) {
        if (!socketsOwner["isolated_pins"].isArray()) return fail();
        for (const auto& id : socketsOwner["isolated_pins"].items())
            if (!id.isString() || connected.count(id.str()) || !isolated.insert(id.str()).second) return fail();
    }
    for (const auto& pin : part["pins"].items())
        if (!connected.count(pin["id"].str()) && !isolated.erase(pin["id"].str())) return fail();
    if (!isolated.empty()) return fail();
    auto& pins = *part.findMember("pins");
    Json anchor;
    for (const auto& pin : pins.items()) if (pin["id"].str() == grid["anchor_pin"].str()) anchor = pin["breadboard"];
    if (!point(anchor)) return fail();
    double ax = anchor[size_t(0)].num(), ay = anchor[size_t(1)].num();
    auto shift = [&](Json* p, bool socket = false) {
        if (!p || !point(*p)) return false;
        double x = (*p)[size_t(0)].num() - ax, y = (*p)[size_t(1)].num() - ay;
        if (std::abs(x) > coordLimit || std::abs(y) > coordLimit) return false;
        if (socket && (std::abs(x - float(x)) > .01 || std::abs(y - float(y)) > .01)) return false;
        *p = Json::array(); p->push(x); p->push(y);
        return true;
    };
    std::set<std::pair<float, float>> sockets;
    bool bb = false;
    for (const auto& view : part["views"].items()) {
        const auto& key = view.str();
        bb |= key == "breadboard";
        for (size_t n = 0; n < pins.size(); ++n) {
            auto* at = pins.findItem(n)->findMember(key);
            if (!shift(at, true)) return fail();
            if (key == "breadboard") {
                auto v = vecOf(*at);
                for (double f : {(*at)[size_t(0)].num(), (*at)[size_t(1)].num()})
                    if (std::abs(f - 100 * std::round(f / 100)) > .01) return fail();
                if (!sockets.emplace(v.x, v.y).second) return fail();
            }
        }
        if (auto* gfx = part.findMember("graphics")) if (auto* arr = gfx->findMember(key)) {
            for (size_t n = 0; n < arr->size(); ++n) {
                auto& prim = *arr->findItem(n);
                const auto kind = prim["k"].str();
                if (kind == "line" || kind == "rect") {
                    if (!shift(prim.findMember("a")) || !shift(prim.findMember("b"))) return fail();
                } else if (kind == "circle" || kind == "arc") {
                    if (!shift(prim.findMember("c"))) return fail();
                } else if (kind == "text") {
                    if (!shift(prim.findMember("at"))) return fail();
                } else if (kind == "poly") {
                    auto* pts = prim.findMember("pts");
                    if (!pts) return fail();
                    for (size_t m = 0; m < pts->size(); ++m) if (!shift(pts->findItem(m))) return fail();
                }
            }
        }
    }
    if (!bb) return fail();
    if (auto* holes = part.findMember("holes"))
        for (size_t n = 0; n < holes->size(); ++n) if (!shift(holes->findItem(n)->findMember("at"))) return fail();
    auto bounds = [&](Json* b) { return b->isObject() && shift(b->findMember("min")) && shift(b->findMember("max")); };
    if (auto* b = j.findMember("bounds")) if (!bounds(b)) return fail();
    for (auto name : {"regions", "display_addresses"}) if (auto* arr = j.findMember(name)) {
        if (!arr->isArray()) return fail();
        for (size_t n = 0; n < arr->size(); ++n) {
            auto& row = *arr->findItem(n);
            if (!row.isObject()) return fail();
            if (auto* p = row.findMember("at")) if (!shift(p)) return fail();
            if (auto* b = row.findMember("bounds")) if (!bounds(b)) return fail();
        }
    }
    return true;
}
pv::ResourceValidationOptions documentOptions() {
    auto options = pv::classicPartResourceOptions();
    options.allowResolvedLegacy = true;
    options.allowDocumentPcbSubstrate = true;
    options.allowDocumentDerivedComponent = true;
    options.normalizeTemplate = normalizeDocumentTemplate;
    return options;
}
const std::string* geometryOverride(const pv::ResourceSnapshot& definition, const Props& properties) {
    if (!definition) return nullptr;
    const auto& frozen = definition->projection()["variant"]["geometry_properties"];
    for (const auto& item : frozen.members()) {
        const auto found = properties.find(item.first);
        if (found != properties.end() && found->second != item.second.str()) return &item.first;
    }
    return nullptr;
}

void freezeGeometryProperties(Json& descriptor, Json& part, const PartInst& instance) {
    // Classic generators predate editable/geometry metadata. Take the
    // conservative set of all effective generator inputs rather than guessing
    // which knobs drive a pin, graphics, package or MCU configuration.
    if (!isBuiltinPartType(instance.type)) return;
    const auto effective = stringProps(instance.effectiveProps());
    auto variant = descriptor["variant"];
    variant.set("kind", "resolved");
    variant.set("geometry_properties", effective);
    descriptor.set("variant", std::move(variant));
    part.set("properties", effective);
}

bool historicalHalfPlusMatches(const Json& embedded, Json generated) {
    // Match the actual historical row, not a lossy PartDef projection of it.
    // The one proven delta is the appended palette size choice. Do not change
    // the runtime generator's definition or any native descriptor/hash.
    auto* defs = generated.findMember("propertyDefs");
    if (!defs || !defs->isArray() || defs->size() != 1) return false;
    auto* size = defs->findItem(0);
    const auto& options = (*size)["options"];
    constexpr const char* current[] = {"half+", "full+", "mini", "HUST EIC Lesson"};
    if ((*size)["key"].str() != "size" || !options.isArray() || options.size() != std::size(current)) return false;
    for (size_t i = 0; i < std::size(current); ++i) if (options[i].str() != current[i]) return false;
    Json historical = Json::array();
    for (size_t i = 0; i + 1 < std::size(current); ++i) historical.push(options[i]);
    size->set("options", std::move(historical));
    return exactJson(embedded) == exactJson(generated);
}

bool substrateOutlineMatches(const PartDef& saved, const PartDef& generated) {
    if (saved.type != "pcb_board" || generated.type != "pcb_board" ||
        saved.gfx[PCB].size() != 1 || generated.gfx[PCB].size() != 1) return false;
    const auto& a = saved.gfx[PCB].front(); const auto& b = generated.gfx[PCB].front();
    return a.kind == Prim::RECT && b.kind == Prim::RECT && dist(a.a, b.a) <= .01f && dist(a.b, b.b) <= .01f &&
           a.r == b.r && a.w == b.w && a.stroke == b.stroke && a.fill == b.fill;
}

// Common placed-substrate checks. Descriptor validation alone cannot see live
// instance overrides, code, scope or placement when a snapshot is already bound.
std::pair<const char*, std::string> substrateInstanceIssue(const PartInst& p) {
    if (p.type != "pcb_board" || !p.def || p.def->type != "pcb_board" || !p.def->isBoard ||
        p.def->views != (1u << PCB) || !p.def->pins.empty() || !p.def->buses.empty())
        return {"PCB_SUBSTRATE_TYPE", "/definition"};
    if (!p.code.empty()) return {"PCB_SUBSTRATE_NO_ELECTRICAL", "/code"};
    if (!p.netScope.global()) return {"NET_SCOPE_INVALID", "/net_scope"};
    if (!point(vec(p.place[PCB].pos))) return {"PLACEMENT_INVALID", "/placement/pcb"};
    for (const auto& item : p.props) if (item.first != "width" && item.first != "height" && item.first != "layers")
        return {"PCB_SUBSTRATE_PROPERTIES", pv::pointerChild("/properties", item.first)};
    return {nullptr, {}};
}

pv::ResourceSnapshot freezeClassic(const PartInst& part, Vec2& anchor, pv::ResourceIssues& issues,
                                   const std::string& path) {
    // A derived component is document-only too, but it is an ordinary part wearing
    // imported artwork: the substrate checks below do not apply to it.
    if (part.definition && part.definition->derived()) return part.definition;
    if ((part.definition && part.definition->documentOnly()) || (!part.definition && part.type == "pcb_board")) {
        const auto [code, field] = substrateInstanceIssue(part);
        if (code) { issues.add(code, path + field); return {}; }
    }
    if (part.definition) return part.definition;
    if (!part.def) { issues.add("DEFINITION_UNRESOLVED", path); return {}; }
    if (part.def->type != part.type) { issues.add("DEFINITION_TYPE_MISMATCH", path); return {}; }
    auto raw = partDefToJson(*part.def);
    if (isBuiltinPartType(part.type)) {
        // Resolve a comparison only. A preview/save must never regenerate or
        // replace the live PartDef, because attachments still index its pins.
        const auto expected = !isCustomType(part.type) ? getPartDef(part.type, part.effectiveProps()) : nullptr;
        if (!expected || (expected != part.def && exactJson(partDefToJson(*expected)) != exactJson(raw))) {
            issues.add("CLASSIC_DEFINITION_INPUT_MISMATCH", path,
                       "Resolve the edited generator variant before freezing the definition");
            return {};
        }
    }
    if (part.type == "pcb_board") {
        Json descriptor = Json::object(), meta = Json::object(), compatibility = Json::object();
        meta.set("id", "pcb_board"); meta.set("name", part.def->title);
        compatibility.set("legacy_type", "pcb_board");
        descriptor.set("format", pv::kComponentFormat); descriptor.set("version", pv::kComponentVersion);
        descriptor.set("meta", std::move(meta)); descriptor.set("compatibility", std::move(compatibility));
        freezeGeometryProperties(descriptor, raw, part);
        descriptor.set("part", std::move(raw));
        return pv::validateResource(descriptor, issues, documentOptions(), path).root;
    }
    if (!part.def->isBreadboard) {
        auto legacy = pv::validateResource(raw, issues, documentOptions(), path).root;
        if (!legacy) return {};
        // The standalone legacy part importer supplies display defaults (e.g.
        // silkscreen). Here the producer already resolved its classic PartDef;
        // retain that exact payload, while using the validated compatibility ID.
        auto frozen = legacy->projection();
        freezeGeometryProperties(frozen, raw, part);
        frozen.set("part", std::move(raw));
        return pv::validateResource(frozen, issues, documentOptions(), path).root;
    }

    const char* id = legacyBoardId(part.prop("size"));
    if (!id || part.def->pins.empty() || part.def->views != (1u << BB)) {
        issues.add("LEGACY_BOARD_VARIANT_UNRESOLVED", path);
        return {};
    }
    const auto& socket = part.def->pins.front();
    anchor = socket.pos[BB];
    Json doc = Json::object(), meta = Json::object(), grid = Json::object(), rotations = Json::array();
    doc.set("format", pv::kTemplateFormat); doc.set("version", pv::kTemplateVersion);
    meta.set("id", id); meta.set("name", part.def->title); doc.set("meta", meta);
    grid.set("anchor_pin", socket.id); grid.set("unit", "mil"); grid.set("pitch_mil", 100);
    for (int angle : {0, 90, 180, 270}) rotations.push(angle);
    grid.set("rotations", rotations); grid.set("mirror", true); doc.set("grid", grid);
    if (part.prop("size") == "SYB-500") {
        Json clamps = Json::array();
        for (auto name : {"J1R", "J1B", "J2R", "J2B"}) clamps.push(name);
        raw.set("isolated_pins", std::move(clamps));
    }
    freezeGeometryProperties(doc, raw, part);
    doc.set("part", std::move(raw));
    return pv::validateResource(doc, issues, documentOptions(), path).root;
}
} // namespace

bool Document::freezePartResource(const PartInst& part, pv::ResourceSnapshot& out, std::string* err) const {
    pv::ResourceIssues issues;
    Vec2 anchor;
    auto resource = freezeClassic(part, anchor, issues, "/parts");
    if (!resource) {
        if (err) *err = issues.report().issues.empty() ? std::string("DEFINITION_UNRESOLVED")
                                                       : issues.report().issues.front().code;
        return false;
    }
    out = std::move(resource);
    return true;
}

pv::ResourceValidationOptions documentResourceOptions() { return documentOptions(); }

Json Document::encode(bool legacyV3, bool timestamp) const {
    Json j = Json::object();
    j.set("format", legacyV3 ? pv::kLegacyProjectFormat : kFileFormat);
    j.set("version", legacyV3 ? 3 : kFileVersion);
    j.set("app", std::string(legacyV3 ? "designElectronics " : "ProtoVirtuo ") + kAppVersion);
    if (!uid.empty()) j.set("uid", uid);
    j.set("title", title);
    if (multiView && !legacyV3) j.set("multi_view", true);
    if (!author.empty()) j.set("author", author);
    if (!notesText.empty()) j.set(legacyV3 ? "notes" : "project_notes", notesText);
    if (timestamp) {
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
    std::map<pv::DefinitionRef, pv::ResourceSnapshot> resources;
    std::vector<pv::DefinitionRef> partRefs;
    std::map<int, Json> groups;
    pv::ResourceIssues issues;
    for (auto& p : parts) {
        Json o = Json::object();
        o.set("id", p.id);
        Vec2 anchor;
        if (legacyV3) {
            o.set("type", p.type);
            o.set("props", stringProps(p.effectiveProps()));
        } else {
            if (const auto* key = geometryOverride(p.definition, p.props))
                throw std::runtime_error("GEOMETRY_OVERRIDE_REQUIRES_NEW_DEFINITION: " + *key);
            auto resource = freezeClassic(p, anchor, issues, "/parts");
            if (!resource) throw std::runtime_error(issues.report().issues.front().code + ": " + p.type);
            resources.emplace(resource->ref(), resource);
            partRefs.push_back(resource->ref());
            o.set("definition", pv::definitionRefJson(resource->ref()));
            o.set("properties", stringProps(p.props));
            if (!p.def->netProp.empty()) o.set("net_scope", scopeJson(p.netScope));
        }
        o.set("label", p.label);
        Json views = Json::object();
        for (int v = 0; v < NUM_VIEWS; v++) {
            if (!p.inView(v)) continue;
            Json pv = Json::object();
            // Store the world position: template pins are anchor-relative, so the
            // original legacy anchor must be added back for both writers. A reopen
            // subtracts nothing because template anchors are already normalized to 0.
            pv.set("at", vec(p.place[v].pos + p.place[v].dir(anchor)));
            if (p.place[v].rot) pv.set(legacyV3 ? "rot" : "rotation", ((p.place[v].rot % 4 + 4) % 4) * 90);
            if (p.place[v].flip) pv.set("flip", true);
            if (p.hiddenIn(v)) pv.set("hidden", true);
            views.set(viewKey(v), pv);
        }
        o.set(legacyV3 ? "views" : "placement", views);
        if (p.locked) o.set("locked", true);
        if (p.group > 0) {
            if (legacyV3) o.set("group", p.group);
            else groups[p.group].push(p.id);
        }
        if (!p.code.empty()) o.set("code", p.code);
        parr.push(o);
    }
    j.set("parts", parr);
    if (!legacyV3) {
        // Save exactly what the parts reference, plus the base row a derived look borrows
        // (a derived row is invalid without its base in the same closure). Stored rows
        // that nothing references are dropped, so removing a part also drops its look.
        std::map<pv::DefinitionRef, pv::ResourceSnapshot> keep;
        for (auto& ref : partRefs) {
            auto it = resources.find(ref);
            if (it != resources.end()) keep.emplace(it->first, it->second);
        }
        for (auto& ref : partRefs) {
            auto it = keep.find(ref);
            if (it == keep.end()) continue;
            const auto& projection = it->second->projection();
            if (projection["variant"]["kind"].str() != "derived") continue;
            pv::DefinitionRef base;
            if (!pv::readDefinitionRef(projection["variant"]["base"], base)) continue;
            auto stored = storedResources.find(base);
            if (stored != storedResources.end()) keep.emplace(stored->first, stored->second);
        }
        resources.swap(keep);
        // Version 5 is written only when the file needs it: a derived look or imported
        // MESH artwork. Everything else stays at 4 so older 0.9.x builds keep opening it.
        bool needsV5 = false;
        for (auto& kv : resources) {
            const auto& projection = kv.second->projection();
            if (projection["variant"]["kind"].str() == "derived") { needsV5 = true; break; }
            const auto& gfx = projection["part"]["graphics"];
            for (auto view : {"breadboard", "schematic", "pcb"}) {
                for (auto& prim : gfx[view].items())
                    if (prim["k"].str() == "mesh") { needsV5 = true; break; }
                if (needsV5) break;
            }
            if (needsV5) break;
        }
        j.set("version", needsV5 ? pv::kProjectVersionMax : pv::kProjectVersionMin);
        Json rows = Json::array(), displayGroups = Json::array();
        for (const auto& row : resources) {
            Json o = pv::definitionRefJson(row.first);
            o.set("document", row.second->projection());
            rows.push(std::move(o));
        }
        for (const auto& group : groups) {
            Json o = Json::object(); o.set("id", group.first); o.set("members", group.second);
            displayGroups.push(std::move(o));
        }
        j.set("resources", std::move(rows));
        j.set("groups", std::move(displayGroups));
    }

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
            Json c;
            if (p && p->def && end.pin < (int)p->def->pins.size()) {
                c.set("part", end.part);
                c.set("pin", p->def->pins[end.pin].id);
                if (!legacyV3) c.set("kind", "pin");
            } else if (!legacyV3 && end.junction) {
                c.set("kind", "junction"); c.set("junction", end.junction);
            } else if (!end.free()) throw std::runtime_error("WIRE_BINDING_INVALID");
            if (!legacyV3 && supportsFreehand(w.view) && !end.free() && end.attachmentOrder > 0)
                o.set(e == 0 ? "from_order" : "to_order", end.attachmentOrder);
            if (!legacyV3 || !c.isNull()) o.set(e == 0 ? "from" : "to", std::move(c));
        }
        if (w.view == BB) o.set("color", colorToHex(w.color));
        if (w.view == PCB) {
            o.set("width", w.width);
            o.set("layer", w.layer == TOP ? "top" : "bottom");
            if (w.autorouted) o.set("autorouted", true);
        }
        if (w.freehand && supportsFreehand(w.view)) {
            // Legacy readers can display the sampled polyline as-is.
            if (!legacyV3) o.set("freehand", true);
        } else if (w.tidy) o.set("tidy", true);
        warr.push(o);
    }
    j.set("wires", warr);

    // Named nets: written sorted so two saves of the same design are byte-identical.
    if (!legacyV3) {
        std::vector<NetLabel> nl = netLabels;
        std::sort(nl.begin(), nl.end(), [](const NetLabel& a, const NetLabel& b) {
            return a.part < b.part || (a.part == b.part && a.pin < b.pin);
        });
        Json nla = Json::array();
        for (auto& l : nl) {
            Json o = Json::object();
            o.set("part", l.part);
            const auto* p = part(l.part);
            if (!p || !p->def || l.pin < 0 || size_t(l.pin) >= p->def->pins.size()) throw std::runtime_error("NAMED_PIN_UNRESOLVED");
            o.set("pin", p->def->pins[l.pin].id);
            o.set("net_scope", scopeJson(l.scope));
            o.set("name", l.name);
            nla.push(o);
        }
        j.set("named_nets", nla);
    }

    Json narr = Json::array();
    for (auto& n : notes) {
        Json o = Json::object();
        o.set("id", n.id);
        o.set("view", viewKey(n.view));
        o.set("at", vec(n.pos));
        o.set("size", vec(n.size));
        o.set("text", n.text);
        if (n.textSize != kNoteTextSize) o.set("textSize", n.textSize);
        if (n.hidden) o.set("hidden", true);
        if (n.layer) o.set("layer", n.layer);
        narr.push(o);
    }
    j.set(legacyV3 ? "notes_" : "notes", narr);

    // Annotations are part of the design, so they are written by both the full and the
    // compact form: undo snapshots and share links would otherwise lose the markup.
    Json aarr = Json::array();
    for (const auto& a : annos) {
        if (a.kind == AnnoKind::Image && a.image.empty()) throw std::runtime_error("IMAGE_UNRESOLVED");
        Json row = annoToJson(a);
        if (!legacyV3) {
            // The classic annotation writer rounded placement and omitted small
            // angular/text-size differences. Keep native snapshots lossless.
            row.set("a", vec(a.a)); row.set("b", vec(a.b));
            if (a.textSize != kNoteTextSize) row.set("textSize", a.textSize);
            if (a.kind == AnnoKind::Image && a.rotation != 0) row.set("rotation", a.rotation);
        }
        aarr.push(std::move(row));
    }
    j.set(legacyV3 ? "annos" : "annotations", aarr);

    // Living specs (see probe.h / doc.h). Optional: files without them load as before.
    if (!specs.empty()) {
        Json sa = Json::array();
        for (const auto& spec : specs) {
            Json o = Json::object();
            o.set("signal", spec.signal);
            o.set("check", spec.check);
            o.set("min", spec.lo);
            o.set("max", spec.hi);
            if (!spec.note.empty()) o.set("note", spec.note);
            if (!spec.author.empty()) o.set("author", spec.author);
            sa.push(std::move(o));
        }
        j.set("specs", std::move(sa));
    }

    // Snapshots and share payloads are self-contained too.
    {
        std::set<std::string> used;
        for (const auto& a : annos) if (!a.image.empty()) {
            if (!image(a.image)) throw std::runtime_error("IMAGE_UNRESOLVED");
            used.insert(a.image);
        }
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

    if (!legacyV3) {
        Json js = Json::array(), ps = Json::array(), as = Json::array();
        for (const auto& junction : junctions) {
            Json o = Json::object(); o.set("id", junction.id); o.set("view", viewKey(junction.view)); o.set("at", vec(junction.at));
            if (junction.view == PCB) {
                Json layers = Json::array();
                if (junction.layers & 1) layers.push("top");
                if (junction.layers & 2) layers.push("bottom");
                o.set("layers", layers);
                if (junction.layers == 3) o.set("via", true);
            }
            js.push(std::move(o));
        }
        for (const auto& port : ports) {
            Json o = Json::object(), binding = Json::object(); o.set("id", port.id); o.set("name", port.name);
            if (port.pin.attached()) {
                const auto* p = part(port.pin.part);
                if (!p || !p->def || size_t(port.pin.pin) >= p->def->pins.size()) throw std::runtime_error("PORT_BINDING_INVALID");
                binding.set("kind", "pin"); binding.set("part", p->id); binding.set("pin", p->def->pins[port.pin.pin].id);
            } else {
                binding.set("kind", "wire_end"); binding.set("wire", port.wire); binding.set("end", port.end);
            }
            o.set("binding", std::move(binding)); ps.push(std::move(o));
        }
        for (const auto& instance : assemblyInstances) {
            Json o = Json::object(), members = Json::object(), scopes = Json::array(); o.set("id", instance.id);
            for (int k = 0; k < AssemblyInstance::Count; ++k) {
                Json ids = Json::array(); for (int id : instance.members[k]) ids.push(id);
                members.set(memberKeys[k], std::move(ids));
            }
            for (const auto& id : instance.scopeIds) scopes.push(id);
            o.set("members", std::move(members)); o.set("scope_ids", std::move(scopes)); as.push(std::move(o));
        }
        j.set("junctions", std::move(js)); j.set("ports", std::move(ps)); j.set("assembly_instances", std::move(as));
    }
    return j;
}

Json Document::toJson(bool full, bool) const { return encode(false, full); }
std::string Document::serialize(bool) const { return exactJson(toJson()); }
std::string Document::snapshot() const { return exactJson(toJson(false)); }
std::string Document::compactJson() const { return snapshot(); }

static int viewFromKey(const std::string& s) {
    for (int v = 0; v < NUM_VIEWS; v++) if (s == viewKey(v)) return v;
    return -1;
}

bool Document::fromJson(const Json& j, std::string* err, pv::ValidationReport* report) {
    pv::ResourceIssues issues;
    struct FinalReport {
        pv::ResourceIssues& source;
        pv::ValidationReport* target;
        ~FinalReport() { if (target) *target = source.report(); }
    } finalReport{issues, report};
    if (err) err->clear();
    auto fail = [&](const std::string& code, const std::string& path) {
        if (err) *err = code + (path.empty() ? "" : " at " + path);
        issues.add(code, path);
        return false;
    };
    auto fields = [&](const Json& object, const std::string& path, Json::Type type,
                      std::initializer_list<const char*> keys) {
        for (const char* key : keys)
            if (object.has(key) && object[key].type() != type)
                return fail("PROJECT_FIELD_TYPE", pv::pointerChild(path, key));
        return true;
    };
    auto resourceFailure = [&] {
        if (err) {
            *err = "DEFINITION_VALIDATION_FAILED";
            for (const auto& issue : issues.report().issues) if (issue.severity == pv::Severity::Error) {
                *err = issue.code + " at " + issue.jsonPointer;
                break;
            }
        }
        return false;
    };
    const bool native = j["format"].str() == pv::kProjectFormat;
    if (!j.isObject() || (!native && j["format"].str() != pv::kLegacyProjectFormat))
        return fail("PROJECT_MARKER_UNSUPPORTED", "/format");
    if (!j["parts"].isArray() || (native && !integer(j["version"], pv::kProjectVersionMin, pv::kProjectVersionMax)) ||
        (!native && j.has("version") && !integer(j["version"], 1, 4)))
        return fail("PROJECT_VERSION_OR_SHAPE", "/version");
    const int version = j.has("version") ? j["version"].i() : 1;
    for (const auto* key : {"wires", native ? "notes" : "notes_", native ? "annotations" : "annos",
                            native ? "named_nets" : "netLabels"})
        if (j.has(key) && !j[key].isArray()) return fail("PROJECT_ARRAY_REQUIRED", pv::pointerChild("", key));
    if (!native && version < 4 && j["netLabels"].size()) return fail("LEGACY_LABEL_VERSION", "/netLabels");
    if (j.has("images") && !j["images"].isObject()) return fail("IMAGE_STORE_INVALID", "/images");
    if (native) {
        if (!fields(j, "", Json::String, {"title", "author", "project_notes", "app", "saved", "autosaveOf"}) ||
            !fields(j, "", Json::Object, {"rules", "github"}) ||
            !fields(j, "", Json::Bool, {"autosaveDirty", "multi_view"}) ||
            !fields(j["github"], "/github", Json::String, {"repo", "path", "branch"})) return false;
    }
    auto validUid = [](const Json& uid) {
        const auto& str = uid.str();
        return !str.empty() && str.size() <= 128 && std::all_of(str.begin(), str.end(), [](unsigned char c) {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
        });
    };
    if (native && !validUid(j["uid"])) return fail("UID_REQUIRED", "/uid");
    Document d;
    if (validUid(j["uid"])) d.uid = j["uid"].str();
    d.git.repo = j["github"]["repo"].str();
    d.git.path = j["github"]["path"].str();
    d.git.branch = j["github"]["branch"].str();
    d.title = j["title"].str("Untitled");
    d.multiView = native && j["multi_view"].boolean();
    d.author = j["author"].str();
    d.notesText = j[native ? "project_notes" : "notes"].str();
    const Json& rj = j["rules"];
    for (const char* key : {"traceWidth", "clearance", "viaPad", "viaDrill"})
        if (rj.has(key) && !real(rj[key], 0, coordLimit)) return fail("DESIGN_RULE_RANGE", pv::pointerChild("/rules", key));
    d.rules.traceWidth = rj["traceWidth"].f(24);
    d.rules.clearance = rj["clearance"].f(12);
    d.rules.viaPad = rj["viaPad"].f(40);
    d.rules.viaDrill = rj["viaDrill"].f(20);

    pv::DocumentResources resources;
    if (native && !resources.load(j["resources"], issues, documentOptions())) return resourceFailure();
    for (const auto& snapshot : resources.snapshots()) d.storeResource(snapshot);
    std::map<std::string, PartDefPtr> embedded;
    const Json* embeddedBreadboard = nullptr;
    if (!native) {
        if (j.has("library") && !j["library"].isArray()) return fail("LEGACY_LIBRARY_INVALID", "/library");
        for (size_t i = 0; i < j["library"].size(); ++i) {
            const auto& raw = j["library"][i];
            const auto path = pv::pointerChild("/library", i);
            const auto before = issues.report().errorCount;
            if (raw["type"].str() == "pcb_board") pv::validateLegacyDocumentPcbSubstrate(raw, issues, path);
            else pv::validateRawPart(raw, pv::ResourceKind::Component, true, issues, path);
            if (issues.report().errorCount != before) return resourceFailure();
            auto resolved = std::make_shared<PartDef>();
            if (!partDefFromJson(raw, *resolved)) return fail("LEGACY_DEFINITION_UNRESOLVED", path);
            auto inserted = embedded.emplace(resolved->type, resolved);
            if (!inserted.second) return fail("AMBIGUOUS_LEGACY_DEFINITION", path);
            if (resolved->type == "breadboard") embeddedBreadboard = &raw;
        }
    }
    int maxId = 0;
    std::set<int> seenIds;
    std::set<int> typedIds[AssemblyInstance::Count];
    auto id = [&](const Json& field, AssemblyInstance::ObjectKind kind, int& out) {
        if (!integer(field, 1, kMaxObjectId) || !seenIds.insert(field.i()).second) return false;
        out = field.i(); maxId = std::max(maxId, out); typedIds[kind].insert(out); return true;
    };
    // The historic writer embedded just one definition per type, even when the
    // file used multiple generator variants. Index all recoverable variants.
    std::map<std::string, std::set<std::string>> generated;
    std::vector<PartDefPtr> classicParts;
    bool verifiedHistoricalHalfPlus = false;
    if (!native) for (const auto& o : j["parts"].items()) {
        Props props;
        for (const auto& kv : o["props"].members()) props[kv.first] = kv.second.isString() ? kv.second.str() : kv.second.dump();
        auto type = o["type"].str();
        // Never let an installed override supply a definition for historical input.
        PartDefPtr def;
        if (isBuiltinPartType(type) && !isCustomType(type)) {
            if (type == "breadboard" && props.count("size") && !legacyBoardId(props["size"]))
                return fail("LEGACY_BOARD_VARIANT_UNRESOLVED", "/parts");
            def = getPartDef(type, props);
            if (def && embedded.count(type) && type != "pcb_board") {
                auto resolved = partDefToJson(*def);
                generated[type].insert(exactJson(resolved));
                const auto size = props.find("size");
                if (version == 1 && type == "breadboard" && embeddedBreadboard && !verifiedHistoricalHalfPlus &&
                    def->isBreadboard && resolved["properties"]["size"].str() == "half+" &&
                    (size == props.end() || size->second == "half+"))
                    verifiedHistoricalHalfPlus = historicalHalfPlusMatches(*embeddedBreadboard, std::move(resolved));
            }
        }
        classicParts.push_back(std::move(def));
    }
    if (const auto savedBoard = embedded.find("pcb_board"); savedBoard != embedded.end()) {
        // Historical .dez emitted one embedded row per type, copying a placed
        // variant's outline but retaining the generator defaults in that row.
        // The old reader used each instance's properties. Check the supplied
        // outline against those actual variants (not the embedded defaults).
        if (std::none_of(classicParts.begin(), classicParts.end(), [&](const PartDefPtr& def) {
                return def && substrateOutlineMatches(*savedBoard->second, *def);
            })) return fail("AMBIGUOUS_LEGACY_PCB_SUBSTRATE", "/library");
    }
    for (size_t i = 0; i < j["parts"].size(); ++i) {
        const auto& o = j["parts"][i];
        const auto path = pv::pointerChild("/parts", i);
        PartInst p;
        if (!id(o["id"], AssemblyInstance::Parts, p.id)) return fail("OBJECT_ID_INVALID", path + "/id");
        p.label = o["label"].str();
        for (auto field : {"label", "code"})
            if (o.has(field) && !o[field].isString()) return fail("PART_FIELD_TYPE", pv::pointerChild(path, field));
        if (o.has("locked") && o["locked"].type() != Json::Bool) return fail("PART_FIELD_TYPE", path + "/locked");
        const auto& props = o[native ? "properties" : "props"];
        if (!props.isObject() && (native || !props.isNull())) return fail("PART_PROPERTIES_INVALID", path);
        for (const auto& kv : props.members()) {
            if (native && !kv.second.isString()) return fail("PROPERTY_TYPE", pv::pointerChild(path + "/properties", kv.first));
            p.props[kv.first] = kv.second.isString() ? kv.second.str() : kv.second.dump();
        }
        if (native) {
            pv::DefinitionRef ref;
            if (!pv::readDefinitionRef(o["definition"], ref)) return fail("DEFINITION_REF_INVALID", path + "/definition");
            const auto* exact = resources.resolve(ref);
            if (!exact || !p.bindDefinition(*exact)) return fail("DEFINITION_UNRESOLVED", path + "/definition");
            if (const auto* key = geometryOverride(p.definition, p.props))
                return fail("GEOMETRY_OVERRIDE_REQUIRES_NEW_DEFINITION", pv::pointerChild(path + "/properties", *key));
            if ((!p.def->netProp.empty() && !readScope(o["net_scope"], p.netScope)) ||
                (p.def->netProp.empty() && o.has("net_scope")))
                return fail("NET_SCOPE_INVALID", path + "/net_scope");
            if (!p.def->netProp.empty() && !netNameValid(p.prop(p.def->netProp)) &&
                !(p.netScope.global() && p.definition->projection().has("compatibility")))
                return fail("NET_SYMBOL_NAME_INVALID", path + "/properties");
        } else {
            p.type = o["type"].str();
            auto saved = embedded.find(p.type);
            p.def = classicParts[i];
            if (p.def && saved != embedded.end() && p.type != "pcb_board") {
                auto wire = exactJson(partDefToJson(*saved->second));
                if (!generated[p.type].count(wire) && !(p.type == "breadboard" && verifiedHistoricalHalfPlus))
                    return fail("AMBIGUOUS_LEGACY_OVERRIDE", path);
            } else if (saved != embedded.end() && !isBuiltinPartType(p.type)) p.def = saved->second;
            if (!p.def) return fail("LEGACY_DEFINITION_UNRESOLVED", path);
        }
        const auto& placement = o[native ? "placement" : "views"];
        if (!placement.isObject() && (native || !placement.isNull())) return fail("PLACEMENT_REQUIRED", path);
        unsigned placed = 0;
        for (const auto& kv : placement.members()) {
            const int v = viewFromKey(kv.first);
            const auto where = pv::pointerChild(path + (native ? "/placement" : "/views"), kv.first);
            const auto& rot = kv.second[native ? "rotation" : "rot"];
            if (v < 0 || !kv.second.isObject() || !point(kv.second["at"]) ||
                (native && !p.inView(v)) || (kv.second.has(native ? "rotation" : "rot") &&
                 (!integer(rot, native ? 0 : -360, native ? 270 : 360) || rot.i() % 90 != 0)))
                return fail("PLACEMENT_INVALID", where);
            for (auto flag : {"flip", "hidden"})
                if (kv.second.has(flag) && kv.second[flag].type() != Json::Bool) return fail("PLACEMENT_INVALID", where);
            p.place[v].pos = vecOf(kv.second["at"]);
            p.place[v].rot = (rot.i() / 90 % 4 + 4) % 4;
            p.place[v].flip = kv.second["flip"].boolean();
            if (kv.second["hidden"].boolean()) p.hidden |= 1u << v;
            placed |= 1u << v;
        }
        if (native && placed != p.def->views) return fail("PLACEMENT_VIEW_MISSING", path + "/placement");
        if (native && p.definition->ref().kind == pv::ResourceKind::Template) {
            const auto& grid = p.definition->projection()["grid"];
            const auto& choices = grid["rotations"].items();
            for (int v = 0; v < NUM_VIEWS; ++v) if (p.inView(v)) {
                if ((p.place[v].flip && !grid["mirror"].boolean()) ||
                    std::none_of(choices.begin(), choices.end(), [&](const Json& rot) { return rot.i() == p.place[v].rot * 90; }))
                    return fail("TEMPLATE_PLACEMENT_UNSUPPORTED", path + "/placement");
            }
        }
        p.locked = o["locked"].boolean();
        if (!native && o.has("group") && !integer(o["group"], 0, kMaxObjectId)) return fail("GROUP_ID_INVALID", path);
        p.group = native ? 0 : o["group"].i();
        p.code = o["code"].str();
        if (!native && p.code.empty() && p.props.count("code")) { p.code = p.props["code"]; p.props.erase("code"); }
        if ((p.definition && p.definition->documentOnly() && !p.definition->derived()) || (!native && p.type == "pcb_board")) {
            auto [code, field] = substrateInstanceIssue(p);
            if (!native && field.rfind("/properties/", 0) == 0) field.replace(0, 11, "/props");
            if (code) return fail(code, path + field);
        }
        d.parts.push_back(std::move(p));
    }
    auto view = [&](const Json& o) { return viewFromKey(o["view"].str(native ? "" : "breadboard")); };
    auto bindPin = [&](const Json& binding, WireEnd& end) {
        if (!integer(binding["part"], 1, kMaxObjectId) || !binding["pin"].isString()) return false;
        const auto* owner = d.part(binding["part"].i());
        if (!owner) return false;
        const int pin = owner->def->pinIndex(binding["pin"].str());
        if (pin < 0) return false;
        end.part = owner->id; end.pin = pin;
        return true;
    };
    if (native) {
        for (const auto* key : {"junctions", "ports", "assembly_instances"})
            if (!j[key].isArray()) return fail("PROJECT_ARRAY_REQUIRED", pv::pointerChild("", key));
        for (size_t i = 0; i < j["junctions"].size(); ++i) {
            const auto& o = j["junctions"][i];
            const auto path = pv::pointerChild("/junctions", i);
            Junction item;
            if (!id(o["id"], AssemblyInstance::Junctions, item.id) || (item.view = view(o)) < 0 || !point(o["at"]))
                return fail("JUNCTION_INVALID", path);
            item.at = vecOf(o["at"]);
            if (item.view == PCB) {
                if (!o["layers"].isArray()) return fail("JUNCTION_LAYER_INVALID", path);
                for (const auto& layer : o["layers"].items()) {
                    unsigned bit = layer.str() == "top" ? 1 : layer.str() == "bottom" ? 2 : 0;
                    if (!bit || (item.layers & bit)) return fail("JUNCTION_LAYER_INVALID", path);
                    item.layers |= bit;
                }
                if (!item.layers || (o.has("via") && o["via"].type() != Json::Bool) ||
                    ((item.layers == 3) != o["via"].boolean())) return fail("JUNCTION_LAYER_INVALID", path);
            } else if (o.has("layers") || o.has("via")) return fail("JUNCTION_LAYER_INVALID", path);
            d.junctions.push_back(item);
        }
    }
    const auto pinLayers = [](const PartInst& p, int pin) {
        return p.def->pins[pin].smd() ? (p.place[PCB].flip ? 2u : 1u) : 3u;
    };
    for (size_t i = 0; i < j["wires"].size(); ++i) {
        const auto& o = j["wires"][i];
        const auto path = pv::pointerChild("/wires", i);
        Wire w;
        if (!id(o["id"], AssemblyInstance::Wires, w.id) || (w.view = view(o)) < 0 ||
            !o["points"].isArray() || o["points"].size() < 2) return fail("WIRE_INVALID", path);
        for (const auto& pt : o["points"].items()) {
            if (!point(pt)) return fail("WIRE_POINT_INVALID", path + "/points");
            w.pts.push_back(vecOf(pt));
        }
        if (native && (!fields(o, path, Json::Bool, {"autorouted", "tidy", "freehand"}) ||
                       !fields(o, path, Json::String, {"color"}))) return false;
        if (o.has("color")) {
            if (native && !colorHex(o["color"])) return fail("INVALID_COLOR", path + "/color");
            w.color = parseColor(o["color"].str(), w.color);
        }
        if (o.has("width") && !real(o["width"], 0, coordLimit)) return fail("WIRE_WIDTH_INVALID", path);
        w.width = o["width"].f(24);
        const auto layer = o["layer"].str();
        if ((w.view == PCB && (native || o.has("layer")) && layer != "top" && layer != "bottom") ||
            (native && w.view != PCB && o.has("layer"))) return fail("WIRE_LAYER_INVALID", path);
        w.layer = layer == "bottom" ? BOTTOM : TOP;
        for (int e = 0; e < 2; ++e) {
            const auto key = e == 0 ? "from" : "to";
            const auto& binding = o[key];
            if (binding.isNull() && (!native || o.has(key))) continue;
            const auto at = e == 0 ? w.pts.front() : w.pts.back();
            if (!binding.isObject()) return fail("WIRE_BINDING_INVALID", path + "/" + key);
            if (!native || binding["kind"].str() == "pin") {
                if ((native && binding.size() != 3) || !bindPin(binding, w.ends[e])) return fail("WIRE_BINDING_INVALID", path + "/" + key);
                const auto* p = d.part(w.ends[e].part);
                if (!p->inView(w.view) || (w.view == PCB && !(pinLayers(*p, w.ends[e].pin) & (1u << w.layer))))
                    return fail("WIRE_PIN_VIEW_OR_LAYER", path + "/" + key);
                if (native && dist(at, p->pinPos(w.ends[e].pin, w.view)) > .01f)
                    return fail("WIRE_ENDPOINT_POSITION", path + "/" + key);
            } else if (binding["kind"].str() == "junction" && binding.size() == 2 &&
                       integer(binding["junction"], 1, kMaxObjectId)) {
                int ref = binding["junction"].i();
                const auto found = std::find_if(d.junctions.begin(), d.junctions.end(), [&](const Junction& item) { return item.id == ref; });
                if (found == d.junctions.end() || found->view != w.view || dist(at, found->at) > .01f ||
                    (w.view == PCB && !(found->layers & (1u << w.layer)))) return fail("JUNCTION_BINDING_INVALID", path + "/" + key);
                w.ends[e].junction = ref;
            } else return fail("WIRE_BINDING_INVALID", path + "/" + key);
        }
        for (int e = 0; native && e < 2; ++e) {
            const char* key = e == 0 ? "from_order" : "to_order";
            if (!o.has(key)) continue;
            if (!supportsFreehand(w.view) || w.ends[e].free() || !integer(o[key], 1, kMaxObjectId))
                return fail("WIRE_ATTACHMENT_ORDER_INVALID", path + "/" + key);
            w.ends[e].attachmentOrder = o[key].i();
        }
        w.freehand = native && o["freehand"].boolean();
        if (w.freehand && (!supportsFreehand(w.view) || o["tidy"].boolean() || o["autorouted"].boolean()))
            return fail("WIRE_FREEHAND_INVALID", path + "/freehand");
        w.autorouted = o["autorouted"].boolean(); w.tidy = o["tidy"].boolean();
        d.wires.push_back(std::move(w));
    }
    const auto noteKey = native ? "notes" : "notes_";
    for (size_t i = 0; i < j[noteKey].size(); ++i) {
        const auto& o = j[noteKey][i];
        const auto path = pv::pointerChild(pv::pointerChild("", noteKey), i);
        Note n;
        if (!id(o["id"], AssemblyInstance::Notes, n.id) || (n.view = view(o)) < 0 || !point(o["at"]) ||
            (o.has("size") && !point(o["size"])) || (o.has("layer") && !integer(o["layer"], 0, kMaxObjectId)) ||
            (o.has("textSize") && !real(o["textSize"], 24, 400))) return fail("NOTE_INVALID", path);
        if (native && (!fields(o, path, Json::String, {"text"}) || !fields(o, path, Json::Bool, {"hidden"}))) return false;
        n.pos = vecOf(o["at"]);
        if (o.has("size")) n.size = vecOf(o["size"]);
        n.text = o["text"].str(); n.textSize = o["textSize"].f(kNoteTextSize);
        n.hidden = o["hidden"].boolean(); n.layer = o["layer"].i();
        d.notes.push_back(std::move(n));
    }
    const auto annoKey = native ? "annotations" : "annos";
    for (size_t i = 0; i < j[annoKey].size(); ++i) {
        const auto& o = j[annoKey][i];
        const auto path = pv::pointerChild(pv::pointerChild("", annoKey), i);
        // The historical readers skip a kind they do not know before checking its
        // geometry. Native files stay strict.
        AnnoKind legacyKind;
        if (!native && !annoKindFromKey(o["kind"].str("rect"), &legacyKind)) continue;
        int annoId;
        if (!id(o["id"], AssemblyInstance::Annotations, annoId) || view(o) < 0 || !point(o["a"]) || !point(o["b"]) ||
            (o.has("layer") && !integer(o["layer"], 0, kMaxObjectId)) ||
            (o.has("widthStep") && !integer(o["widthStep"], 0, 3)) ||
            (o.has("textSize") && !real(o["textSize"], 24, 400)) ||
            (o.has("rotation") && !real(o["rotation"], -coordLimit, coordLimit))) return fail("ANNOTATION_INVALID", path);
        if (native && (!fields(o, path, Json::String, {"kind", "stroke", "fill", "text", "font", "image"}) ||
                       !fields(o, path, Json::Bool, {"dashed", "point", "framed", "hidden"}))) return false;
        if (native && (!o.has("kind") || (o.has("font") && o["font"].str() != "mono" && o["font"].str() != "ui")))
            return fail("ANNOTATION_INVALID", path);
        if (native) for (auto field : {"stroke", "fill"})
            if (o.has(field) && !colorHex(o[field])) return fail("INVALID_COLOR", pv::pointerChild(path, field));
        Anno anno;
        if (!annoFromJson(o, &anno)) return fail("ANNOTATION_KIND_UNSUPPORTED", path);
        if (anno.kind == AnnoKind::Image && anno.image.empty()) return fail("IMAGE_UNRESOLVED", path + "/image");
        d.annos.push_back(std::move(anno));
    }
    const auto labelKey = native ? "named_nets" : "netLabels";
    const auto& labels = j[labelKey];
    std::map<PinRef, size_t> labelPositions;
    for (size_t i = 0; i < labels.size(); ++i) {
        const auto& o = labels[i];
        const auto path = pv::pointerChild(pv::pointerChild("", labelKey), i);
        WireEnd end;
        pv::NetScope scope;
        std::string name;
        if (native) {
            if (!bindPin(o, end)) return fail("NAMED_PIN_UNRESOLVED", path);
            if (!readScope(o["net_scope"], scope)) return fail("NET_SCOPE_INVALID", path + "/net_scope");
            name = o["name"].str();
            if (!netNameValid(name)) return fail("NET_LABEL_UNREPRESENTABLE", path + "/name");
        } else {
            const auto* part = integer(o["part"], 1, kMaxObjectId) ? d.part(o["part"].i()) : nullptr;
            auto warn = [&](auto code, auto key) { issues.add(code, pv::pointerChild(path, key), {}, pv::Severity::Warning); };
            if (!part) { warn("LEGACY_LABEL_MISSING_PART", "part"); continue; }
            if (!integer(o["pin"], 0, double(part->def->pins.size()) - 1)) { warn("LEGACY_LABEL_MISSING_PIN", "pin"); continue; }
            end.part = part->id; end.pin = o["pin"].i(); name = cleanNetName(o["name"].str());
            if (name.empty()) { warn("LEGACY_LABEL_EMPTY_NAME", "name"); continue; }
            if (!netNameValid(name)) return fail("NET_LABEL_UNREPRESENTABLE", path + "/name");
        }
        auto inserted = labelPositions.emplace(PinRef{end.part, end.pin}, d.netLabels.size());
        if (!inserted.second && native) return fail("NAMED_PIN_DUPLICATE", path);
        NetLabel label{end.part, end.pin, std::move(name), std::move(scope)};
        if (inserted.second) d.netLabels.push_back(std::move(label));
        else d.netLabels[inserted.first->second] = std::move(label);
    }
    if (native) {
        if (j.has("specs")) {
            if (!j["specs"].isArray()) return fail("PROJECT_ARRAY_REQUIRED", "/specs");
            static const std::set<std::string> checks = {"frequency", "duty", "mean", "range", "swing", "no_damage"};
            for (size_t i = 0; i < j["specs"].size(); ++i) {
                const auto& o = j["specs"][i];
                const auto path = pv::pointerChild("/specs", i);
                Spec spec;
                if (!o.isObject() || !o["signal"].isString() || !o["check"].isString() || !checks.count(o["check"].str()))
                    return fail("SPEC_INVALID", path);
                spec.signal = o["signal"].str();
                spec.check = o["check"].str();
                if (!real(o["min"], -1e6, 1e6) || !real(o["max"], -1e6, 1e6)) return fail("SPEC_INVALID", path + "/min");
                spec.lo = o["min"].f();
                spec.hi = o["max"].f();
                if (o.has("note") && !o["note"].isString()) return fail("SPEC_INVALID", path + "/note");
                if (o.has("author") && !o["author"].isString()) return fail("SPEC_INVALID", path + "/author");
                spec.note = o["note"].str();
                spec.author = o["author"].str();
                d.specs.push_back(std::move(spec));
            }
        }
        for (size_t i = 0; i < j["ports"].size(); ++i) {
            const auto& o = j["ports"][i]; const auto path = pv::pointerChild("/ports", i);
            DocumentPort p;
            const auto& bind = o["binding"];
            if (!id(o["id"], AssemblyInstance::Ports, p.id) || !o["name"].isString() || bind.size() != 3)
                return fail("PORT_INVALID", path);
            p.name = o["name"].str();
            if (bind["kind"].str() == "pin") {
                if (!bindPin(bind, p.pin)) return fail("PORT_BINDING_INVALID", path + "/binding");
            } else if (bind["kind"].str() == "wire_end" && integer(bind["wire"], 1, kMaxObjectId) &&
                       d.wire(bind["wire"].i()) && integer(bind["end"], 0, 1)) {
                p.wire = bind["wire"].i(); p.end = bind["end"].i();
            } else return fail("PORT_BINDING_INVALID", path + "/binding");
            d.ports.push_back(std::move(p));
        }
        std::set<int> instanceIds, ownedObjects;
        std::map<std::string, int> ownedScopes;
        for (size_t i = 0; i < j["assembly_instances"].size(); ++i) {
            const auto& o = j["assembly_instances"][i]; const auto path = pv::pointerChild("/assembly_instances", i);
            AssemblyInstance instance;
            if (!integer(o["id"], 1, kMaxObjectId) || !instanceIds.insert(o["id"].i()).second ||
                !o["members"].isObject() || !o["scope_ids"].isArray()) return fail("ASSEMBLY_INSTANCE_INVALID", path);
            instance.id = o["id"].i();
            for (int k = 0; k < AssemblyInstance::Count; ++k) {
                const auto& items = o["members"][memberKeys[k]];
                const auto where = pv::pointerChild(path + "/members", memberKeys[k]);
                if (!items.isArray()) return fail("ASSEMBLY_MEMBER_ARRAY_REQUIRED", where);
                for (const auto& item : items.items()) {
                    if (!integer(item, 1, kMaxObjectId) || !typedIds[k].count(item.i()) || !ownedObjects.insert(item.i()).second)
                        return fail("ASSEMBLY_MEMBER_INVALID", where);
                    instance.members[k].push_back(item.i());
                }
            }
            for (const auto& scope : o["scope_ids"].items()) {
                if (!pv::logicalId(scope.str()) || !ownedScopes.emplace(scope.str(), instance.id).second)
                    return fail("ASSEMBLY_SCOPE_INVALID", path + "/scope_ids");
                instance.scopeIds.push_back(scope.str());
            }
            auto validateMemberScope = [&](const pv::NetScope& scope) {
                if (scope.global()) return true;
                return std::find(instance.scopeIds.begin(), instance.scopeIds.end(), scope.localId) != instance.scopeIds.end();
            };
            for (int partId : instance.members[AssemblyInstance::Parts]) {
                if (!validateMemberScope(d.part(partId)->netScope)) return fail("ASSEMBLY_SCOPE_INVALID", path);
                for (const auto& label : d.netLabels)
                    if (label.part == partId && !validateMemberScope(label.scope)) return fail("ASSEMBLY_SCOPE_INVALID", path);
            }
            d.assemblyInstances.push_back(std::move(instance));
        }
        std::set<int> groups;
        if (j.has("groups") && !j["groups"].isArray()) return fail("GROUP_INVALID", "/groups");
        for (const auto& o : j["groups"].items()) {
            if (!integer(o["id"], 1, kMaxObjectId) || !groups.insert(o["id"].i()).second || !o["members"].isArray() || o["members"].size() < 2)
                return fail("GROUP_INVALID", "/groups");
            for (const auto& member : o["members"].items()) {
                auto* p = integer(member, 1, kMaxObjectId) ? d.part(member.i()) : nullptr;
                if (!p || p->group) return fail("GROUP_MEMBER_INVALID", "/groups");
                p->group = o["id"].i();
            }
        }
    }
    for (auto& kv : j["images"].members()) {
        ImageBlob blob;
        const auto path = pv::pointerChild("/images", kv.first);
        if (native && (!kv.second["mime"].isString() || !kv.second["data"].isString()))
            return fail("IMAGE_FIELD_TYPE", path);
        blob.mime = kv.second["mime"].str();
        if (!integer(kv.second["w"], 1, kMaxObjectId) || !integer(kv.second["h"], 1, kMaxObjectId))
            return fail("IMAGE_SIZE_INVALID", path);
        blob.w = kv.second["w"].i(); blob.h = kv.second["h"].i();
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
        if (blob.bytes.empty() || imageKey(blob) != kv.first) return fail("IMAGE_CONTENT_INVALID", path);
        d.images.emplace(kv.first, std::move(blob));
    }
    for (size_t i = 0; i < d.annos.size(); ++i) {
        const auto& anno = d.annos[i];
        if (anno.kind == AnnoKind::Image && !d.image(anno.image))
            return fail("IMAGE_UNRESOLVED", pv::pointerChild(pv::pointerChild("", annoKey), i) + "/image");
    }
    for (auto key : {"nextId", "nextGroup"})
        if (j.has(key) && !integer(j[key], 1, double(kMaxObjectId) + 1)) return fail("ALLOCATOR_INVALID", pv::pointerChild("", key));
    d.nextId = std::max(j["nextId"].i(1), maxId + 1);
    d.nextGroup = j["nextGroup"].i(1);
    d.normalizeGroups();
    if (!native) {
        d.syncWireEnds(); // same as the historical readers, before comparing semantics
        Connectivity before;
        before.build(d, (version == 4 || j["app"].str() == "designElectronics 0.9.0") ? Connectivity::Semantics::Legacy090 : Connectivity::Semantics::Legacy087);
        for (auto& p : d.parts) {
            const auto path = "/parts/" + std::to_string(&p - d.parts.data());
            Vec2 anchor;
            auto resource = freezeClassic(p, anchor, issues, path);
            if (!resource || !resources.add(resource)) return resourceFailure();
            const auto* exact = resources.resolve(resource->ref());
            auto old = p.def;
            p.bindDefinition(*exact);
            for (int v = 0; v < NUM_VIEWS; ++v) if (old->inView(v)) {
                const Xform oldPose = p.place[v];
                p.place[v].pos += p.place[v].dir(anchor);
                if (!point(vec(p.place[v].pos))) return fail("LEGACY_GEOMETRY_UNREPRESENTABLE", path);
                for (size_t n = 0; n < old->pins.size(); ++n)
                    if (dist(oldPose.apply(old->pins[n].pos[v]), p.pinPos(int(n), v)) > .01f)
                        return fail("LEGACY_GEOMETRY_UNREPRESENTABLE", path);
            }
        }
        Connectivity after;
        after.build(d);
        if (!before.samePartition(after)) return fail("LEGACY_CONNECTIVITY_UNREPRESENTABLE", "/wires");
    }
    d.revision = revision;
    d.touch();
    *this = std::move(d);
    return true;
}

bool Document::deserialize(const std::string& text, std::string* err, pv::ValidationReport* report) {
    StrictJsonError strict;
    Json parsed;
    if (!Json::parseStrict(text, parsed, strict, std::numeric_limits<size_t>::max())) {
        if (err) *err = strict.code + " at " + strict.pointer;
        if (report) { pv::ResourceIssues issues; issues.add(strict.code, strict.pointer); *report = issues.report(); }
        return false;
    }
    return fromJson(parsed, err, report);
}

bool Document::commitEdit(Document candidate, const std::string& expectedEpoch,
                          pv::Revision expectedRevision, std::string* err) {
    auto fail = [&](const char* code) { if (err) *err = code; return false; };
    if (err) err->clear();
    if (expectedEpoch != epoch_ || expectedRevision != liveRevision_ || candidate.uid != uid ||
        candidate.epoch_ != epoch_ || candidate.liveRevision_ != liveRevision_)
        return fail("STALE_DOCUMENT");
    try {
        const auto original = snapshot();
        const auto text = candidate.snapshot();
        if (text == original) return true;
        Document checked;
        if (!checked.deserialize(text, err)) return false;
        if (checked.snapshot() == original) return true;
        if (!pv::canAdvanceRevision(liveRevision_)) return fail("REVISION_EXHAUSTED");
        checked.epoch_ = epoch_;
        checked.liveRevision_ = liveRevision_ + 1;
        checked.revision = revision;
        checked.touch();
        *this = std::move(checked);
        return true;
    } catch (const std::exception& e) {
        if (err) *err = e.what();
        return false;
    }
}

bool Document::restoreSnapshot(const std::string& text, std::string* err) {
    Document candidate;
    if (!candidate.deserialize(text, err)) return false;
    // The owner has already selected the receipt at the history boundary.
    // Restoring its content must not publish the decoder's replacement stamp.
    candidate.epoch_ = epoch_;
    candidate.liveRevision_ = liveRevision_;
    return commitEdit(std::move(candidate), epoch_, liveRevision_, err);
}

bool Document::exportLegacyV3(std::string& out, std::string* err) const {
    auto fail = [&](const char* reason) {
        if (err) *err = std::string("LEGACY_BEHAVIOR_UNREPRESENTABLE: ") + reason;
        return false;
    };
    // Certified subset: the old reader ignores netLabels and embedded definitions
    // for builtins. Do not emulate a named connection by inventing copper/wires.
    if (!netLabels.empty() || !ports.empty() || !junctions.empty() || !assemblyInstances.empty())
        return fail("named pin labels, ports, junctions or assembly membership");
    if (!annos.empty() || !notes.empty()) return fail("decorations are not in the certified subset");
    try {
        for (const auto& p : parts) {
            if ((p.type != "resistor" && p.type != "ground") || !p.def || !p.code.empty() ||
                p.group || p.hidden || p.locked || isCustomType(p.type) || !p.netScope.global() ||
                (p.definition && (!p.definition->projection().has("compatibility") || p.definition->projection().has("electrical"))))
                return fail("uncertified component, behavior or layout");
            auto baseline = getPartDef(p.type, {});
            if (!baseline || p.effectiveProps() != baseline->defaults ||
                exactJson(partDefToJson(*p.def)) != exactJson(partDefToJson(*baseline)))
                return fail("component differs from the certified old-reader variant");
        }
        Json candidate = encode(true, false);
        candidate.set("app", "designElectronics 0.8.7");
        // The 0.8.7 writer's precision is part of the certificate. Check the
        // exact candidate geometry rather than relying on reader acceptance.
        const auto bytes = candidate.dump(-1);
        Document replay;
        if (!replay.deserialize(bytes, nullptr)) return fail("candidate could not be reloaded");
        Json replayProjection = replay.encode(true, false);
        replayProjection.set("app", "designElectronics 0.8.7");
        if (exactJson(candidate) != exactJson(replayProjection)) return fail("candidate geometry or behavior changed");
        Connectivity current, oldReader;
        current.build(*this);
        oldReader.build(replay, Connectivity::Semantics::Legacy087);
        for (const auto& wire : wires)
            if (current.wireNet(wire.id) >= 0 && oldReader.wireNet(wire.id) < 0)
                return fail("pure-wire conductor identity does not exist in the old reader");
        if (!current.samePartition(oldReader)) return fail("candidate conductor partition changed");
        out = bytes;
        if (err) err->clear();
        return true;
    } catch (const std::exception&) { return fail("candidate could not be projected"); }
}

// ---------------------------------------------------------------------------
// Connectivity
// ---------------------------------------------------------------------------

int Connectivity::node(int partId, int pin) const {
    const auto it = partNodes_.find(partId);
    if (it == partNodes_.end() || pin < 0 || pin >= it->second.second) return -1;
    return it->second.first + pin;
}

void Connectivity::build(const Document& doc, Semantics semantics) {
    breadboardOnly_ = semantics == Semantics::Breadboard;
    const bool native = semantics == Semantics::Native || breadboardOnly_;
    const bool old = semantics == Semantics::Legacy087;
    // One extraction, one source of truth. The shared graph owns the historical node
    // numbering, the spatial contact/proximity rules, the per-view and global
    // union-find and the local named-net keys; Connectivity only turns components
    // into net ids and names. Never run a second contact or proximity
    // implementation here: a rule change must land in src/connectivity_graph.h so
    // export, assembly boundary analysis and diagnostics see the same physics.
    const pv::GraphSemantics graphSemantics = native ? pv::GraphSemantics::Native
                                                    : semantics == Semantics::Legacy090
                                                          ? pv::GraphSemantics::Legacy090
                                                          : pv::GraphSemantics::Legacy087;
    pv::ConductiveGraphRules graphRules;
    // The production partition does not need the locatable T/junction findings, and
    // skipping them keeps every connectivity rebuild cheap. Export, assembly boundary
    // analysis and tests request them explicitly through the extractor.
    graphRules.diagnostics = false;
    graphRules.breadboardOnly = breadboardOnly_;
    const pv::ConductiveGraph graph = pv::extractConductiveGraph(doc, graphSemantics, graphRules);

    partNodes_.clear();
    wireNode_.clear();
    for (auto& p : doc.parts)
        partNodes_.emplace(p.id, std::make_pair(graph.pinBase(p.id), graph.pinCount(p.id)));
    for (auto& w : doc.wires) wireNode_[w.id] = graph.wireNode(w.id);
    const int n = graph.nodeCount();

    globalRoot_ = graph.globalRoots();
    for (int v = 0; v < NUM_VIEWS; v++) {
        viewRoot_[v] = graph.viewRoots(v);
        touched_[v] = graph.touchedMarks(v);
    }

    // compact net ids
    std::unordered_map<int, int> rootToNet;
    globalNet_.assign((size_t)n, -1);
    netPins_.clear();
    for (auto& p : doc.parts) {
        if (!p.def) continue;
        int base = partNodes_.at(p.id).first;
        for (size_t i = 0; i < p.def->pins.size(); i++) {
            int r = globalRoot_[(size_t)(base + (int)i)];
            auto it = rootToNet.find(r);
            int net;
            if (it == rootToNet.end()) { net = (int)netPins_.size(); rootToNet[r] = net; netPins_.emplace_back(); }
            else net = it->second;
            globalNet_[(size_t)(base + (int)i)] = net;
            netPins_[(size_t)net].push_back({p.id, (int)i});
        }
    }
    for (auto& w : doc.wires) {
        if (breadboardOnly_ && w.view != BB) continue;
        int wn = wireNode_[w.id];
        const int root = globalRoot_[(size_t)wn];
        auto it = rootToNet.find(root);
        if (native && it == rootToNet.end()) {
            const int net = int(netPins_.size());
            rootToNet.emplace(root, net);
            netPins_.emplace_back();
            globalNet_[size_t(wn)] = net;
        } else globalNet_[size_t(wn)] = it == rootToNet.end() ? -1 : it->second;
    }
    numNets_ = (int)netPins_.size();
    // User labels per net: sorted and de-duplicated, so a net shorted to two labels
    // can be reported (and shown joined) instead of silently dropping one.
    netLabelsOf_.assign((size_t)numNets_, {});
    if (!old) for (auto& l : doc.netLabels) {
        const PartInst* p = doc.part(l.part);
        if (!p || !p->def || l.pin < 0 || l.pin >= (int)p->def->pins.size() || l.name.empty()) continue;
        int nd = partNodes_.at(l.part).first + l.pin;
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
        int net = globalNet_[(size_t)partNodes_.at(p.id).first];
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

bool Connectivity::samePartition(const Connectivity& other) const {
    if (partNodes_ != other.partNodes_ || wireNode_ != other.wireNode_ || globalRoot_ != other.globalRoot_) return false;
    for (int v = 0; v < NUM_VIEWS; ++v) if (viewRoot_[v] != other.viewRoot_[v]) return false;
    return true;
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
    int found = -1;
    for (int i = 0; i < numNets_; ++i) {
        const auto& labels = netLabelsOf_[size_t(i)];
        if (netNames_[size_t(i)] != name && std::find(labels.begin(), labels.end(), name) == labels.end()) continue;
        if (found >= 0) return -1; // an unscoped lookup cannot choose between multiple scopes
        found = i;
    }
    return found;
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
