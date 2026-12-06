#include "partmodels.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <locale>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string_view>

#include <SDL3/SDL.h>

#include "doc.h"
#include "packages.h"
#include "partlib_internal.h"
#include "resources/electrical_model.h"

namespace {

std::mutex g_mutex;
std::map<std::string, PartModel> g_models;
bool g_loaded = false;

std::string prefDir() {
    char* p = SDL_GetPrefPath("designElectronics", "designElectronics");
    std::string s = p ? p : "";
    if (p) SDL_free(p);
    return s;
}

std::string joinTags(const std::vector<std::string>& tags) {
    std::string out;
    for (auto& t : tags) {
        if (t.empty()) continue;
        if (!out.empty()) out += ' ';
        out += t;
    }
    return out;
}

}  // namespace

std::string partModelSlug(const std::string& s) {
    std::string out;
    bool gap = false;
    for (unsigned char c : s) {
        if (std::isalnum(c)) {
            out += (char)std::tolower(c);
            gap = false;
        } else if (!out.empty() && !gap) {
            out += '_';
            gap = true;
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out;
}

std::string partModelDir() {
    static const std::string dir = [] {
        if (const char* env = std::getenv("DE_PARTS_DIR")) return std::string(env);  // explicit legacy input
#ifdef PV_NATIVE_STORAGE
        // An explicit data root may not fall back to the real legacy library.
        // Keep this policy for reloads and for the standalone CLI as well.
#ifdef _WIN32
        if (_wgetenv(L"PV_DATA_DIR")) return std::string();
#else
        if (std::getenv("PV_DATA_DIR")) return std::string();
#endif
#endif
        std::string p = prefDir();
        if (p.empty()) return std::string();
        while (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.pop_back();
        return p + "/parts";
    }();
    return dir;
}

std::string partModelPathFor(const std::string& type) {
    std::string dir = partModelDir();
#ifdef PV_NATIVE_STORAGE
    if (dir.empty()) return {}; // no implicit write to the process working directory
#endif
    std::string name = partModelSlug(type);
    if (name.empty()) name = "part";
    return dir.empty() ? name + ".dezpart" : dir + "/" + name + ".dezpart";
}

Json partModelToJson(const PartModel& m) {
    Json j = Json::object();
    j.set("format", "designElectronics-part");
    // Version 3 marks MESH artwork: older builds reject the file instead of
    // silently dropping the fills they cannot draw.
    j.set("version", partDefHasMesh(m.def) ? 3 : 2);
    Json meta = Json::object();
    meta.set("id", m.meta.id.empty() ? m.def.type : m.meta.id);
    meta.set("name", m.meta.name.empty() ? m.def.title : m.meta.name);
    meta.set("category", m.meta.category.empty() ? m.def.category : m.meta.category);
    if (!m.meta.datasheet.empty()) meta.set("datasheet", m.meta.datasheet);
    if (!m.meta.author.empty()) meta.set("author", m.meta.author);
    if (!m.meta.created.empty()) meta.set("created", m.meta.created);
    meta.set("source", m.meta.source.empty() ? (m.block.empty() ? "json" : "block") : m.meta.source);
    if (!m.meta.notes.empty()) meta.set("notes", m.meta.notes);
    if (!m.meta.tags.empty()) {
        Json tags = Json::array();
        for (auto& t : m.meta.tags) tags.push(t);
        meta.set("tags", tags);
    }
    if (m.meta.replaces) meta.set("replaces", true);
    j.set("meta", meta);
    j.set("part", partDefToJson(m.def));
    if (!m.block.empty()) j.set("block", m.block);
    return j;
}

bool partModelFromJson(const Json& j, PartModel& out, std::string* err) {
    out = PartModel();
    if (!j.isObject()) {
        if (err) *err = "a part model is a JSON object";
        return false;
    }
    const Json& mj = j["meta"];
    if (mj.isObject()) {
        out.meta.id = mj["id"].str();
        out.meta.name = mj["name"].str();
        out.meta.category = mj["category"].str();
        out.meta.datasheet = mj["datasheet"].str();
        out.meta.author = mj["author"].str();
        out.meta.created = mj["created"].str();
        out.meta.source = mj["source"].str();
        out.meta.notes = mj["notes"].str();
        out.meta.replaces = mj["replaces"].boolean();
        if (mj["tags"].isArray()) {
            for (auto& t : mj["tags"].items())
                if (t.isString() && !t.str().empty()) out.meta.tags.push_back(t.str());
        } else {
            std::string raw = mj["tags"].str();
            std::string cur;
            for (char c : raw) {
                if (c == ',' || c == ' ' || c == '\t') {
                    if (!cur.empty()) out.meta.tags.push_back(cur);
                    cur.clear();
                } else {
                    cur += c;
                }
            }
            if (!cur.empty()) out.meta.tags.push_back(cur);
        }
    }
    out.block = j["block"].str();

    const Json& pj = j.has("part") ? j["part"] : j;
    if (!pj["type"].str().empty()) {
        if (!partDefFromJson(pj, out.def, err)) return false;
    } else if (!out.block.empty()) {
        if (!plib::buildPartFromBlock(out.block, out.def, err)) return false;
    } else {
        if (err) *err = "the file has no part definition (\"part\") and no datasheet block (\"block\")";
        return false;
    }

    // Fill in whichever half was left out; the definition wins for the fields
    // the app actually renders.
    if (out.def.type.empty()) out.def.type = partModelSlug(out.meta.id.empty() ? out.meta.name : out.meta.id);
    out.meta.id = out.def.type;  // the definition is what the app registers under
    if (out.def.title.empty()) out.def.title = out.meta.name.empty() ? out.meta.id : out.meta.name;
    if (out.meta.name.empty()) out.meta.name = out.def.title;
    if (!out.meta.category.empty()) out.def.category = out.meta.category;
    else if (!out.def.category.empty()) out.meta.category = out.def.category;
    else out.meta.category = out.def.category = "Custom";
    if (!out.meta.datasheet.empty()) out.def.datasheet = out.meta.datasheet;
    else out.meta.datasheet = out.def.datasheet;
    if (out.def.tags.empty() && !out.meta.tags.empty()) out.def.tags = joinTags(out.meta.tags);
    if (out.meta.source.empty()) out.meta.source = out.block.empty() ? "json" : "block";
    if (out.def.silkscreen.empty()) out.def.silkscreen = out.def.title;
    return true;
}

bool readPartModelFile(const std::string& path, PartModel& out, std::string* err) {
    bool ok = false;
    std::string text = readTextFile(path, &ok);
    if (!ok) {
        if (err) *err = "could not read " + path + ": " + SDL_GetError();
        return false;
    }
    std::string perr;
    Json j = Json::parse(text, &perr);
    if (!perr.empty()) {
        if (err) *err = "not valid JSON: " + perr;
        return false;
    }
    if (!partModelFromJson(j, out, err)) return false;
    out.path = path;
    return true;
}

bool writePartModelFile(const std::string& path, const PartModel& m, std::string* err) {
    std::error_code ec;
    std::filesystem::path p(path);
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);
    std::string text = partModelToJson(m).dump(1);
    if (!writeTextFile(path, text)) {
        if (err) *err = "could not write " + path + ": " + SDL_GetError();
        return false;
    }
    return true;
}

bool checkPartModel(const PartModel& m, std::vector<std::string>& errs, std::vector<std::string>& warnings) {
    const PartDef& d = m.def;
    std::string slug = partModelSlug(d.type);
    if (d.type.empty()) errs.push_back("the model needs a type id");
    else if (slug != d.type || slug.empty())
        errs.push_back("type \"" + d.type + "\" is not a valid id: use lower case letters, digits and _ (e.g. " +
                       (slug.empty() ? std::string("mypart") : slug) + ")");
    if (d.title.empty()) errs.push_back("the model needs a title");
    if (d.pins.empty()) errs.push_back("the model has no pins");
    if (!d.views) errs.push_back("the model is not shown in any view (breadboard, schematic or pcb)");

    bool uniqueIds = !d.pins.empty();
    std::set<std::string> ids;
    for (auto& p : d.pins) {
        if (p.id.empty()) {
            errs.push_back("a pin has no id");
            uniqueIds = false;
            continue;
        }
        if (!ids.insert(p.id).second) {
            errs.push_back("duplicate pin id \"" + p.id + "\"");
            uniqueIds = false;
        }
        if (p.pad <= 0) errs.push_back("pin " + p.id + ": pad size must be positive");
        if (p.drill < 0) errs.push_back("pin " + p.id + ": drill can't be negative");
        for (int v = 0; v < NUM_VIEWS; v++)
            if (!std::isfinite(p.pos[v].x) || !std::isfinite(p.pos[v].y))
                errs.push_back("pin " + p.id + ": position in " + viewName(v) + " is not a number");
    }
    for (size_t b = 0; b < d.buses.size(); b++) {
        if (d.buses[b].size() < 2) errs.push_back("bus " + std::to_string(b + 1) + " needs at least two pins");
        for (int i : d.buses[b])
            if (i < 0 || i >= (int)d.pins.size()) {
                errs.push_back("bus " + std::to_string(b + 1) + " points at a pin that doesn't exist");
                break;
            }
    }
    for (int v = 0; v < NUM_VIEWS; v++) {
        bool bad = false;
        for (auto& g : d.gfx[v]) {
            if (!std::isfinite(g.a.x) || !std::isfinite(g.a.y) || !std::isfinite(g.b.x) || !std::isfinite(g.b.y) || !std::isfinite(g.r)) {
                errs.push_back(std::string("a drawing element in ") + viewName(v) + " has a bad coordinate");
                bad = true;
                break;
            }
            for (auto& q : g.pts)
                if (!std::isfinite(q.x) || !std::isfinite(q.y)) {
                    errs.push_back(std::string("a polygon in ") + viewName(v) + " has a bad point");
                    bad = true;
                    break;
                }
            if (bad) break;
        }
    }
    if (uniqueIds) {
        std::string bad = plib::padProblem(d);
        if (!bad.empty()) errs.push_back(bad);
    }
    if (d.sim.empty()) warnings.push_back("no simulator model: the part can be wired, routed and exported, but not simulated");
    // T09: the electrical description is validated against the controlled model
    // table (pin roles, parameter units/ranges, item grammar, internal buses).
    // A model the table does not know, or an unrepresentable value, is refused
    // instead of being silently treated as unconnected.
    {
        pv::ValidationReport report;
        pv::validateElectricalDefinition(m.def, report, "/part", true);
        for (const auto& issue : report.issues) {
            const std::string text = issue.code + ": " + issue.message;
            if (issue.severity == pv::Severity::Error) errs.push_back(text);
            else warnings.push_back(text);
        }
    }
    if (d.inView(BB) && d.gfx[BB].empty()) warnings.push_back("no breadboard drawing: it will look like a plain box on the breadboard");
    if (d.inView(SCH) && d.gfx[SCH].empty()) warnings.push_back("no schematic symbol: pins will be drawn in a bare rectangle");
    return errs.empty();
}

bool installPartModel(const PartModel& m, bool overwrite, std::string* err, std::vector<std::string>* warnings) {
    std::vector<std::string> errs, warns;
    if (!checkPartModel(m, errs, warns)) {
        if (err) *err = errs.front();
        return false;
    }
    const std::string& type = m.def.type;
    if (isCustomType(type) && !overwrite) {
        if (err) *err = "a model with type \"" + type + "\" is already installed (pass overwrite = true to replace it)";
        return false;
    }
    if (!isCustomType(type) && isKnownType(type) && !m.meta.replaces) {
        if (err) *err = "\"" + type + "\" is a built-in part; set \"replaces\": true in the model to override it";
        return false;
    }
    PartModel stored = m;
    stored.path = partModelPathFor(type);
    if (stored.path.empty()) {
        if (err) *err = "legacy part installation requires an explicit parts directory in this session";
        return false;
    }
    if (stored.meta.id.empty()) stored.meta.id = type;
    if (stored.meta.name.empty()) stored.meta.name = m.def.title;
    if (!writePartModelFile(stored.path, stored, err)) return false;
    registerCustomPart(stored.def);
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        g_models[type] = stored;
    }
    if (warnings) *warnings = warns;
    return true;
}

bool removePartModel(const std::string& type, std::string* err) {
    std::string path;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        auto it = g_models.find(type);
        if (it == g_models.end()) {
            if (err) *err = "no user model \"" + type + "\" (built-in parts can't be deleted)";
            return false;
        }
        path = it->second.path;
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
    if (ec) {
        if (err) *err = "could not delete " + path + ": " + ec.message();
        return false;
    }
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        g_models.erase(type);
    }
    unregisterCustomPart(type);
    return true;
}

