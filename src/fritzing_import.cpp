// designElectronics — Fritzing import: parts and borrowed breadboard looks.
//
// Ported from upstream designElectronics 0d0b690 (MIT, © Nesara Hippla) for the
// matching and the generated part, adapted to this fork's exact-resource document
// model: a borrowed look is a document-only derived component (variant.kind
// "derived") instead of an instance field plus a process-wide registry.
#include "fritzing_import.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "json.h"
#include "resources/resource_validation.h"

namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

// ---- pin matching (upstream helpers) ---------------------------------------

std::string normName(const std::string& s) {
    std::string n;
    for (char c : s)
        if (std::isalnum((unsigned char)c) || c == '+') n += (char)std::toupper((unsigned char)c);
    if (!n.empty() && n[0] == '+') n.erase(0, 1);
    static const std::map<std::string, std::string> alias = {
        {"33V", "3V3"}, {"3V3", "3V3"}, {"VCC33", "3V3"}, {"V33", "3V3"}, {"33", "3V3"},
        {"5V", "5V"}, {"5V0", "5V"}, {"V5", "5V"}, {"VIN", "VIN"}, {"VI", "VIN"},
        {"GND", "GND"}, {"GROUND", "GND"}, {"VSS", "GND"}, {"0V", "GND"}, {"G", "GND"},
        {"RST", "RST"}, {"RESET", "RST"}, {"NRST", "RST"}, {"EN", "EN"}, {"CHPU", "EN"}, {"CHIPPU", "EN"}, {"CHEN", "EN"},
        {"VCC", "VCC"}, {"VDD", "VCC"}};
    auto it = alias.find(n);
    if (it != alias.end()) return it->second;
    static const char* pre[] = {"GPIO", "IO", "GP", "D", "P"};
    for (const char* p : pre) {
        size_t l = std::strlen(p);
        if (n.size() > l && n.compare(0, l, p) == 0 &&
            std::all_of(n.begin() + (long)l, n.end(), [](char c) { return std::isdigit((unsigned char)c); }))
            return "#" + std::to_string(std::atoi(n.c_str() + l));
    }
    return n;
}

// every name a pin goes by ("D0/RX" -> D0, RX)
std::vector<std::string> pinKeys(const std::string& name, const std::string& id) {
    std::vector<std::string> keys;
    std::string cur;
    auto add = [&](const std::string& s) {
        std::string k = normName(s);
        if (!k.empty() && std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
    };
    for (char c : name + "/") {
        if (c == '/' || c == '|' || c == ',') {
            if (!cur.empty()) add(cur);
            cur.clear();
        } else cur += c;
    }
    if (keys.empty()) add(id);
    return keys;
}

Vec2 rotQ(Vec2 p, int k) {
    switch (((k % 4) + 4) % 4) {
        case 1: return {-p.y, p.x};
        case 2: return {-p.x, -p.y};
        case 3: return {p.y, -p.x};
        default: return p;
    }
}

float median(std::vector<float> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[v.size() / 2];
}

uint64_t fnv(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    return h;
}

// ---- JSON of a primitive (mirrors partDefToJson so the descriptor round-trips) ----

Json vec(Vec2 v) {
    Json a = Json::array();
    a.push(Json(v.x));
    a.push(Json(v.y));
    return a;
}

const char* kindName(Prim::Kind k) {
    switch (k) {
        case Prim::LINE: return "line";
        case Prim::RECT: return "rect";
        case Prim::CIRCLE: return "circle";
        case Prim::TEXT: return "text";
        case Prim::POLY: return "poly";
        case Prim::ARC: return "arc";
        case Prim::MESH: return "mesh";
    }
    return "line";
}

Json primToJson(const Prim& p) {
    Json o = Json::object();
    o.set("k", kindName(p.kind));
    switch (p.kind) {
        case Prim::LINE: o.set("a", vec(p.a)); o.set("b", vec(p.b)); break;
        case Prim::RECT: o.set("a", vec(p.a)); o.set("b", vec(p.b)); if (p.r > 0) o.set("r", p.r); break;
        case Prim::CIRCLE: o.set("c", vec(p.a)); o.set("r", p.r); break;
        case Prim::ARC: o.set("c", vec(p.a)); o.set("r", p.r); o.set("a0", p.a0); o.set("a1", p.a1); break;
        case Prim::TEXT: o.set("at", vec(p.a)); o.set("text", p.text); o.set("size", p.size); o.set("align", p.align); break;
        case Prim::POLY:
        case Prim::MESH: {
            Json pts = Json::array();
            for (auto& q : p.pts) pts.push(vec(q));
            o.set("pts", pts);
            break;
        }
    }
    if (p.w > 0) o.set("w", p.w);
    if (p.stroke & 0xFF) o.set("stroke", colorToHex(p.stroke));
    if (p.fill & 0xFF) o.set("fill", colorToHex(p.fill));
    if (p.tag) o.set("tag", p.tag);
    return o;
}

Json primsToJson(const std::vector<Prim>& prims) {
    Json arr = Json::array();
    for (auto& p : prims) arr.push(primToJson(p));
    return arr;
}

std::string firstIssue(const pv::ResourceIssues& issues) {
    for (auto& issue : issues.report().issues)
        if (issue.severity == pv::Severity::Error) return issue.code + (issue.jsonPointer.empty() ? "" : " at " + issue.jsonPointer);
    return issues.report().issues.empty() ? std::string("validation failed") : issues.report().issues.front().code;
}

std::string slug(const std::string& text) {
    std::string id;
    for (char c : text) id += std::isalnum((unsigned char)c) ? (char)std::tolower((unsigned char)c) : '_';
    if (id.empty()) id = "part";
    if (id.size() > 40) {
        char h[24];
        std::snprintf(h, sizeof h, "_%08llx", (unsigned long long)(fnv(text) & 0xffffffffu));
        id = id.substr(0, 31) + h;
    }
    return id;
}

}  // namespace

