#include "resource_validation.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <set>

namespace pv {
namespace {
constexpr uint32_t ror(uint32_t v, unsigned n) { return (v >> n) | (v << (32-n)); }
void shaBlock(std::array<uint32_t, 8>& h, const unsigned char* data) {
    static constexpr uint32_t k[] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    uint32_t w[64]{};
    for (unsigned i = 0; i < 64; ++i) w[i/4] = (w[i/4] << 8) | data[i];
    for (unsigned i = 16; i < 64; ++i) {
        const auto x = w[i-15], y = w[i-2];
        w[i] = w[i-16] + (ror(x,7) ^ ror(x,18) ^ (x>>3)) + w[i-7] + (ror(y,17) ^ ror(y,19) ^ (y>>10));
    }
    auto [a,b,c,d,e,f,g,z] = h;
    for (unsigned i = 0; i < 64; ++i) {
        const auto t1 = z + (ror(e,6) ^ ror(e,11) ^ ror(e,25)) + ((e&f) ^ (~e&g)) + k[i] + w[i];
        const auto t2 = (ror(a,2) ^ ror(a,13) ^ ror(a,22)) + ((a&b) ^ (a&c) ^ (b&c));
        z=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    const uint32_t state[] = {a,b,c,d,e,f,g,z};
    for (unsigned i = 0; i < 8; ++i) h[i] += state[i];
}

constexpr const char* views[] = {"breadboard", "schematic", "pcb"};
constexpr double coordLimit = 10000000;
constexpr double floatTolerance = 0.01;
const char* kindName(ResourceKind kind) {
    switch (kind) {
        case ResourceKind::Template: return "template";
        case ResourceKind::Component: return "component";
        case ResourceKind::CatalogBundle: return "catalog_bundle";
        case ResourceKind::AssemblyBundle: return "assembly_bundle";
        default: return "";
    }
}
ResourceKind readKind(const std::string& kind) {
    for (const auto k : {ResourceKind::Template, ResourceKind::Component, ResourceKind::CatalogBundle, ResourceKind::AssemblyBundle})
        if (kind == kindName(k)) return k;
    return ResourceKind::Invalid;
}
bool lowerHex(char c) { return (c >= 'a' && c <= 'f') || (c >= '0' && c <= '9'); }
bool digest(std::string_view s) { return s.size() == 64 && std::all_of(s.begin(), s.end(), lowerHex); }
bool cleanString(const Json& j) { return j.isString() && j.str().find('\0') == std::string::npos; }
bool nonempty(const Json& j) { return cleanString(j) && !j.str().empty(); }
bool inRange(const Json& j, double lo, double hi) { return j.isNumber() && j.num() >= lo && j.num() <= hi; }
bool integer(const Json& j, double lo, double hi) { return j.exactSafeInteger() && inRange(j, lo, hi); }

struct Check {
    ResourceIssues& issues;
    void require(bool ok, const std::string& p, const char* code) const { if (!ok) issues.add(code, p); }
    void optional(const Json& j, const char* key, Json::Type type, const std::string& p) const {
        if (j.has(key)) require(j[key].type() == type && (type != Json::String || cleanString(j[key])), pointerChild(p,key), "FIELD_TYPE");
    }
    bool point(const Json& j, const std::string& p, bool narrow = false) const {
        const bool ok = j.isArray() && j.size() == 2 && inRange(j[size_t{0}], -coordLimit, coordLimit) && inRange(j[size_t{1}], -coordLimit, coordLimit);
        require(ok, p, "COORDINATE");
        if (ok && narrow) {
            for (size_t i = 0; i < 2; ++i) {
                const auto n = j[i].num();
                if (std::abs(static_cast<float>(n) - n) > floatTolerance) {
                    require(false, pointerChild(p,i), "COORDINATE_PRECISION");
                    return false;
                }
            }
        }
        return ok;
    }
    void boundedNumber(const Json& j, const char* key, const std::string& p, double lo, double hi, bool required = false) const {
        if (required || j.has(key)) require(inRange(j[key], lo, hi), pointerChild(p,key), "FIELD_RANGE");
    }
    void strings(const Json& j, const std::string& p) const {
        if (!j.isArray()) { require(false,p,"FIELD_TYPE"); return; }
        for (size_t i = 0; i < j.size(); ++i) require(cleanString(j[i]),pointerChild(p,i),"FIELD_TYPE");
    }
    void props(const Json& j, const std::string& p) const {
        if (!j.isObject()) { require(false,p,"FIELD_TYPE"); return; }
        for (const auto& m : j.members()) require(!m.first.empty() && m.first.find('\0') == std::string::npos && cleanString(m.second),pointerChild(p,m.first),"INVALID_PROPERTY");
    }
};

bool barePart(const Json& j) {
    return nonempty(j["type"]) && j["pins"].isArray() && (j["views"].isArray() || j["graphics"].isObject());
}
bool reservedId(std::string_view id) { return id.substr(0,7) == "legacy-"; }
std::string legacyId(std::string_view type, const ResourceValidationOptions& options) {
    if (logicalId(type) && !reservedId(type)) return std::string(type);
    // Trusted aliases are fixed here, never provided by imported metadata.
    if (type == "74hc00") return "legacy-74hc00";
    if (options.knownBuiltinLegacyType && !type.empty() && type.front() >= '0' && type.front() <= '9') {
        auto candidate = "legacy-" + std::string(type);
        if (logicalId(candidate) && options.knownBuiltinLegacyType(type)) return candidate;
    }
    return "legacy-" + sha256(type);
}

void graphics(const Json& arr, const std::string& p, const Check& c) {
    if (!arr.isArray()) { c.require(false,p,"FIELD_TYPE"); return; }
    for (size_t i = 0; i < arr.size(); ++i) {
        const auto q = pointerChild(p,i);
        const auto& g = arr[i];
        const auto& kind = g["k"].str();
        if (kind == "line" || kind == "rect") {
            c.point(g["a"],pointerChild(q,"a")); c.point(g["b"],pointerChild(q,"b"));
            if (kind == "rect") c.boundedNumber(g,"r",q,0,coordLimit);
        } else if (kind == "circle" || kind == "arc") {
            c.point(g["c"],pointerChild(q,"c")); c.boundedNumber(g,"r",q,0,coordLimit,true);
            if (kind == "arc") for (auto k : {"a0","a1"}) c.boundedNumber(g,k,q,-coordLimit,coordLimit,true);
        } else if (kind == "text") {
            c.point(g["at"],pointerChild(q,"at")); c.require(cleanString(g["text"]),pointerChild(q,"text"),"FIELD_TYPE");
            c.boundedNumber(g,"size",q,0,coordLimit);
            if (g.has("align")) c.require(integer(g["align"],0,2),pointerChild(q,"align"),"INTEGER_RANGE");
        } else if (kind == "poly") {
            const auto& pts = g["pts"];
            c.require(pts.isArray() && pts.size() >= 2,pointerChild(q,"pts"),"PRIMITIVE_POINTS");
            for (size_t k = 0; k < pts.items().size(); ++k) c.point(pts[k],pointerChild(pointerChild(q,"pts"),k));
        } else if (kind == "mesh") {
            // Filled triangle soup (imported artwork): whole triangles only.
            const auto& pts = g["pts"];
            c.require(pts.isArray() && pts.size() >= 3 && pts.size() % 3 == 0,pointerChild(q,"pts"),"PRIMITIVE_POINTS");
            for (size_t k = 0; k < pts.items().size(); ++k) c.point(pts[k],pointerChild(pointerChild(q,"pts"),k));
        } else c.require(false,pointerChild(q,"k"),"PRIMITIVE_KIND");
        c.boundedNumber(g,"w",q,0,coordLimit);
        if (g.has("tag")) c.require(integer(g["tag"],std::numeric_limits<int>::min(),std::numeric_limits<int>::max()),pointerChild(q,"tag"),"INTEGER_RANGE");
        for (auto k : {"stroke","fill"}) if (g.has(k)) {
            const auto& s = g[k].str();
            c.require((s.size() == 7 || s.size() == 9) && s[0] == '#' &&
                      std::all_of(s.begin()+1,s.end(),[](char v) { return lowerHex(v) || (v >= 'A' && v <= 'F'); }),pointerChild(q,k),"INVALID_COLOR");
        }
    }
}
} // namespace

std::string sha256(std::string_view bytes) {
    std::array<uint32_t,8> h = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    const uint64_t bitCount = static_cast<uint64_t>(bytes.size()) * 8;
    while (bytes.size() >= 64) {
        shaBlock(h,reinterpret_cast<const unsigned char*>(bytes.data()));
        bytes.remove_prefix(64);
    }
    unsigned char tail[128]{};
    std::copy(bytes.begin(),bytes.end(),tail);
    tail[bytes.size()] = 0x80;
    const size_t length = bytes.size() < 56 ? 64 : 128;
    for (unsigned i = 0; i < 8; ++i) tail[length-1-i] = static_cast<unsigned char>(bitCount >> (i*8));
    shaBlock(h,tail);
    if (length == 128) shaBlock(h,tail+64);
    static constexpr char hex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (auto w : h) for (int shift = 28; shift >= 0; shift -= 4) out += hex[(w >> shift) & 15];
    return out;
}

bool logicalId(std::string_view id) {
    const auto letter = [](char c) { return c >= 'a' && c <= 'z'; };
    return !id.empty() && id.size() <= 96 && letter(id.front()) &&
           std::all_of(id.begin()+1,id.end(),[&](char c) { return letter(c) || (c >= '0' && c <= '9') || c == '_' || c == '-'; });
}

std::string pointerChild(std::string_view base, std::string_view token) {
    std::string out(base);
    out += '/';
    for (char c : token) {
        if (c == '~') out += "~0";
        else if (c == '/') out += "~1";
        else out += c;
    }
    return out;
}
std::string pointerChild(std::string_view base, size_t index) { return pointerChild(base,std::to_string(index)); }

Json definitionRefJson(const DefinitionRef& ref) {
    auto j = Json::object();
    j.set("kind",kindName(ref.kind)); j.set("id",ref.id); j.set("content_hash",ref.contentHash); j.set("variant",ref.variant);
    return j;
}

bool readDefinitionRef(const Json& j, DefinitionRef& out) {
    DefinitionRef candidate{readKind(j["kind"].str()),j["id"].str(),j["content_hash"].str(),j["variant"].str()};
    if (!j.isObject() || j.size() != 4 || candidate.kind == ResourceKind::Invalid || !logicalId(candidate.id) ||
        !logicalId(candidate.variant) || !digest(candidate.contentHash)) return false;
    out = std::move(candidate);
    return true;
}

void ResourceIssues::add(std::string code, std::string pointer, std::string message, Severity severity) {
    const size_t index = report_.totalIssues++;
    if (severity == Severity::Error) ++report_.errorCount;
    if (index < offset_) return;
    if (report_.issues.size() >= limit_) {
        if (!report_.nextCursor) report_.nextCursor = std::to_string(index);
        return;
    }
    ValidationIssue issue;
    issue.code = std::move(code); issue.jsonPointer = std::move(pointer); issue.message = std::move(message); issue.severity = severity;
    report_.issues.push_back(std::move(issue));
}

static void validateRawPartImpl(const Json& j, ResourceKind kind, bool legacy, ResourceIssues& issues,
                                const std::string& p, bool documentSubstrate) {
    const Check c{issues};
    if (!j.isObject()) { c.require(false,p,"PART_OBJECT"); return; }
    c.require(nonempty(j["type"]),pointerChild(p,"type"),"PART_TYPE");
    for (auto k : {"title","category","description","datasheet","silkscreen","labelPrefix","valueProp","netProp","sim","simParams"}) c.optional(j,k,Json::String,p);
    for (auto k : {"isBreadboard","isBoard"}) c.optional(j,k,Json::Bool,p);
    if (j["tags"].isArray()) c.strings(j["tags"],pointerChild(p,"tags"));
    else c.optional(j,"tags",Json::String,p);
    if (j.has("properties")) c.props(j["properties"],pointerChild(p,"properties"));
    if (j.has("propertyDefs")) {
        const auto& defs = j["propertyDefs"];
        const auto path = pointerChild(p,"propertyDefs");
        c.require(defs.isArray(),path,"FIELD_TYPE");
        std::set<std::string_view> keys;
        for (size_t i = 0; i < defs.items().size(); ++i) {
            const auto q = pointerChild(path,i);
            const auto& d = defs[i];
            c.require(nonempty(d["key"]) && keys.insert(d["key"].str()).second,pointerChild(q,"key"),"PROPERTY_KEY");
            c.optional(d,"label",Json::String,q);
            if (d.has("options")) c.strings(d["options"],pointerChild(q,"options"));
        }
    }
    std::set<std::string_view> declared;
    if (legacy && !j.has("views")) declared.insert(std::begin(views),std::end(views));
    else {
        const auto path = pointerChild(p,"views");
        const auto& val = j["views"];
        c.require(val.isArray() && val.size() != 0,path,"VIEWS_REQUIRED");
        for (size_t i = 0; i < val.items().size(); ++i) {
            const auto& v = val[i].str();
            c.require(std::find(std::begin(views),std::end(views),v) != std::end(views) && declared.insert(v).second,pointerChild(path,i),"INVALID_VIEW");
        }
    }
    const auto& pins = j["pins"];
    const auto pp = pointerChild(p,"pins");
    std::set<std::string_view> ids;
    c.require(pins.isArray() && (documentSubstrate ? pins.size() == 0 : pins.size() != 0),pp,"PINS_REQUIRED");
    if (kind == ResourceKind::Template && pins.size() > kMaxTemplatePins) { c.require(false,pp,"TEMPLATE_PIN_LIMIT"); return; }
    for (size_t i = 0; i < pins.items().size(); ++i) {
        const auto& pin = pins[i];
        const auto path = pointerChild(pp,i);
        c.require(nonempty(pin["id"]) && ids.insert(pin["id"].str()).second,pointerChild(path,"id"),"PIN_ID");
        c.optional(pin,"name",Json::String,path);
        for (auto v : views) if (declared.count(v) || pin.has(v)) {
            // T07 checks float viability of template pins after normalization.
            c.point(pin[v],pointerChild(path,v),kind != ResourceKind::Template && declared.count(v));
        }
        c.boundedNumber(pin,"pad",path,std::numeric_limits<float>::min(),coordLimit);
        for (auto k : {"padH","drill"}) c.boundedNumber(pin,k,path,0,coordLimit);
        c.optional(pin,"square",Json::Bool,path);
    }
    const auto bp = pointerChild(p,"buses");
    const auto& buses = j["buses"];
    if (j.has("buses")) c.require(buses.isArray(),bp,"FIELD_TYPE");
    std::set<std::string_view> used;
    for (size_t i = 0; i < buses.items().size(); ++i) {
        const auto& b = buses[i]; const auto path = pointerChild(bp,i);
        c.require(b.isArray() && b.size() >= 2,path,"BUS_SIZE");
        for (size_t k = 0; k < b.items().size(); ++k) {
            const auto& id = b[k]; const auto item = pointerChild(path,k);
            if (!nonempty(id) || !ids.count(id.str())) c.require(false,item,"BUS_PIN_UNKNOWN");
            else c.require(used.insert(id.str()).second,item,"BUS_PIN_OVERLAP");
        }
    }
    const auto hp = pointerChild(p,"holes");
    const auto& holes = j["holes"];
    if (j.has("holes")) c.require(holes.isArray(),hp,"FIELD_TYPE");
    if (kind == ResourceKind::Template && holes.size() > kMaxTemplatePins) { c.require(false,hp,"TEMPLATE_HOLE_LIMIT"); return; }
    for (size_t i = 0; i < holes.items().size(); ++i) {
        const auto path = pointerChild(hp,i);
        c.point(holes[i]["at"],pointerChild(path,"at"));
        c.boundedNumber(holes[i],"diameter",path,std::numeric_limits<float>::min(),coordLimit);
    }
    if (j.has("graphics")) {
        const auto gp = pointerChild(p,"graphics");
        c.require(j["graphics"].isObject(),gp,"FIELD_TYPE");
        for (auto v : views) if (j["graphics"].has(v)) graphics(j["graphics"][v],pointerChild(gp,v),c);
    }
}

void validateRawPart(const Json& j, ResourceKind kind, bool legacy, ResourceIssues& issues, const std::string& p) {
    validateRawPartImpl(j, kind, legacy, issues, p, false);
}

namespace {
constexpr double substrateMaxMm = 10000;
double substrateDimension(const Json& j) {
    const auto& s = j.str();
    if (s.empty() || s.size() > 24) return 0;
    double n = 0, fraction = 0;
    bool dot = false, digit = false;
    for (char c : s) {
        if (c == '.' && !dot && digit) { dot = true; fraction = .1; digit = false; continue; }
        if (c < '0' || c > '9') return 0;
        digit = true;
        if (dot) { n += (c - '0') * fraction; fraction *= .1; }
        else { n = n * 10 + c - '0'; }
        if (n > substrateMaxMm) return 0;
    }
    return digit && n >= 5 ? n : 0;
}

bool documentSubstrate(const Json& d) {
    return d["format"].str() == kComponentFormat && d["compatibility"]["legacy_type"].str() == "pcb_board";
}

bool checkSubstratePart(const Json& part, ResourceIssues& issues, const std::string& p, bool placed) {
    const auto before = issues.report().errorCount;
    const Check c{issues};
    validateRawPartImpl(part, ResourceKind::Component, false, issues, p, true);
    c.require(part["type"].str() == "pcb_board", pointerChild(p,"type"), "PCB_SUBSTRATE_TYPE");
    c.require(part["isBoard"].type() == Json::Bool && part["isBoard"].boolean() &&
              !part["isBreadboard"].boolean(), p, "PCB_SUBSTRATE_FLAGS");
    const auto& views = part["views"];
    c.require(views.isArray() && views.size() == 1 && views[size_t{0}].str() == "pcb",
              pointerChild(p,"views"), "PCB_SUBSTRATE_VIEW");
    auto emptyArray = [](const Json& a) { return a.isArray() && a.size() == 0; };
    c.require(emptyArray(part["buses"]), pointerChild(p,"buses"), "PCB_SUBSTRATE_NO_CONTACTS");
    if (part.has("holes")) c.require(emptyArray(part["holes"]), pointerChild(p,"holes"), "PCB_SUBSTRATE_NO_HOLES");
    for (auto key : {"netProp", "sim", "simParams", "electrical"})
        c.require(!part.has(key), pointerChild(p,key), "PCB_SUBSTRATE_NO_ELECTRICAL");
    const auto& props = part["properties"];
    const auto pp = pointerChild(p,"properties");
    c.require(props.isObject() && props.size() == 3, pp, "PCB_SUBSTRATE_PROPERTIES");
    const double width = substrateDimension(props["width"]), height = substrateDimension(props["height"]);
    c.require(width != 0, pointerChild(pp,"width"), "PCB_SUBSTRATE_DIMENSION");
    c.require(height != 0, pointerChild(pp,"height"), "PCB_SUBSTRATE_DIMENSION");
    const auto& layers = props["layers"].str();
    c.require(layers == "one layer (single-sided)" || layers == "two layers (double-sided)",
              pointerChild(pp,"layers"), "PCB_SUBSTRATE_LAYER");
    const auto& gfx = part["graphics"];
    const auto gp = pointerChild(p,"graphics");
    for (auto v : {"breadboard", "schematic"}) if (gfx.has(v))
        c.require(emptyArray(gfx[v]), pointerChild(gp,v), "PCB_SUBSTRATE_VIEW");
    c.require(gfx.size() <= 1 + size_t(gfx.has("breadboard")) + size_t(gfx.has("schematic")), gp, "PCB_SUBSTRATE_VIEW");
    const auto& rects = gfx["pcb"];
    const auto& rect = rects[size_t{0}];
    const auto& a = rect["a"]; const auto& b = rect["b"];
    const auto pcb = pointerChild(gp,"pcb");
    const bool outline = rects.isArray() && rects.size() == 1 && rect["k"].str() == "rect" &&
        a[size_t{0}].num(1) == 0 && a[size_t{1}].num(1) == 0 &&
        inRange(b[size_t{0}], 1, substrateMaxMm / .0254 + .05) &&
        inRange(b[size_t{1}], 1, substrateMaxMm / .0254 + .05) &&
        (!rect.has("r") || rect["r"].num() == 0) && !rect.has("tag");
    c.require(outline, pcb, "PCB_SUBSTRATE_OUTLINE");
    if (outline && placed && width != 0 && height != 0) {
        // Allow float arithmetic from the pinned legacy geometry calculation.
        const auto mil = [](double mm) { return static_cast<float>(mm) / .0254f; };
        c.require(std::abs(b[size_t{0}].num() - mil(width)) <= .01 &&
                  std::abs(b[size_t{1}].num() - mil(height)) <= .01, pcb, "PCB_SUBSTRATE_OUTLINE_DIMENSION");
    }
    return issues.report().errorCount == before;
}
}

bool validateLegacyDocumentPcbSubstrate(const Json& part, ResourceIssues& issues, const std::string& pointer) {
    return checkSubstratePart(part, issues, pointer, false);
}

ValidatedResource::ValidatedResource(DefinitionRef ref, Json doc, std::string bytes, bool overrideReview, bool documentOnly,
                                     bool derived)
    : ref_(std::move(ref)), projection_(std::move(doc)), canonical_(std::move(bytes)),
      legacyOverride_(overrideReview), documentOnly_(documentOnly), derived_(derived) {}

class ResourceValidator {
public:
    ResourceValidator(ResourceIssues& issues, const ResourceValidationOptions& options) : issues_(issues), options_(options), c_{issues} {}