int loadUserPartModels(std::vector<std::string>* problems) {
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        if (g_loaded) return (int)g_models.size();
        g_loaded = true;
    }
    if (std::getenv("DE_NO_USER_PARTS")) return 0;
    std::string dir = partModelDir();
    if (dir.empty()) return 0;
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) return 0;
    std::vector<std::filesystem::path> files;
    for (auto& e : std::filesystem::directory_iterator(dir, ec)) {
        if (e.is_regular_file(ec) && e.path().extension() == ".dezpart") files.push_back(e.path());
    }
    std::sort(files.begin(), files.end());
    int n = 0;
    for (auto& f : files) {
        PartModel m;
        std::string err;
        std::string name = f.filename().string();
        if (!readPartModelFile(f.string(), m, &err)) {
            if (problems) problems->push_back(name + ": " + err);
            continue;
        }
        std::vector<std::string> errs, warns;
        if (!checkPartModel(m, errs, warns)) {
            if (problems) problems->push_back(name + ": " + errs.front());
            continue;
        }
        m.path = f.string();
        registerCustomPart(m.def);
        {
            std::lock_guard<std::mutex> lk(g_mutex);
            g_models[m.def.type] = m;
        }
        n++;
    }
    return n;
}

void reloadUserPartModels() {
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        g_loaded = false;
        g_models.clear();
    }
    loadUserPartModels();
}