bool makeFritzingSkin(const FzPart& fz, const PartDef& base, FzSkin& out, std::string* report) {
    if (base.isBoard || base.isBreadboard) {
        if (report) *report = "This part cannot take a look.";
        return false;
    }
    struct Ours {
        int idx;
        std::vector<std::string> keys;
        Vec2 pos;
    };
    std::vector<Ours> ours;
    for (size_t i = 0; i < base.pins.size(); i++)
        ours.push_back({(int)i, pinKeys(base.pins[i].name, base.pins[i].id), base.pins[i].pos[BB]});
    if (ours.empty()) {
        if (report) *report = "This part has no pins to match.";
        return false;
    }
    std::vector<const FzConnector*> theirs;
    for (auto& c : fz.conns)
        if (c.hasBB) theirs.push_back(&c);
    if (theirs.empty()) {
        if (report) *report = "The part drawing has no connector positions.";
        return false;
    }
    std::vector<std::vector<std::string>> theirKeys;
    for (auto* c : theirs) theirKeys.push_back(pinKeys(c->name, c->id));

    auto keyCount = [](const std::vector<std::vector<std::string>>& all, const std::string& k) {
        int n = 0;
        for (auto& ks : all)
            if (std::find(ks.begin(), ks.end(), k) != ks.end()) n++;
        return n;
    };
    std::vector<std::vector<std::string>> ourKeys;
    for (auto& o : ours) ourKeys.push_back(o.keys);
    std::vector<std::pair<int, int>> named;
    for (size_t i = 0; i < ours.size(); i++)
        for (auto& k : ours[i].keys) {
            if (keyCount(ourKeys, k) != 1 || keyCount(theirKeys, k) != 1) continue;
            for (size_t j = 0; j < theirs.size(); j++)
                if (std::find(theirKeys[j].begin(), theirKeys[j].end(), k) != theirKeys[j].end()) {
                    named.push_back({(int)i, (int)j});
                    break;
                }
            break;
        }

    int bestRot = 0, bestScore = -1;
    Vec2 bestOff;
    const float tol = 45;
    for (int k = 0; k < 4; k++) {
        std::vector<Vec2> cands;
        if (named.size() >= 2) {
            std::vector<float> dx, dy;
            for (auto& pr : named) {
                Vec2 d = ours[(size_t)pr.first].pos - rotQ(theirs[(size_t)pr.second]->bb, k);
                dx.push_back(d.x);
                dy.push_back(d.y);
            }
            cands.push_back({median(dx), median(dy)});
        }
        Vec2 olo(1e30f, 1e30f), ohi(-1e30f, -1e30f), tlo = olo, thi = ohi;
        for (auto& o : ours) {
            olo = {std::min(olo.x, o.pos.x), std::min(olo.y, o.pos.y)};
            ohi = {std::max(ohi.x, o.pos.x), std::max(ohi.y, o.pos.y)};
        }
        for (auto* t : theirs) {
            Vec2 q = rotQ(t->bb, k);
            tlo = {std::min(tlo.x, q.x), std::min(tlo.y, q.y)};
            thi = {std::max(thi.x, q.x), std::max(thi.y, q.y)};
        }
        cands.push_back((olo + ohi) * 0.5f - (tlo + thi) * 0.5f);
        for (Vec2 off : cands) {
            int score = 0;
            for (auto& o : ours)
                for (auto* t : theirs)
                    if (dist(o.pos, rotQ(t->bb, k) + off) < tol) {
                        score++;
                        break;
                    }
            for (auto& pr : named)
                if (dist(ours[(size_t)pr.first].pos, rotQ(theirs[(size_t)pr.second]->bb, k) + off) < tol) score++;
            if (score > bestScore) {
                bestScore = score;
                bestRot = k;
                bestOff = off;
            }
        }
    }
    std::vector<int> match(ours.size(), -1);
    std::vector<bool> used(theirs.size(), false);
    auto place = [&](const FzConnector* t) { return rotQ(t->bb, bestRot) + bestOff; };
    for (size_t i = 0; i < ours.size(); i++) {
        float bd = tol;
        int bj = -1;
        for (size_t j = 0; j < theirs.size(); j++) {
            if (used[j]) continue;
            float d = dist(ours[i].pos, place(theirs[j]));
            bool same = false;
            for (auto& k : ours[i].keys)
                if (std::find(theirKeys[j].begin(), theirKeys[j].end(), k) != theirKeys[j].end()) same = true;
            if (same) d *= 0.5f;
            if (d < bd) {
                bd = d;
                bj = (int)j;
            }
        }
        if (bj >= 0) {
            match[i] = bj;
            used[(size_t)bj] = true;
        }
    }
    for (auto& pr : named)
        if (match[(size_t)pr.first] < 0 && !used[(size_t)pr.second]) {
            match[(size_t)pr.first] = pr.second;
            used[(size_t)pr.second] = true;
        }
    int matched = 0;
    for (int m : match)
        if (m >= 0) matched++;
    if (matched > 0) {
        for (size_t i = 0; i < ours.size(); i++)
            if (match[i] >= 0) {
                bestOff += ours[i].pos - place(theirs[(size_t)match[i]]);
                break;
            }
    }
    std::string rep;
    std::vector<std::string> unmatched;
    for (size_t i = 0; i < ours.size(); i++)
        if (match[i] < 0) unmatched.push_back(base.pins[i].name);
    const bool enough = matched >= 2 && (float)matched >= 0.75f * (float)ours.size();
    if (!enough) {
        rep = "Only " + std::to_string(matched) + " of " + std::to_string(ours.size()) + " pins of " + base.title +
              " could be matched to connectors of " + fz.title + ", so its look was not changed.";
        if (report) *report = rep;
        return false;
    }

    out = FzSkin();
    out.forType = base.type;
    out.title = fz.title;
    out.source = fz.file + (fz.url.empty() ? "" : " (" + fz.url + ")");
    out.author = fz.author;
    out.license = "Part artwork - check its license (community parts are often CC BY-SA)";
    auto tf = [&](Vec2 p) { return rotQ(p, bestRot) + bestOff; };
    for (Prim p : fz.bbGfx) {
        if (p.kind == Prim::RECT) {
            Vec2 a = tf(p.a), b = tf(p.b);
            p.a = {std::min(a.x, b.x), std::min(a.y, b.y)};
            p.b = {std::max(a.x, b.x), std::max(a.y, b.y)};
        } else {
            p.a = tf(p.a);
            p.b = tf(p.b);
        }
        if (p.kind == Prim::TEXT && bestRot) {
            p.a0 += 90.f * (float)bestRot;
            while (p.a0 > 180) p.a0 -= 360;
        }
        for (auto& q : p.pts) q = tf(q);
        out.gfx.push_back(std::move(p));
    }
    PartDef tmp;
    tmp.gfx[BB] = out.gfx;
    tmp.views = 1u << BB;
    tmp.computeBounds();
    Rect art = tmp.bounds[BB];
    float rowX = snapf(art.x, 100), rowY = snapf(art.b() + 150, 100);
    int extra = 0;
    for (size_t i = 0; i < ours.size(); i++) {
        Vec2 p = match[i] >= 0 ? place(theirs[(size_t)match[i]]) : Vec2(rowX + 100.f * (float)extra++, rowY);
        out.pins[base.pins[i].id] = p;
    }
    std::string sig = fz.moduleId + "|" + fz.title + "|" + base.type + "|" + std::to_string(fz.bbGfx.size()) + "|" +
                      std::to_string(bestRot);
    for (auto& kv : out.pins) sig += kv.first + std::to_string((int)kv.second.x) + "," + std::to_string((int)kv.second.y);
    char h[24];
    std::snprintf(h, sizeof h, "fz-%016llx", (unsigned long long)fnv(sig));
    out.id = h;

    rep = "Matched " + std::to_string(matched) + " of " + std::to_string(ours.size()) + " pins";
    if (bestRot) rep += " (drawing turned " + std::to_string(bestRot * 90) + " degrees)";
    rep += ".";
    if (!unmatched.empty()) {
        rep += " Not in the drawing, placed in a row below it: ";
        for (size_t i = 0; i < unmatched.size(); i++) rep += (i ? ", " : "") + unmatched[i];
        rep += ".";
    }
    if (report) *report = rep;
    return true;
}