    ValidatedInput run(const Json& source, const std::string& p, bool closureRow = false) {
        const size_t errors = issues_.report().errorCount;
        if (!source.isObject()) { c_.require(false,p,"DESCRIPTOR_OBJECT"); return {}; }
        auto kind = ResourceKind::Invalid;
        bool legacy = false, bare = false;
        int minVersion = 1, maxVersion = 1;
        const auto& format = source["format"].str();
        if (format == kComponentFormat) { kind = ResourceKind::Component; minVersion = maxVersion = kComponentVersion; }
        else if (format == kTemplateFormat) { kind = ResourceKind::Template; minVersion = maxVersion = kTemplateVersion; }
        else if (format == kBundleFormat) {
            minVersion = maxVersion = kBundleVersion;
            const auto& discriminator = source["kind"].str();
            if (discriminator == "catalog") kind = ResourceKind::CatalogBundle;
            else if (discriminator == "assembly") kind = ResourceKind::AssemblyBundle;
            else { c_.require(false,pointerChild(p,"kind"),"BUNDLE_KIND"); return {}; }
        } else if (options_.allowLegacyComponent && !closureRow && format == "designElectronics-part") {
            kind = ResourceKind::Component; legacy = true; maxVersion = 3;  // 3: MESH artwork
        } else if (options_.allowLegacyComponent && !closureRow && !source.has("format") && !source.has("version") && barePart(source)) {
            kind = ResourceKind::Component; legacy = bare = true;
        } else { c_.require(false,pointerChild(p,"format"),"UNSUPPORTED_FORMAT"); return {}; }
        if (!bare && !integer(source["version"],minVersion,maxVersion)) {
            c_.require(false,pointerChild(p,"version"),"UNSUPPORTED_VERSION"); return {};
        }
        const bool bundle = kind == ResourceKind::CatalogBundle || kind == ResourceKind::AssemblyBundle;
        if (bundle && closureRow) { c_.require(false,p,"NESTED_BUNDLE"); return {}; }
        if (bundle) {
            const auto& rows = source["resources"];
            const auto path = pointerChild(p,"resources");
            c_.require(rows.isArray(),path,"CLOSURE_REQUIRED");
            c_.require(rows.size() <= kMaxBundleDefinitions,path,"BUNDLE_DEFINITION_LIMIT");
            if (kind == ResourceKind::AssemblyBundle) {
                const auto ap = pointerChild(p,"assembly");
                const auto& a = source["assembly"];
                c_.require(a.isObject(),ap,"ASSEMBLY_OBJECT");
                c_.require(a["parts"].size() <= kMaxBundleInstances,pointerChild(ap,"parts"),"BUNDLE_INSTANCE_LIMIT");
                if (a.has("assembly_instances")) c_.require(a["assembly_instances"].size() <= kMaxBundleInstances,pointerChild(ap,"assembly_instances"),"BUNDLE_INSTANCE_LIMIT");
            } else c_.require(source["members"].size() <= kMaxBundleDefinitions,pointerChild(p,"members"),"BUNDLE_MEMBER_LIMIT");
            if (issues_.report().errorCount != errors) return {};
        }
        if (kind == ResourceKind::Template) {
            const auto& part = source["part"];
            for (auto field : {"pins","holes"}) if (part[field].size() > kMaxTemplatePins) {
                issues_.add(std::string_view(field) == "pins" ? "TEMPLATE_PIN_LIMIT" : "TEMPLATE_HOLE_LIMIT", pointerChild(pointerChild(p,"part"),field));
                return {};
            }
        }
        Json descriptor = source;
        bool legacyOverride = false;
        if (legacy && !adaptLegacy(source, descriptor, bare, legacyOverride, p)) return {};
        const auto mp = pointerChild(p,"meta");
        const auto& meta = descriptor["meta"];
        c_.require(meta.isObject(),mp,"META_REQUIRED");
        const std::string id = meta["id"].str();
        c_.require(logicalId(id),pointerChild(mp,"id"),"RESOURCE_ID");
        for (auto field : {"name","version","description","author","datasheet","source","created","notes"}) c_.optional(meta,field,Json::String,mp);
        const auto cp = pointerChild(p,"compatibility");
        if (!legacy && (reservedId(id) || descriptor.has("compatibility"))) {
            const auto& type = descriptor["compatibility"]["legacy_type"];
            const bool permitted = options_.allowResolvedLegacy && kind == ResourceKind::Component && nonempty(type) &&
                type.str() == descriptor["part"]["type"].str() && id == legacyId(type.str(),options_);
            c_.require(permitted, reservedId(id) ? pointerChild(mp,"id") : cp, "LEGACY_ALIAS_RESERVED");
            c_.optional(descriptor["compatibility"],"override_review",Json::Bool,cp);
            legacyOverride = permitted && descriptor["compatibility"]["override_review"].boolean();
        }
        if (!legacy && meta.has("replaces")) c_.require(false,pointerChild(mp,"replaces"),"LEGACY_OVERRIDE_ONLY");
        const auto vp = pointerChild(p,"variant");
        c_.optional(descriptor,"variant",Json::Object,p);
        Json variant = descriptor.has("variant") ? descriptor["variant"] : Json::object();
        if (!variant.has("id")) variant.set("id","default");
        const std::string variantId = variant["id"].str();
        c_.require(logicalId(variantId),pointerChild(vp,"id"),"VARIANT_ID");
        bool derived = false;
        if (variant.has("kind")) {
            const std::string variantKind = variant["kind"].str();
            if (variantKind == "derived") {
                if (!options_.allowDocumentDerivedComponent || closureRow || legacy || kind != ResourceKind::Component) {
                    issues_.add("DERIVED_COMPONENT_DOCUMENT_ONLY", pointerChild(vp,"kind"));
                    return {};
                }
                derived = true;
            } else if (variantKind != "resolved") {
                c_.require(false,pointerChild(vp,"kind"),"VARIANT_KIND");
                return {};
            }
        }
        if (variant.has("editable_properties")) c_.strings(variant["editable_properties"],pointerChild(vp,"editable_properties"));
        if (variant.has("geometry_properties")) c_.props(variant["geometry_properties"],pointerChild(vp,"geometry_properties"));
        descriptor.set("variant",variant);
        if (derived) {
            // A derived component is the base part's behaviour and schematic/PCB
            // geometry with imported breadboard artwork. The base reference is
            // resolved and compared inside the document closure (checkDerivedClosure).
            DefinitionRef base;
            c_.require(readDefinitionRef(variant["base"], base) && base.kind == ResourceKind::Component,
                       pointerChild(vp,"base"), "DERIVED_BASE_REQUIRED");
            c_.require(variant["skin"].isObject(), pointerChild(vp,"skin"), "DERIVED_SKIN_REQUIRED");
            for (auto field : {"id","title","author","source","license"})
                c_.optional(variant["skin"], field, Json::String, pointerChild(vp,"skin"));
            c_.require(variant["geometry_properties"].isObject(), pointerChild(vp,"geometry_properties"), "DERIVED_VARIANT");
            c_.require(!descriptor.has("compatibility"), cp, "DERIVED_COMPONENT_COMPATIBILITY");
        }
        const bool substrate = kind == ResourceKind::Component && !legacy && documentSubstrate(descriptor);
        std::vector<ResourceSnapshot> dependencies;
        if (bundle) checkBundle(descriptor,kind,p,dependencies);
        else if (substrate) {
            if (!options_.allowDocumentPcbSubstrate || closureRow) {
                issues_.add("PCB_SUBSTRATE_DOCUMENT_ONLY", cp);
                return {};
            }
            const auto& part = descriptor["part"];
            const auto& frozen = variant["geometry_properties"];
            c_.require(id == "pcb_board" && part["type"].str() == "pcb_board", mp, "PCB_SUBSTRATE_TYPE");
            c_.require(!descriptor.has("electrical") && !descriptor.has("block") &&
                       descriptor["compatibility"].isObject() && descriptor["compatibility"].size() == 1,
                       cp, "PCB_SUBSTRATE_NO_ELECTRICAL");
            c_.require(variant["kind"].str() == "resolved" && !variant.has("editable_properties") &&
                       frozen.isObject() && frozen.size() == 3, vp, "PCB_SUBSTRATE_VARIANT");
            for (auto key : {"width", "height", "layers"})
                c_.require(frozen[key].isString() && frozen[key].str() == part["properties"][key].str(),
                           pointerChild(pointerChild(vp,"geometry_properties"),key), "PCB_SUBSTRATE_VARIANT");
            checkSubstratePart(part, issues_, pointerChild(p,"part"), true);
        } else if (derived) {
            // Behaviour (electrical block, sim, schematic/PCB) is the base's and is
            // compared across the document closure; the descriptor still has to be
            // valid on its own.
            validateRawPart(descriptor["part"],kind,false,issues_,pointerChild(p,"part"));
            checkElectrical(descriptor,p);
        } else {
            validateRawPart(descriptor["part"],kind,false,issues_,pointerChild(p,"part"));
            if (kind == ResourceKind::Component) checkElectrical(descriptor,p);
            else if (issues_.report().errorCount == errors) {
                if (!options_.normalizeTemplate) c_.require(false,p,"TEMPLATE_NORMALIZER_UNAVAILABLE");
                else if (!options_.normalizeTemplate(descriptor,issues_,p) && issues_.report().errorCount == errors) c_.require(false,p,"TEMPLATE_NORMALIZATION_FAILED");
            }
        }
        if (issues_.report().errorCount != errors) return {};
        if (options_.validateDomain) options_.validateDomain(kind,descriptor,issues_,p);
        if (issues_.report().errorCount != errors) return {};
        for (auto key : {"local_path","installed_at","cache","content_hash"}) descriptor.erase(key);
        std::string canonical;
        if (!descriptor.canonicalize(canonical)) { c_.require(false,p,"CANONICAL_JSON"); return {}; }
        const auto contentHash = sha256(canonical);
        return {ResourceSnapshot(new ValidatedResource({kind,id,contentHash,variantId}, std::move(descriptor), std::move(canonical),
                                                       legacyOverride, substrate || derived, derived)),
                std::move(dependencies)};
    }

private:
    ResourceIssues& issues_;
    const ResourceValidationOptions& options_;
    const Check c_;

