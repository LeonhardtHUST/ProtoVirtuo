#include "builtin_templates.h"
#include "template_model.h"

#include <array>
#include <map>

extern "C" const unsigned char pv_templates[];
extern "C" const unsigned long pv_templates_size;

namespace pv {
namespace {
struct Row { std::string_view id, file, size; };
constexpr std::array<Row, 4> trusted{{
    {"mini", "mini.pvtemplate", "mini"},
    {"half-plus", "half-plus.pvtemplate", "half+"},
    {"full-plus", "full-plus.pvtemplate", "full+"},
    {"hust-eic-lesson", "hust-eic-lesson.pvtemplate", "HUST EIC Lesson"},
}};

bool parse(std::string_view bytes, Json& doc, ResourceIssues& issues, const std::string& path) {
    StrictJsonError error;
    if (Json::parseStrict(bytes, doc, error, kMaxResourceBytes)) return true;
    issues.add("EMBEDDED_TEMPLATE_JSON", path);
    return false;
}
}

std::optional<std::string_view> builtinBreadboardId(std::string_view size) {
    for (const auto& row : trusted) if (row.size == size) return row.id;
    return std::nullopt;
}

std::optional<std::vector<ResourceSnapshot>> loadBuiltinTemplates(ResourceIssues& issues) {
    const std::string_view bytes(reinterpret_cast<const char*>(pv_templates), pv_templates_size);
    const auto fatal = [&](const char* code, const std::string& path) -> std::optional<std::vector<ResourceSnapshot>> {
        issues.add(code, path);
        return std::nullopt;
    };
    // The embedded format adds exactly one newline after each body; remove only
    // that byte. Ordinarily an @file line cannot occur in strict JSON payloads.
    std::map<std::string_view, std::string_view> files;
    for (std::size_t at = 0; at < bytes.size();) {
        if (bytes.substr(at, 6) != "@file ") return fatal("EMBEDDED_TEMPLATE_FRAME", "");
        const auto end = bytes.find('\n', at + 6);
        if (end == bytes.npos) return fatal("EMBEDDED_TEMPLATE_FRAME", "");
        const auto next = bytes.find("\n@file ", end + 1);
        if (next == bytes.npos && (end + 1 >= bytes.size() || bytes.back() != '\n'))
            return fatal("EMBEDDED_TEMPLATE_FRAME", "");
        const auto stop = next == bytes.npos ? bytes.size() - 1 : next;
        const auto filename = bytes.substr(at + 6, end - at - 6);
        if (!files.emplace(filename, bytes.substr(end + 1, stop - end - 1)).second)
            return fatal("EMBEDDED_TEMPLATE_DUPLICATE", "");
        at = next == bytes.npos ? bytes.size() : next + 1;
    }
    const auto table = files.find("manifest.json");
    if (files.size() != trusted.size() + 1 || table == files.end())
        return fatal("EMBEDDED_TEMPLATE_SET", "");
    Json manifest;
    if (!parse(table->second, manifest, issues, "/manifest")) return std::nullopt;
    const auto& entries = manifest["templates"];
    if (!manifest.isObject() || !manifest["version"].exactSafeInteger() || manifest["version"].num() != 1 ||
        !entries.isArray() || entries.size() != trusted.size()) return fatal("EMBEDDED_TEMPLATE_MANIFEST", "/manifest");

    ResourceValidationOptions options;
    options.normalizeTemplate = normalizeTemplate;
    std::vector<ResourceSnapshot> result;
    result.reserve(trusted.size());
    for (std::size_t i = 0; i < trusted.size(); ++i) {
        const auto& expected = trusted[i];
        const auto& row = entries[i];
        const auto path = pointerChild("/manifest/templates", i);
        if (!row.isObject() || row["id"].str() != expected.id || row["file"].str() != expected.file ||
            row["legacy_type"].str() != "breadboard" || row["legacy_size"].str() != expected.size)
            return fatal("EMBEDDED_TEMPLATE_MAPPING", path);
        const auto data = files.find(expected.file);
        if (data == files.end()) return fatal("EMBEDDED_TEMPLATE_MISSING", path);
        Json doc;
        if (!parse(data->second, doc, issues, path)) return std::nullopt;
        auto snapshot = validateResource(doc, issues, options, path).root;
        if (!snapshot) return std::nullopt;
        if (snapshot->ref().kind != ResourceKind::Template || snapshot->ref().id != expected.id)
            return fatal("EMBEDDED_TEMPLATE_ID", path);
        result.push_back(std::move(snapshot));
    }
    return result;
}
} // namespace pv