PartDef fritzingPartDef(const FzPart& fz) {
    PartDef d;
    d.type = "fz_" + slug(fz.moduleId.empty() ? fz.title : fz.moduleId);
    d.title = fz.title;
    d.category = "Custom";
    d.description = fz.description;
    if (!fz.author.empty()) d.description += (d.description.empty() ? "" : " ") + std::string("Part drawing by ") + fz.author + ".";
    d.description += " Imported from " + fz.file + " - breadboard drawing and connections only (no simulation, no PCB footprint).";
    d.labelPrefix = fz.label;
    d.views = (1u << BB) | (1u << SCH);
    d.gfx[BB] = fz.bbGfx;
    Vec2 lo(1e30f, 1e30f), hi(-1e30f, -1e30f);
    bool any = false;
    for (auto& c : fz.conns)
        if (c.hasBB) {
            lo = {std::min(lo.x, c.bb.x), std::min(lo.y, c.bb.y)};
            hi = {std::max(hi.x, c.bb.x), std::max(hi.y, c.bb.y)};
            any = true;
        }
    Rect art = any ? Rect::fromPoints(lo, hi) : Rect();
    float rowX = any ? art.x : 0, rowY = (any ? art.b() : 0) + 200;
    size_t n = fz.conns.size(), left = (n + 1) / 2, right = n - left;
    float boxW = 600, boxH = (float)std::max(left, right) * 100 + 100;
    for (size_t i = 0; i < n; i++) {
        const FzConnector& c = fz.conns[i];
        PinDef p;
        p.id = c.id;
        p.name = c.name;
        p.pos[BB] = c.hasBB ? c.bb : Vec2(rowX + 100.f * (float)i, rowY);
        bool l = i < left;
        float y = 100.f * (float)(l ? i : i - left) + 100;
        p.pos[SCH] = l ? Vec2(-100, y) : Vec2(boxW + 100, y);
        d.pins.push_back(p);
        Prim ln;
        ln.kind = Prim::LINE;
        ln.a = p.pos[SCH];
        ln.b = l ? Vec2(0, y) : Vec2(boxW, y);
        ln.w = 10;
        ln.stroke = rgba(40, 40, 40);
        d.gfx[SCH].push_back(ln);
        Prim tx;
        tx.kind = Prim::TEXT;
        tx.text = c.name.size() > 10 ? c.name.substr(0, 10) : c.name;
        tx.size = 45;
        tx.align = l ? 0 : 2;
        tx.a = l ? Vec2(25, y) : Vec2(boxW - 25, y);
        tx.fill = rgba(40, 40, 40);
        d.gfx[SCH].push_back(tx);
    }
    Prim box;
    box.kind = Prim::RECT;
    box.a = {0, 0};
    box.b = {boxW, boxH};
    box.w = 12;
    box.stroke = rgba(40, 40, 40);
    box.fill = rgba(255, 255, 240);
    d.gfx[SCH].insert(d.gfx[SCH].begin(), box);
    Prim title;
    title.kind = Prim::TEXT;
    title.text = fz.title.size() > 24 ? fz.title.substr(0, 24) : fz.title;
    title.size = 50;
    title.a = {boxW / 2, boxH + 60};
    title.fill = rgba(40, 40, 120);
    d.gfx[SCH].push_back(title);
    for (auto& b : fz.buses) {
        std::vector<int> bus;
        for (auto& cid : b) {
            int i = d.pinIndex(cid);
            if (i >= 0) bus.push_back(i);
        }
        if (bus.size() > 1) d.buses.push_back(bus);
    }
    d.computeBounds();
    return d;
}

