#pragma once

#include <map>
#include "partlib.h"
#include "resources/resource_validation.h"

namespace pv {

struct NetScope {
    // Empty is global; nonempty is the ID of a local scope.
    std::string localId;
    bool global() const { return localId.empty(); }
};

class DocumentDefinition {
public:
    const ResourceSnapshot& descriptor() const { return descriptor_; }
    const PartDefPtr& part() const { return part_; }
private:
    DocumentDefinition(ResourceSnapshot descriptor, PartDefPtr part)
        : descriptor_(std::move(descriptor)), part_(std::move(part)) {}
    ResourceSnapshot descriptor_;
    PartDefPtr part_;
    friend class DocumentResources;
};

// Exact resolution context for one candidate document. It has no registry lookup,
// no active-ref fallback, and does not install anything during load.
class DocumentResources {
public:
    bool load(const Json& rows, ResourceIssues& issues, const ResourceValidationOptions& options) {
        if (!rows.isArray()) { issues.add("CLOSURE_REQUIRED", "/resources"); return false; }
        DocumentResources candidate;
        auto nativeOptions = options;
        nativeOptions.allowLegacyComponent = false;
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const auto& row = rows[i];
            const auto ptr = pointerChild("/resources", i);
            Json identity = row;
            identity.erase("document");
            DefinitionRef ref;
            if (!readDefinitionRef(identity, ref) ||
                (ref.kind != ResourceKind::Component && ref.kind != ResourceKind::Template)) {
                issues.add("INVALID_CLOSURE_REF", ptr);
                return false;
            }
            if (candidate.resolve(ref)) { issues.add("DUPLICATE_CLOSURE_REF", ptr); return false; }
            auto resource = validateResource(row["document"], issues, nativeOptions, ptr + "/document").root;
            if (!resource) return false;
            if (!(resource->ref() == ref)) { issues.add("CLOSURE_IDENTITY_MISMATCH", ptr); return false; }
            if (!candidate.add(resource)) { issues.add("DEFINITION_UNRESOLVED", ptr); return false; }
        }
        *this = std::move(candidate);
        return true;
    }

    const DocumentDefinition* resolve(const DefinitionRef& ref) const {
        auto i = definitions_.find(ref);
        return i == definitions_.end() ? nullptr : &i->second;
    }

    bool add(const ResourceSnapshot& resource) {
        if (!resource || (resource->ref().kind != ResourceKind::Component && resource->ref().kind != ResourceKind::Template)) return false;
        if (resolve(resource->ref())) return true;
        auto model = std::make_shared<PartDef>();
        if (!partDefFromJson(resource->projection()["part"], *model)) return false;
        definitions_.emplace(resource->ref(), DocumentDefinition{resource, std::move(model)});
        return true;
    }

private:
    std::map<DefinitionRef, DocumentDefinition> definitions_;
};

} // namespace pv
