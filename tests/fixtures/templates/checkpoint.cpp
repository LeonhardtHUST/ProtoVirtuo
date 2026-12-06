#include "resources/resource_service.h"
#include "resources/template_model.h"
#include <fstream>
#include <iostream>
#include <iterator>
int main(int argc, char** argv) {
    if (argc != 2) return 2;
    std::ifstream f(argv[1], std::ios::binary);
    if (!f) return 3;
    std::string s((std::istreambuf_iterator<char>(f)), {});
    pv::ResourceValidationOptions o; o.normalizeTemplate = pv::normalizeTemplate;
    pv::ResourceService svc(o); pv::ResourceRegistry registry;
    auto plan = svc.preview(pv::InlineResource{s}, {"temporary-root", 0}, registry);
    for (const auto& i : plan.validation.issues) std::cerr << i.code << " " << i.jsonPointer << '\n';
    if (!plan.validation.ok()) return 1;
    pv::ResourceIssues issues;
    auto batch = svc.pin(plan.id, issues);
    if (!batch || !issues.report().ok()) return 4;
    std::cout << batch->descriptors.root->canonicalBytes() << '\n';
}