bool makeDerivedSnapshot(const pv::ResourceSnapshot& base, const FzSkin& skin, pv::ResourceSnapshot& out,
                         std::string* err) {
    if (!base || !base->projection()["part"].isObject()) {
        if (err) *err = "base definition is missing";
        return false;
    }
    Json descriptor = base->projection();
    // A look never carries the base's legacy alias; builtin descriptors usually have one.
    descriptor.erase("compatibility");
    const std::string baseType = descriptor["part"]["type"].str();
    if (baseType.empty() || baseType != skin.forType) {
        if (err) *err = "look was made for another part type";
        return false;
    }
    char idbuf[32];
    const auto& baseRef = base->ref();
    const std::string baseKey = std::to_string((int)baseRef.kind) + "|" + baseRef.id + "|" + baseRef.contentHash + "|" +
                                baseRef.variant;
    std::snprintf(idbuf, sizeof idbuf, "fz_%016llx", (unsigned long long)fnv(skin.id + "|" + baseKey));
    Json meta = descriptor["meta"];
    meta.set("id", idbuf);
    meta.set("name", skin.title.empty() ? baseType + " look" : skin.title);
    meta.set("source", skin.source);
    if (!skin.author.empty()) meta.set("author", skin.author);
    meta.set("notes", "Borrowed breadboard look. Artwork license: " + skin.license);
    descriptor.set("meta", meta);
    Json variant = descriptor["variant"];
    variant.set("kind", "derived");
    variant.set("base", pv::definitionRefJson(base->ref()));
    Json skinJson = Json::object();
    skinJson.set("id", skin.id);
    skinJson.set("title", skin.title);
    if (!skin.author.empty()) skinJson.set("author", skin.author);
    if (!skin.source.empty()) skinJson.set("source", skin.source);
    skinJson.set("license", skin.license);
    variant.set("skin", skinJson);
    descriptor.set("variant", variant);
    Json part = descriptor["part"];
    Json graphics = part["graphics"];
    graphics.set("breadboard", primsToJson(skin.gfx));
    part.set("graphics", graphics);
    Json pins = Json::array();
    for (const auto& pin : part["pins"].items()) {
        Json row = pin;
        auto found = skin.pins.find(row["id"].str());
        if (found != skin.pins.end()) row.set("breadboard", vec(found->second));
        pins.push(row);
    }
    part.set("pins", pins);
    descriptor.set("part", part);
    pv::ResourceIssues issues;
    auto result = pv::validateResource(descriptor, issues, documentResourceOptions());
    if (!result.root) {
        if (err) *err = firstIssue(issues);
        return false;
    }
    out = std::move(result.root);
    return true;
}

