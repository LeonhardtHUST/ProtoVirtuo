#include "resources/builtin_templates.h"
#include "resources/resource_registry.h"

#include <iostream>

int main() {
    pv::ResourceIssues issues;
    const auto templates = pv::loadBuiltinTemplates(issues);
    if (!templates || !issues.report().ok() || templates->size() != 4) {
        for (const auto& issue : issues.report().issues)
            std::cerr << issue.code << ' ' << issue.jsonPointer << '\n';
        return 1;
    }
    std::vector<pv::RegistryEntry> rows;
    constexpr std::string_view legacy[] = {"mini", "half+", "full+", "HUST EIC Lesson"};
    constexpr std::size_t counts[] = {170, 396, 834, 2800};
    for (std::size_t i = 0; i < templates->size(); ++i) {
        const auto mapped = pv::builtinBreadboardId(legacy[i]);
        const auto& def = (*templates)[i];
        if (!mapped || *mapped != def->ref().id || def->projection()["part"]["pins"].size() != counts[i] ||
            def->ref().contentHash != pv::sha256(def->canonicalBytes())) return 2;
        rows.push_back({def, pv::ResourceOrigin::Builtin});
    }
    pv::ResourceRegistry registry;
    if (pv::builtinBreadboardId("untrusted-board") || !registry.scan(rows, {}, issues)) return 3;
    for (const auto& row : rows) {
        const auto& ref = row.snapshot->ref();
        const auto active = registry.active(pv::logicalResource(ref));
        if (!active || !(*active == ref) || registry.exact(ref) != row.snapshot) return 4;
    }
    std::cout << "PASS four embedded and normalized builtin templates, exact registry and HUST mapping\n";
}
