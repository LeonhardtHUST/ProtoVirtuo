#include "resource_registry.h"

#include <algorithm>
#include <set>

namespace pv {
namespace {
// A document snapshot is resolvable but does not participate in the palette.
int priority(ResourceOrigin o) {
    switch (o) {
        case ResourceOrigin::Builtin: return 3;
        case ResourceOrigin::User: return 2;
        case ResourceOrigin::Bundle: return 1;
        default: return 0;
    }
}
bool installed(const RegistryEntry& e) { return priority(e.origin) > 0; }
}

bool ResourceRegistry::scan(const std::vector<RegistryEntry>& entries, const ActiveSelections& persisted, ResourceIssues& issues) {
    ResourceRegistry next;
    const auto errorCount = issues.report().errorCount;
    for (size_t i=0;i<entries.size();++i) {
        const auto& e = entries[i];
        if (!e.snapshot) { issues.add("INVALID_SNAPSHOT",pointerChild("/resources",i)); continue; }
        if (e.snapshot->documentOnly()) { issues.add("PCB_SUBSTRATE_DOCUMENT_ONLY",pointerChild("/resources",i)); continue; }
        const auto& ref = e.snapshot->ref();
        const auto [it, inserted] = next.entries_.try_emplace(ref,e);
        if (!inserted && it->second.snapshot->canonicalBytes() != e.snapshot->canonicalBytes()) {
            issues.add("HASH_COLLISION",pointerChild("/resources",i)); continue;
        }
        if (!inserted && priority(e.origin) > priority(it->second.origin)) it->second = e;
    }
    for (const auto& item : next.entries_) if (installed(item.second)) next.candidates_[logicalResource(item.first)].push_back(item.first);
    auto decisions = active_;
    for (const auto& d : persisted) decisions[d.first] = d.second;
    for (const auto& d : decisions) {
        const auto c = next.candidates_.find(d.first);
        if (!d.second) next.active_[d.first] = std::nullopt;
        else if (c != next.candidates_.end() && std::find(c->second.begin(),c->second.end(),*d.second) != c->second.end()) next.active_[d.first] = d.second;
        else {
            next.active_[d.first] = std::nullopt;
            issues.add("ACTIVE_REF_MISSING", "/active_ref", "Active ref no longer resolves; no replacement inferred", Severity::Warning);
        }
    }
    for (const auto& c : next.candidates_) {
        if (!next.active_.count(c.first) && c.second.size() == 1) next.active_[c.first] = c.second.front();
        if (next.conflicted(c.first)) issues.add("ACTIVE_REF_CONFLICT","/active_ref",c.first.second,Severity::Warning);
    }
    if (issues.report().errorCount != errorCount) return false;
    *this = std::move(next);
    return true;
}

ResourceSnapshot ResourceRegistry::exact(const DefinitionRef& ref) const {
    const auto it = entries_.find(ref);
    return it == entries_.end() ? nullptr : it->second.snapshot;
}
std::optional<DefinitionRef> ResourceRegistry::active(const LogicalResource& key) const {
    auto it = active_.find(key);
    return it == active_.end() ? std::nullopt : it->second;
}
std::vector<DefinitionRef> ResourceRegistry::candidates(const LogicalResource& key) const {
    auto it = candidates_.find(key);
    return it == candidates_.end() ? std::vector<DefinitionRef>{} : it->second;
}
bool ResourceRegistry::conflicted(const LogicalResource& key) const {
    auto it = candidates_.find(key);
    return !active(key) && it != candidates_.end() && it->second.size() > 1;
}
bool ResourceRegistry::hasBuiltin(const LogicalResource& key) const {
    const auto c = candidates_.find(key);
    if (c != candidates_.end()) for (const auto& r : c->second) if (entries_.at(r).origin == ResourceOrigin::Builtin) return true;
    return false;
}
bool ResourceRegistry::occupied(const LogicalResource& key) const {
    DefinitionRef lower{key.first,key.second,"",""};
    auto i = entries_.lower_bound(lower);
    return i != entries_.end() && logicalResource(i->first) == key;
}

ImportChanges planRegistryImport(const ResourceRegistry& registry, ValidatedInput& batch,
                                 const RequestedImportChoices& requested, std::vector<ImportChoice>& choices,
                                 ResourceIssues& issues, bool legacyOverwrite) {
    if (!batch.root) return {};
    // ValidatedInput can come from the document codec. Origin and conflict
    // choices cannot grant install capability to its local-only snapshots.
    if (batch.root->documentOnly()) { issues.add("PCB_SUBSTRATE_DOCUMENT_ONLY", "/"); return {}; }
    for (size_t i = 0; i < batch.dependencies.size(); ++i) {
        const auto& dep = batch.dependencies[i];
        if (!dep || dep->documentOnly()) {
            issues.add(dep ? "PCB_SUBSTRATE_DOCUMENT_ONLY" : "INVALID_SNAPSHOT", pointerChild("/resources", i));
            return {};
        }
    }
    const auto errorCount = issues.report().errorCount;
    const auto firstChoice = choices.size();
    // Keeping a different installed bundle rejects the incoming bundle as a
    // unit; its unneeded dependency changes must not leak into the library.
    const auto& incomingRoot = batch.root->ref();
    const auto rootChoice = requested.find(incomingRoot);
    if ((incomingRoot.kind == ResourceKind::CatalogBundle || incomingRoot.kind == ResourceKind::AssemblyBundle) &&
        rootChoice != requested.end() && rootChoice->second.decision == ImportDecision::KeepExisting) {
        const auto active = registry.active(logicalResource(incomingRoot));
        const auto installedRoot = registry.entries().find(incomingRoot);
        if (installedRoot == registry.entries().end() || !installed(installedRoot->second)) {
            if (!(rootChoice->second.activeBefore == active)) issues.add("ACTIVE_REF_CHANGED","/choices/0");
            else if (!active) issues.add("KEEP_EXISTING_UNRESOLVED","/choices/0");
            else if (requested.size() != 1) issues.add("BUNDLE_KEEP_EXISTING_ATOMIC","/choices");
            choices.push_back({incomingRoot,ImportDecision::KeepExisting,active,issues.report().ok() ? active : std::nullopt});
            return {};
        }
    }
    std::set<DefinitionRef> matched;
    std::map<LogicalResource,size_t> counts;
    for (const auto& dep : batch.dependencies) ++counts[logicalResource(dep->ref())];
    ++counts[logicalResource(batch.root->ref())];
    std::set<LogicalResource> allocated;
    ImportChanges changes;
    ValidatedInput result = batch;
    bool closureChanged = false;

    auto process = [&](ResourceSnapshot& snapshot, bool dependency, const DefinitionRef& lookupRef) {
        const auto ref = snapshot->ref();
        const auto key = logicalResource(ref);
        const auto active = registry.active(key);
        const auto found = registry.entries().find(ref);
        const bool exact = found != registry.entries().end() && installed(found->second);
        const bool builtin = registry.hasBuiltin(key);
        const auto candidates = registry.candidates(key);
        const bool conflict = !exact && (!candidates.empty() || counts[key] > 1);
        const auto request = requested.find(lookupRef);
        ImportChoice choice{lookupRef,ImportDecision::Reject,active,std::nullopt};
        const auto path = pointerChild("/choices",choices.size());
        if (request != requested.end()) {
            matched.insert(lookupRef);
            choice.decision = request->second.decision;
            if (!(request->second.activeBefore == active)) {
                issues.add("ACTIVE_REF_CHANGED",path);
                choices.push_back(std::move(choice)); return;
            }
        } else if (exact) choice.decision = ImportDecision::KeepExisting;
        else if (!conflict && !snapshot->requestsLegacyOverrideReview()) choice.decision = ImportDecision::SetActive;
        else if (legacyOverwrite && active && !builtin && found == registry.entries().end() && registry.entries().at(*active).origin == ResourceOrigin::User && !snapshot->requestsLegacyOverrideReview())
            choice.decision = ImportDecision::SetActive;

        switch (choice.decision) {
            case ImportDecision::Reject:
                issues.add(conflict || snapshot->requestsLegacyOverrideReview() ? "RESOURCE_CONFLICT" : "IMPORT_REJECTED",path,key.second);
                break;
            case ImportDecision::KeepExisting:
                if (!dependency && closureChanged && request != requested.end()) {
                    // The explicit choice names the pre-rewrite root. Prefer
                    // that exact installed snapshot even if it is inactive.
                    const auto original = registry.entries().find(lookupRef);
                    if (original != registry.entries().end() && installed(original->second)) choice.resultingRef = lookupRef;
                }
                if (!choice.resultingRef) {
                    if (exact) choice.resultingRef = ref;
                    else if (active && !dependency) choice.resultingRef = active;
                    else issues.add("KEEP_EXISTING_UNRESOLVED",path,"Keep-existing cannot drop an exact dependency");
                }
                break;
            case ImportDecision::SetActive:
                if (builtin && (!exact || found->second.origin != ResourceOrigin::Builtin)) {
                    issues.add("BUILTIN_ACTIVE_PROTECTED",path); break;
                }
                if (snapshot->requestsLegacyOverrideReview() && builtin) {
                    issues.add("BUILTIN_ACTIVE_PROTECTED",path); break;
                }
                if (const auto it = changes.selections.find(key); it != changes.selections.end() && it->second && !(*it->second == ref)) {
                    issues.add("MULTIPLE_ACTIVE_REFS",path); break;
                }
                if (!exact) changes.registrations.push_back({snapshot,ResourceOrigin::User});
                if (!(active == std::optional<DefinitionRef>(ref))) changes.selections[key] = ref;
                choice.resultingRef = ref;
                break;
            case ImportDecision::InstallInactive:
                if (!exact) changes.registrations.push_back({snapshot,ResourceOrigin::User});
                if (!active && !changes.selections.count(key)) changes.selections[key] = std::nullopt;
                choice.resultingRef = ref;
                break;
            case ImportDecision::CopyAsNewId: {
                std::string id = request->second.copyId;
                auto free = [&](const std::string& x) {
                    LogicalResource k{key.first,x};
                    return !registry.occupied(k) && !counts.count(k) && !allocated.count(k);
                };
                if (id.empty()) for (size_t n=1;;++n) {
                    auto suffix = "-copy-" + std::to_string(n);
                    auto proposed = key.second.substr(0,96-suffix.size()) + suffix;
                    if (free(proposed)) { id = std::move(proposed); break; }
                }
                if (!logicalId(id) || !free(id)) { issues.add("COPY_ID_CONFLICT",path); break; }
                auto copied = rewriteResourceIdentity(snapshot,id,{},issues);
                if (!copied) break;
                snapshot = copied;
                const auto copyKey = logicalResource(copied->ref());
                allocated.insert(copyKey);
                changes.registrations.push_back({copied,ResourceOrigin::User});
                changes.selections[copyKey] = copied->ref();
                choice.resultingRef = copied->ref();
                if (dependency) closureChanged = true;
                break;
            }
        }
        choices.push_back(std::move(choice));
    };
    for (size_t i=0;i<result.dependencies.size();++i) process(result.dependencies[i],true,batch.dependencies[i]->ref());
    if (closureChanged) result.root = rewriteResourceIdentity(result.root,{},result.dependencies,issues);
    if (result.root) process(result.root,false,batch.root->ref());
    if (matched.size() != requested.size()) issues.add("UNKNOWN_IMPORT_CHOICE","/choices");
    if (issues.report().errorCount != errorCount) return {};
    if (closureChanged && choices.back().decision == ImportDecision::KeepExisting &&
        choices.back().resultingRef && !(*choices.back().resultingRef == result.root->ref())) {
        // Closure rewriting changed the incoming identity, but the root choice
        // retained an installed bundle. Discard all provisional dependency
        // changes and choices. Keep the rewritten incoming projection so the
        // store can distinguish this discard from an exact reinstall.
        auto root = std::move(choices.back());
        choices.resize(firstChoice);
        choices.push_back(std::move(root));
        batch = std::move(result);
        return {};
    }
    batch = std::move(result);
    return changes;
}

} // namespace pv