bool makeNewPartSnapshot(const FzPart& fz, pv::ResourceSnapshot& out, std::string* err) {
    const PartDef def = fritzingPartDef(fz);
    Json descriptor = Json::object();
    descriptor.set("format", pv::kComponentFormat);
    descriptor.set("version", pv::kComponentVersion);
    Json meta = Json::object();
    meta.set("id", def.type);
    meta.set("name", def.title);
    meta.set("source", fz.file);
    if (!fz.author.empty()) meta.set("author", fz.author);
    meta.set("notes", "Imported from " + fz.file + " - breadboard drawing and connections only.");
    descriptor.set("meta", meta);
    descriptor.set("part", partDefToJson(def));
    pv::ResourceIssues issues;
    auto result = pv::validateResource(descriptor, issues, documentResourceOptions());
    if (!result.root) {
        if (err) *err = firstIssue(issues);
        return false;
    }
    out = std::move(result.root);
    return true;
}

PartInst* addFritzingPart(Document& doc, const FzPart& fz, Vec2 pos, std::string* err) {
    pv::ResourceSnapshot snapshot;
    if (!makeNewPartSnapshot(fz, snapshot, err)) return nullptr;
    return &doc.addBoundPart(snapshot, pos);
}

bool applyFritzingLook(Document& doc, const FzPart& fz, const std::set<int>& targets, std::string* report) {
    if (targets.empty()) {
        if (report) *report = "Select a part first.";
        return false;
    }
    std::vector<std::string> failures;
    std::string detail;
    int applied = 0;
    for (int id : targets) {
        PartInst* p = doc.part(id);
        if (!p || !p->def) {
            failures.push_back("part " + std::to_string(id) + " is gone");
            continue;
        }
        pv::ResourceSnapshot base = p->definition;
        if (!base) {
            std::string freezeError;
            if (!doc.freezePartResource(*p, base, &freezeError)) {
                failures.push_back(p->label + ": " + freezeError);
                continue;
            }
        }
        if (base->derived()) {
            failures.push_back(p->label + " already has a borrowed look");
            continue;
        }
        FzSkin skin;
        std::string skinReport;
        if (!makeFritzingSkin(fz, *p->def, skin, &skinReport)) {
            failures.push_back(p->label + ": " + skinReport);
            continue;
        }
        pv::ResourceSnapshot derived;
        std::string deriveError;
        if (!makeDerivedSnapshot(base, skin, derived, &deriveError)) {
            failures.push_back(p->label + ": " + deriveError);
            continue;
        }
        if (!p->bindSnapshot(derived, &deriveError)) {
            failures.push_back(p->label + ": " + deriveError);
            continue;
        }
        doc.storeResource(base);
        doc.storeResource(derived);
        applied++;
        detail = skinReport;
    }
    doc.touch();
    if (report) {
        std::string out = applied ? std::to_string(applied) + " part(s) now wear " + fz.title + ". " + detail : std::string();
        for (auto& f : failures) out += (out.empty() ? "" : " ") + f + ".";
        *report = out;
    }
    return applied > 0 && failures.empty();
}

bool removeFritzingLook(Document& doc, const std::set<int>& targets, std::string* report) {
    std::vector<std::string> failures;
    int removed = 0;
    for (int id : targets) {
        PartInst* p = doc.part(id);
        if (!p || !p->definition || !p->definition->derived()) {
            failures.push_back("part " + std::to_string(id) + " has no borrowed look");
            continue;
        }
        pv::DefinitionRef baseRef;
        if (!pv::readDefinitionRef(p->definition->projection()["variant"]["base"], baseRef)) {
            failures.push_back("part " + std::to_string(id) + " has a broken look");
            continue;
        }
        const pv::ResourceSnapshot* base = doc.storedResource(baseRef);
        if (!base) {
            failures.push_back("the original definition of " + p->label + " is missing");
            continue;
        }
        std::string bindError;
        if (!p->bindSnapshot(*base, &bindError)) {
            failures.push_back(p->label + ": " + bindError);
            continue;
        }
        removed++;
    }
    doc.touch();
    if (report) {
        std::string out = removed ? std::to_string(removed) + " part(s) use their own look again." : std::string();
        for (auto& f : failures) out += (out.empty() ? "" : " ") + f + ".";
        *report = out;
    }
    return removed > 0 && failures.empty();
}