std::vector<PartModelMeta> userPartModelMetas() {
    std::vector<PartModelMeta> out;
    std::lock_guard<std::mutex> lk(g_mutex);
    for (auto& kv : g_models) out.push_back(kv.second.meta);
    std::sort(out.begin(), out.end(), [](const PartModelMeta& a, const PartModelMeta& b) {
        return std::tie(a.name, a.id) < std::tie(b.name, b.id);
    });
    return out;
}

bool userPartModel(const std::string& type, PartModel& out) {
    std::lock_guard<std::mutex> lk(g_mutex);
    auto it = g_models.find(type);
    if (it == g_models.end()) return false;
    out = it->second;
    return true;
}

namespace pv {
namespace {
// The legacy package builder sizes loops and allocates pads from the package
// spec, not from the supplied number of pin names. Bound the block and its
// expansion inputs before any call into that builder.
constexpr unsigned kMaxLegacyBlockPins = 4096;
constexpr size_t kMaxLegacyPinTokenBytes = 256;
constexpr size_t kMaxLegacyBlockBytes = 128 * 1024;
constexpr double kMaxLegacyDimensionMm = 1000;

std::string_view trimBlock(std::string_view s) {
    const auto start = s.find_first_not_of(" \t\r");
    return start == s.npos ? std::string_view{} : s.substr(start,s.find_last_not_of(" \t\r")-start+1);
}

bool blockDigit(char c) { return c >= '0' && c <= '9'; }
unsigned boundedCount(std::string_view text, unsigned max) {
    unsigned value = 0;
    for (char c : text) {
        if (!blockDigit(c)) return 0;
        value = value*10 + static_cast<unsigned>(c-'0');
        if (value > max) return 0;
    }
    return value;
}

bool legacyDimension(std::string_view text) {
    if (text.empty() || text.find_first_not_of("0123456789.eE+-") != text.npos) return false;
    std::istringstream in{std::string(text)};
    in.imbue(std::locale::classic());
    double n = 0;
    return (in >> n) && in.eof() && n >= 0.001 && n <= kMaxLegacyDimensionMm;
}

bool legacyDimensionPair(std::string_view text, bool requirePair) {
    const auto x = text.find_first_of("xX");
    if (x == text.npos) return !requirePair && legacyDimension(text);
    return legacyDimension(text.substr(0,x)) && legacyDimension(text.substr(x+1));
}

bool boundedLegacyPackage(std::string_view spec) {
    const auto headEnd = spec.find_first_of(" \t");
    std::string head(spec.substr(0,headEnd));
    for (char& c : head) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    const auto& families = plib::packageFamilies();
    const bool exact = head == "CHIP" || std::find(families.begin(),families.end(),head) != families.end();
    if (head == "HDR") return false; // a bare HDR has no rows in the legacy parser
    if (!exact) {
        const auto dash = head.rfind('-');
        if (dash == head.npos) return false;
        const auto family = head.substr(0,dash);
        if (family != "CHIP" && std::find(families.begin(),families.end(),family) == families.end()) return false;
        auto count = std::string_view(head).substr(dash+1);
        if (family == "HDR") {
            const auto x = count.find('X');
            if (x == count.npos) return false;
            const auto rows = boundedCount(count.substr(0,x),2);
            // Bound each positive operand before the old signed multiplication.
            if (!rows || !boundedCount(count.substr(x+1),kMaxLegacyBlockPins/rows)) return false;
        } else {
            if (!count.empty() && count.back() == 'W') count.remove_suffix(1);
            if (!boundedCount(count,kMaxLegacyBlockPins)) return false;
        }
    }
    auto options = headEnd == spec.npos ? std::string_view{} : trimBlock(spec.substr(headEnd));
    while (!options.empty()) {
        const auto end = options.find_first_of(" \t");
        auto token = options.substr(0,end);
        std::string upper(token);
        for (char& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (upper == "W" || upper == "EP" || upper == "STAGGERED" || upper == "TAB") {}
        else if (upper.compare(0,2,"EP") == 0) { if (!legacyDimensionPair(token.substr(2),false)) return false; }
        else if (upper.front() == 'P' || upper.front() == 'D') {
            // Match the old numeric branch, without its trailing-junk or
            // unbounded atof behavior.
            if (token.size() == 1 || !(blockDigit(token[1]) || (upper.front() == 'P' && token[1] == '.')) ||
                !legacyDimension(token.substr(1))) return false;
        } else if (!blockDigit(token.front()) || !legacyDimensionPair(token,true)) return false;
        options = end == options.npos ? std::string_view{} : trimBlock(options.substr(end));
    }
    // The legacy package parser also checks family-specific semantics. It is
    // now safe to run, but must not lay out or allocate pads at preflight.
    plib::Package pkg;
    return plib::parsePackage(std::string(spec),pkg) && pkg.n > 0 &&
           static_cast<unsigned>(pkg.n) <= kMaxLegacyBlockPins;
}

bool preflightLegacyBlock(std::string_view block, std::string& error) {
    auto fail = [&](const char* why) { error = why; return false; };
    if (block.size() > kMaxLegacyBlockBytes) return fail("legacy block exceeds the expansion byte limit");
    for (unsigned char c : block) if (c < 32 && c != '\n' && c != '\r' && c != '\t')
        return fail("legacy block contains a control character");
    enum class Continuation { Other, Pins, Schematic };
    Continuation field = Continuation::Other;
    size_t words = 0;
    while (!block.empty()) {
        const auto nl = block.find('\n');
        const auto raw = block.substr(0,nl);
        block = nl == block.npos ? std::string_view{} : block.substr(nl+1);
        auto line = trimBlock(raw);
        if (line.empty() || line.front() == '#') continue;
        if (raw.front() != ' ' && raw.front() != '\t') {
            field = Continuation::Other;
            if (line.front() == '[' || raw.substr(0,6) == "@file ") continue;
            const auto eq = line.find('=');
            if (eq == line.npos) continue; // reported by the classic block parser
            const auto key = trimBlock(line.substr(0,eq));
            line = trimBlock(line.substr(eq+1));
            if (key == "package") {
                while (!line.empty()) {
                    const auto comma = line.find(',');
                    const auto spec = trimBlock(line.substr(0,comma));
                    if (!spec.empty() && !boundedLegacyPackage(spec)) return fail("legacy package count, dimensions or syntax are unsafe");
                    line = comma == line.npos ? std::string_view{} : line.substr(comma+1);
                }
                continue;
            }
            if (key == "pins" || key.substr(0,5) == "pins.") field = Continuation::Pins;
            if (key == "sch") field = Continuation::Schematic;
        }
        if (field == Continuation::Other) continue;
        // Schematic tokens are pin names first, with a checked number fallback
        // in the classic builder. Here only bound their count and length.
        const auto delimiters = field == Continuation::Pins ? " \t" : " \t:;";
        while (!line.empty()) {
            const auto end = line.find_first_of(delimiters);
            auto word = line.substr(0,end);
            line = end == line.npos ? std::string_view{} : line.substr(end+1);
            if (word.empty()) continue;
            if (++words > kMaxLegacyBlockPins || word.size() > kMaxLegacyPinTokenBytes)
                return fail("legacy block exceeds the pin and schematic token limit");
            if (field == Continuation::Pins) {
                const auto colon = word.find(':');
                if (colon == word.npos) continue;
                auto pad = word.substr(0,colon);
                size_t row = 0;
                while (row < pad.size() && std::isalpha(static_cast<unsigned char>(pad[row]))) ++row;
                if (row == 0 || row > 2 || row == pad.size()) continue;
                const auto col = trimBlock(pad.substr(row));
                if (!col.empty() && (blockDigit(col.front()) || col.front() == '+' || col.front() == '-') &&
                    !boundedCount(col,kMaxLegacyBlockPins)) return fail("legacy BGA column exceeds the expansion limit");
            }
        }
    }
    return true;
}
} // namespace

ResourceValidationOptions classicPartResourceOptions() {
    ResourceValidationOptions options;
    options.allowLegacyComponent = true;
    options.knownBuiltinLegacyType = [](std::string_view type) { return isBuiltinPartType(std::string(type)); };
    options.resolveLegacyBlock = [](const Json& wrapper, Json& part, std::string& error) {
        // Only the recognized v1/v2 block-only path gets here. In particular no
        // markerless data may be guessed as a block, and stray top-level `type`
        // cannot redirect the classic parser away from the entrusted block.
        const auto& text = wrapper["block"].str();
        if (!preflightLegacyBlock(text,error)) return false;
        Json block = wrapper;
        block.erase("type");
        // The classic line walker advances past each newline unconditionally.
        if (!text.empty() && text.back() != '\n') block.set("block",text + '\n');
        PartModel resolved;
        if (!partModelFromJson(block,resolved,&error)) return false;
        part = partDefToJson(resolved.def);
        return true;
    };
    return options;
}

bool partModelFromSnapshot(const ResourceSnapshot& snapshot, PartModel& out, std::string* error) {
    if (!snapshot || snapshot->ref().kind != ResourceKind::Component) {
        if (error) *error = "COMPONENT_SNAPSHOT_REQUIRED";
        return false;
    }
    PartModel candidate;
    const auto& descriptor = snapshot->projection();
    if (!partDefFromJson(descriptor["part"],candidate.def,error)) return false;
    const auto& meta = descriptor["meta"];
    candidate.meta.id = snapshot->ref().id;
    candidate.meta.name = meta["name"].str(candidate.def.title);
    candidate.meta.category = meta["category"].str(candidate.def.category);
    candidate.meta.datasheet = meta["datasheet"].str(candidate.def.datasheet);
    candidate.meta.author = meta["author"].str();
    candidate.meta.created = meta["created"].str();
    candidate.meta.source = meta["source"].str();
    candidate.meta.notes = meta["notes"].str();
    for (const auto& tag : meta["tags"].items()) if (tag.isString()) candidate.meta.tags.push_back(tag.str());
    // Reading a snapshot does not authorize an override or register it by type.
    candidate.block = descriptor["block"].str();
    out = std::move(candidate);
    return true;
}

bool legacyPartDescriptor(const ResourceSnapshot& snapshot, Json& out, std::string* error) {
    auto fail = [&](const std::string& code) { if (error) *error = code; return false; };
    if (!snapshot || snapshot->ref().kind != ResourceKind::Component) return fail("COMPONENT_SNAPSHOT_REQUIRED");
    const auto& doc = snapshot->projection();
    const std::string legacyType = doc["compatibility"]["legacy_type"].str();
    // A legacy descriptor without a recognized legacy identity cannot claim one.
    if (legacyType.empty()) return fail(pv::kLegacyBehaviorUnrepresentable);
    PartModel frozen;
    if (!partModelFromSnapshot(snapshot,frozen,error)) return fail(pv::kLegacyBehaviorUnrepresentable);
    // T09 behavior-aware adapter. The `electrical` block is authoritative: it is
    // decoded into the frozen definition (model + resolved pin mapping + frozen
    // defaults) and must be representable by the legacy sim/simParams string form.
    // A disagreement, an unknown model, or a changed pin mapping is refused
    // (LEGACY_BEHAVIOR_UNREPRESENTABLE) instead of silently degrading, and no
    // misleading v2 descriptor is produced.
    PartDef expected = frozen.def;
    if (doc.has(pv::kElectricalDescriptorKey)) {
        pv::ValidationReport report;
        if (!pv::applyElectricalDescriptor(doc[pv::kElectricalDescriptorKey], expected, report, "/electrical") ||
            !report.ok())
            return fail(pv::kLegacyBehaviorUnrepresentable);
        const pv::ElectricalModelSpec* spec = pv::electricalModelSpec(expected.sim);
        if (!spec || spec->legacyAlias) return fail(pv::kLegacyBehaviorUnrepresentable);
        const auto selfCheck = pv::classifyLegacyTypeChange(legacyType, expected, {}, frozen.def, {});
        if (!selfCheck.representable) {
            if (error) *error = selfCheck.code + ": " + selfCheck.detail;
            return false;
        }
    }
    // The v2 descriptor carries a resolved part, so old readers need neither
    // the mutable global registry nor the original datasheet block to load it.
    Json candidate = Json::object();
    candidate.set("format","designElectronics-part");
    candidate.set("version",2);
    candidate.set("part",partDefToJson(expected));
    PartModel replay;
    std::string before, after;
    if (!partModelFromJson(candidate,replay,error) ||
        !partDefToJson(expected).canonicalize(before) || !partDefToJson(replay.def).canonicalize(after) || before != after)
        return fail(pv::kLegacyBehaviorUnrepresentable);
    // The legacy representation must carry the same electrical behaviour, not
    // merely the same JSON shape.
    const auto decision = pv::classifyLegacyTypeChange(legacyType, expected, {}, replay.def, {});
    if (!decision.representable) {
        if (error) *error = decision.code + ": " + decision.detail;
        return false;
    }
    out = std::move(candidate);
    return true;
}
} // namespace pv