    bool adaptLegacy(const Json& source, Json& descriptor, bool bare, bool& overrideReview, const std::string& p) {
        const auto errorCount = issues_.report().errorCount;
        const auto partPath = bare ? p : pointerChild(p,"part");
        const auto mp = pointerChild(p,"meta");
        const auto& oldMeta = source["meta"];
        if (!bare) {
            c_.optional(source,"meta",Json::Object,p);
            c_.optional(source,"block",Json::String,p);
            c_.optional(oldMeta,"replaces",Json::Bool,mp);
            for (auto field : {"id","name","category","datasheet","source","created","author","notes"}) c_.optional(oldMeta,field,Json::String,mp);
            if (oldMeta["tags"].isArray()) c_.strings(oldMeta["tags"],pointerChild(mp,"tags"));
            else c_.optional(oldMeta,"tags",Json::String,mp);
        }
        if (issues_.report().errorCount != errorCount) return false;
        Json part;
        if (bare) {
            part = source;
            // These were descriptor-root metadata in the original bare form,
            // not nested PartDef data to retain after wrapping.
            for (auto k : {"local_path","installed_at","cache","content_hash"}) part.erase(k);
        } else if (source.has("part")) part = source["part"];
        else {
            std::string err;
            if (!nonempty(source["block"]) || !options_.resolveLegacyBlock || !options_.resolveLegacyBlock(source,part,err)) {
                issues_.add("LEGACY_BLOCK_UNRESOLVED",pointerChild(p,"block"),std::move(err)); return false;
            }
        }
        validateRawPart(part,ResourceKind::Component,true,issues_,partPath);
        if (issues_.report().errorCount != errorCount) return false;
        const std::string type = part["type"].str();
        Json meta = bare || !oldMeta.isObject() ? Json::object() : oldMeta;
        overrideReview = meta["replaces"].boolean();
        if (overrideReview) issues_.add("LEGACY_OVERRIDE_REVIEW",pointerChild(mp,"replaces"),"Legacy override is not approval to set active",Severity::Warning);
        meta.erase("replaces");
        meta.set("id",legacyId(type,options_));
        if (!part.has("views")) {
            auto all = Json::array();
            for (auto v : views) all.push(v);
            part.set("views",std::move(all));
        }
        if (!part.has("properties")) part.set("properties",Json::object());
        if (!part.has("title")) part.set("title",type);
        else if (part["title"].str().empty()) part.set("title",meta["name"].str().empty() ? type : meta["name"].str());
        if (!meta["category"].str().empty()) part.set("category",meta["category"]);
        if (!meta["datasheet"].str().empty()) part.set("datasheet",meta["datasheet"]);
        if (part["category"].str().empty()) part.set("category","Custom");
        const auto& tagValues = part["tags"].items();
        if (part["tags"].str().empty() && std::all_of(tagValues.begin(),tagValues.end(),[](const Json& tag) { return tag.str().empty(); })) {
            if (meta["tags"].isArray()) {
                std::string tags;
                for (const auto& t : meta["tags"].items()) if (!t.str().empty()) {
                    if (!tags.empty()) tags += ' ';
                    tags += t.str();
                }
                if (!tags.empty()) part.set("tags",std::move(tags));
            } else if (!meta["tags"].str().empty()) {
                std::string tags;
                bool gap = false;
                for (char c : meta["tags"].str()) {
                    if (c == ',' || c == ' ' || c == '\t') gap = !tags.empty();
                    else { if (gap) tags += ' '; tags += c; gap = false; }
                }
                if (!tags.empty()) part.set("tags",std::move(tags));
            }
        }
        if (part["silkscreen"].str().empty()) part.set("silkscreen",part["title"]);
        if (!meta.has("name")) meta.set("name",part["title"]);
        if (bare) descriptor = Json::object();
        descriptor.set("format",kComponentFormat);
        descriptor.set("version",kComponentVersion);
        descriptor.set("meta",std::move(meta));
        auto compat = Json::object();
        compat.set("legacy_type",type);
        if (overrideReview) compat.set("override_review",true);
        descriptor.set("compatibility",std::move(compat));
        descriptor.set("part",std::move(part));
        return true;
    }

