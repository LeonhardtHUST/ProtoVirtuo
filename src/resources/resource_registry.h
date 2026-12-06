#pragma once

#include "resource_validation.h"
#include <map>

namespace pv {

using LogicalResource = std::pair<ResourceKind,std::string>;
inline LogicalResource logicalResource(const DefinitionRef& r) { return {r.kind,r.id}; }

struct RegistryEntry {
    ResourceSnapshot snapshot;
    ResourceOrigin origin = ResourceOrigin::User;
};
// Absent entry permits scan inference; an explicit null keeps an ID inactive.
using ActiveSelections = std::map<LogicalResource,std::optional<DefinitionRef>>;

class ResourceRegistry {
public:
    // Atomically builds this read model from validated snapshots. With no new
    // persisted choice, keeps existing choices; never uses scan order as policy.
    bool scan(const std::vector<RegistryEntry>&, const ActiveSelections& persisted, ResourceIssues&);
    ResourceSnapshot exact(const DefinitionRef&) const;
    std::optional<DefinitionRef> active(const LogicalResource&) const;
    std::vector<DefinitionRef> candidates(const LogicalResource&) const;
    bool conflicted(const LogicalResource&) const;
    bool hasBuiltin(const LogicalResource&) const;
    bool occupied(const LogicalResource&) const;
    const std::map<DefinitionRef,RegistryEntry>& entries() const { return entries_; }
    const ActiveSelections& selections() const { return active_; }
private:
    std::map<DefinitionRef,RegistryEntry> entries_;
    std::map<LogicalResource,std::vector<DefinitionRef>> candidates_;
    ActiveSelections active_;
};

struct RequestedImportChoice {
    ImportDecision decision = ImportDecision::Reject;
    // A caller explicitly binds to the inspected active ref (or no active).
    std::optional<DefinitionRef> activeBefore;
    // Copy-as-new uses a caller-selected free logical ID, or allocates one.
    std::string copyId;
};
using RequestedImportChoices = std::map<DefinitionRef,RequestedImportChoice>;

struct ImportChanges {
    std::vector<RegistryEntry> registrations;
    ActiveSelections selections;
};

// Pure planning over a revision-bound registry. Does not publish changes.
ImportChanges planRegistryImport(const ResourceRegistry&, ValidatedInput&,
                                 const RequestedImportChoices&, std::vector<ImportChoice>&,
                                 ResourceIssues&, bool legacyOverwrite = false);

} // namespace pv