    void checkElectrical(const Json& doc, const std::string& p) {
        if (!doc.has("electrical")) return;
        const auto& e = doc["electrical"];
        const auto ep = pointerChild(p,"electrical");
        c_.optional(doc,"electrical",Json::Object,p);
        c_.optional(e,"model",Json::String,ep);
        if (e.has("model_version")) c_.require(integer(e["model_version"],1,kMaxWireInteger),pointerChild(ep,"model_version"),"INTEGER_RANGE");
        const auto& pins = doc["part"]["pins"];
        std::set<std::string_view> pinIds;
        for (const auto& pin : pins.items()) pinIds.insert(pin["id"].str());
        for (auto k : {"pin_mapping","pin_roles"}) {
            c_.optional(e,k,Json::Object,ep);
            for (const auto& kv : e[k].members()) {
                const auto& id = std::string_view(k) == "pin_mapping" ? kv.second.str() : kv.first;
                c_.require(nonempty(kv.second) && !id.empty() && pinIds.count(id),pointerChild(pointerChild(ep,k),kv.first),"ELECTRICAL_PIN_UNKNOWN");
            }
        }
        if (e.has("capabilities")) c_.strings(e["capabilities"],pointerChild(ep,"capabilities"));
        for (auto k : {"parameters","property_constraints"}) c_.optional(e,k,Json::Object,ep);
    }

    void checkBundle(Json& doc, ResourceKind kind, const std::string& p, std::vector<ResourceSnapshot>& deps) {
        const auto rp = pointerChild(p,"resources");
        auto* rows = doc.findMember("resources");
        std::set<DefinitionRef> verified, seen;
        for (size_t i = 0; i < rows->size(); ++i) {
            auto& row = *rows->findItem(i);
            const auto path = pointerChild(rp,i);
            Json refOnly = row;
            refOnly.erase("document");
            DefinitionRef ref;
            if (!row.has("document") || !readDefinitionRef(refOnly,ref)) { c_.require(false,path,"CLOSURE_REF"); continue; }
            if (ref.kind != ResourceKind::Template && ref.kind != ResourceKind::Component) { c_.require(false,path,"NESTED_BUNDLE"); continue; }
            if (!seen.insert(ref).second) { c_.require(false,path,"DUPLICATE_CLOSURE_REF"); continue; }
            auto child = run(row["document"],pointerChild(path,"document"),true);
            if (!child.root) continue;
            if (!(child.root->ref() == ref)) { c_.require(false,path,"CLOSURE_REF_MISMATCH"); continue; }
            verified.insert(ref);
            row.set("document",child.root->projection());
            deps.push_back(std::move(child.root));
        }
        auto requireExact = [&](const Json& j, const std::string& path, DefinitionRef& ref) {
            if (!readDefinitionRef(j,ref)) { c_.require(false,path,"DEFINITION_REF"); return false; }
            if (!verified.count(ref)) { c_.require(false,path,"UNRESOLVED_DEFINITION_REF"); return false; }
            return true;
        };
        if (kind == ResourceKind::CatalogBundle) {
            const auto mp = pointerChild(p,"members");
            const auto& members = doc["members"];
            c_.require(members.isArray(),mp,"MEMBERS_REQUIRED");
            std::set<DefinitionRef> memberRefs;
            for (size_t i = 0; i < members.items().size(); ++i) {
                const auto path = pointerChild(mp,i);
                DefinitionRef ref;
                if (requireExact(members[i],path,ref)) c_.require(memberRefs.insert(ref).second,path,"DUPLICATE_MEMBER_REF");
            }
        } else {
            const auto ap = pointerChild(p,"assembly");
            const auto& a = doc["assembly"];
            const auto& parts = a["parts"];
            c_.require(parts.isArray(),pointerChild(ap,"parts"),"PARTS_REQUIRED");
            std::set<std::string_view> localIds;
            for (auto field : {"parts","wires","notes","annotations","junctions","ports"}) {
                const auto fp = pointerChild(ap,field);
                c_.optional(a,field,Json::Array,ap);
                for (size_t i = 0; i < a[field].items().size(); ++i) {
                    const auto path = pointerChild(fp,i);
                    const auto& obj = a[field][i];
                    const auto& id = obj["local_id"].str();
                    c_.require(logicalId(id) && localIds.insert(id).second,pointerChild(path,"local_id"),"ASSEMBLY_LOCAL_ID");
                    if (std::string_view(field) != "parts") continue;
                    DefinitionRef ref;
                    requireExact(obj["definition"],pointerChild(path,"definition"),ref);
                    if (obj.has("properties")) c_.props(obj["properties"],pointerChild(path,"properties"));
                    const auto pl = pointerChild(path,"placement");
                    c_.require(obj["placement"].isObject(),pl,"PLACEMENT_REQUIRED");
                    for (const auto& placement : obj["placement"].members()) {
                        const auto q = pointerChild(pl,placement.first);
                        const auto& pose = placement.second;
                        c_.require(std::find(std::begin(views),std::end(views),placement.first) != std::end(views),q,"INVALID_VIEW");
                        c_.point(pose["at"],pointerChild(q,"at"));
                        c_.require(integer(pose["rotation"],0,270) && std::fmod(pose["rotation"].num(),90) == 0,pointerChild(q,"rotation"),"INVALID_ROTATION");
                        c_.require(pose["flip"].type() == Json::Bool,pointerChild(q,"flip"),"FIELD_TYPE");
                    }
                }
            }
        }
    }
};

namespace {
bool sameJson(const Json& a, const Json& b) {
    std::string x, y;
    return a.canonicalize(x) && b.canonicalize(y) && x == y;
}
}  // namespace

bool checkDerivedClosure(const Json& derivedDescriptor, const Json& baseDescriptor, std::string* code, std::string* pointer) {
    auto fail = [&](const char* c, const std::string& ptr) {
        if (code) *code = c;
        if (pointer) *pointer = ptr;
        return false;
    };
    for (auto key : {"electrical","block"})
        if (!sameJson(derivedDescriptor[key], baseDescriptor[key])) return fail("DERIVED_BEHAVIOR_MISMATCH", std::string("/") + key);
    // The geometry knobs decide what an instance may override; a look must not change them.
    for (auto key : {"geometry_properties","editable_properties"})
        if (!sameJson(derivedDescriptor["variant"][key], baseDescriptor["variant"][key]))
            return fail("DERIVED_VARIANT_MISMATCH", std::string("/variant/") + key);
    const Json& derivedPart = derivedDescriptor["part"];
    const Json& basePart = baseDescriptor["part"];
    if (derivedPart["type"].str() != basePart["type"].str()) return fail("DERIVED_TYPE_MISMATCH", "/part/type");
    // Behaviour and the non-breadboard geometry belong to the base part.
    // Wire-format names, not C++ member names: propertyDefs / properties are what the
    // descriptor carries, and they decide electrical values (defaults) and the editor.
    for (auto key : {"views","sim","simParams","holes","buses","propertyDefs","properties","labelPrefix","isBreadboard",
                     "isBoard","netProp","valueProp","silkscreen","tags"})
        if (!sameJson(derivedPart[key], basePart[key]))
            return fail("DERIVED_BEHAVIOR_MISMATCH", std::string("/part/") + key);
    for (auto view : {"schematic","pcb"})
        if (!sameJson(derivedPart["graphics"][view], basePart["graphics"][view]))
            return fail("DERIVED_GRAPHICS_MISMATCH", std::string("/part/graphics/") + view);
    const auto& dp = derivedPart["pins"];
    const auto& bp = basePart["pins"];
    if (dp.size() != bp.size()) return fail("DERIVED_PIN_MISMATCH", "/part/pins");
    for (size_t i = 0; i < dp.size(); ++i) {
        const auto& d = dp[i];
        const auto& b = bp[i];
        if (d["id"].str() != b["id"].str()) return fail("DERIVED_PIN_MISMATCH", "/part/pins/" + std::to_string(i) + "/id");
        for (auto key : {"name","schematic","pcb","pad","drill","padH","square"})
            if (!sameJson(d[key], b[key]))
                return fail("DERIVED_PIN_MISMATCH", "/part/pins/" + std::to_string(i) + "/" + key);
    }
    return true;
}

ValidatedInput validateResource(const Json& document, ResourceIssues& issues, const ResourceValidationOptions& options, const std::string& pointer) {
    return ResourceValidator(issues,options).run(document,pointer);
}

bool isBundleDocument(const Json& document) {
    if (!document.isObject() || document["format"].str() != kBundleFormat) return false;
    if (!document["version"].exactSafeInteger() || document["version"].num() != kBundleVersion) return false;
    const std::string kind = document["kind"].str();
    return kind == "catalog" || kind == "assembly";
}

} // namespace pv

namespace pv {
ResourceSnapshot rewriteResourceIdentity(const ResourceSnapshot& source, std::string id,
                                         const std::vector<ResourceSnapshot>& replacements, ResourceIssues& issues) {
    if (!source) return {};
    if (source->documentOnly()) { issues.add("PCB_SUBSTRATE_DOCUMENT_ONLY", "/compatibility"); return {}; }
    const auto& old = source->ref();
    if (id.empty()) id = old.id;
    if (id != old.id && (!logicalId(id) || reservedId(id) || source->projection().has("compatibility"))) {
        issues.add(source->projection().has("compatibility") ? "LEGACY_BEHAVIOR_UNREPRESENTABLE" : "RESOURCE_ID","/meta/id");
        return {};
    }
    Json doc = source->projection();
    doc.findMember("meta")->set("id",id);
    if (!replacements.empty()) {
        auto fail = [&](const std::string& pointer) -> ResourceSnapshot {
            issues.add("CLOSURE_REWRITE",pointer);
            return {};
        };
        if (old.kind != ResourceKind::CatalogBundle && old.kind != ResourceKind::AssemblyBundle) return fail("/resources");
        auto* rows = doc.findMember("resources");
        if (!rows || !rows->isArray() || rows->size() != replacements.size()) return fail("/resources");
        std::map<DefinitionRef,DefinitionRef> remap;
        for (size_t i = 0; i < replacements.size(); ++i) {
            auto& row = *rows->findItem(i);
            Json ref = row; ref.erase("document");
            DefinitionRef before;
            if (!row.has("document") || !replacements[i] || !readDefinitionRef(ref,before)) return fail(pointerChild("/resources",i));
            if (replacements[i]->documentOnly()) return fail(pointerChild("/resources",i));
            const auto& after = replacements[i]->ref();
            if (!(before == after)) {
                remap.emplace(before,after);
                row = definitionRefJson(after);
                row.set("document",replacements[i]->projection());
            }
        }
        auto rewrite = [&](Json* j) {
            DefinitionRef before;
            if (!j || !readDefinitionRef(*j,before)) return false;
            if (auto it = remap.find(before); it != remap.end()) *j = definitionRefJson(it->second);
            return true;
        };
        // Only the selected bundle kind's wire fields carry references. The
        // other kind's fields may be arbitrary hashed extensions.
        if (old.kind == ResourceKind::CatalogBundle) {
            auto* members = doc.findMember("members");
            if (!members || !members->isArray()) return fail("/members");
            for (size_t i = 0; i < members->size(); ++i)
                if (!rewrite(members->findItem(i))) return fail(pointerChild("/members",i));
        } else {
            auto* assembly = doc.findMember("assembly");
            auto* parts = assembly ? assembly->findMember("parts") : nullptr;
            if (!parts || !parts->isArray()) return fail("/assembly/parts");
            for (size_t i = 0; i < parts->size(); ++i)
                if (!rewrite(parts->findItem(i)->findMember("definition"))) return fail(pointerChild(pointerChild("/assembly/parts",i),"definition"));
        }
    }
    std::string canonical;
    if (!doc.canonicalize(canonical)) { issues.add("CANONICAL_JSON",""); return {}; }
    const auto hash = sha256(canonical);
    return ResourceSnapshot(new ValidatedResource({old.kind,std::move(id),hash,old.variant},std::move(doc),std::move(canonical),
                                                   source->legacyOverride_,false,false));
}
} // namespace pv
