#include "commands/command_types.h"
#include <iostream>
#include <set>

int main() {
    using namespace pv;
    static_assert(kProjectVersionMin == 4 && kProjectVersionMax == 5 && kProjectVersion == 5 &&
                  kLegacyProjectMaxVersion == 4);
    static_assert(kDefaultIssueLimit > 0 && kMaxTemplatePins >= 2800);
    const DefinitionRef base{ResourceKind::Component, "resistor", std::string(64, '0')};
    auto variant = base;
    variant.variant = "axial";
    auto revision = base;
    revision.contentHash = std::string(64, '1');
    const std::set<DefinitionRef> refs{base, base, variant, revision};
    const DocumentStamp opened{{"server", "document", "epoch-a"}, 1};
    const DocumentStamp reopened{{"server", "document", "epoch-b"}, 1};
    const OperationKey documentOp{opened.identity, "op-1"};
    const OperationKey otherEpoch{reopened.identity, "op-1"};
    const OperationKey libraryOp{LibraryIdentity{"document"}, "op-1"};
    static_assert(canAdvanceRevision(kMaxWireInteger - 1) && !canAdvanceRevision(kMaxWireInteger));
    static_assert(isPlacedObjectId(1) && isPlacedObjectId(kObjectIdExhausted - 1));
    static_assert(!isPlacedObjectId(0) && !isPlacedObjectId(kObjectIdExhausted) && !isPlacedObjectId(kMaxWireInteger));
    static_assert(kOperationDigestVersion == 1 && kOperationReceiptVersion == 1);
    ValidationReport truncated;
    truncated.errorCount = 1;
    truncated.totalIssues = 21;
    truncated.nextCursor = "another-page";
    if (refs.size() != 3 || !(base == base) || base == variant || base == revision ||
        opened == reopened || documentOp == otherEpoch || documentOp == libraryOp ||
        !std::holds_alternative<std::monostate>(OperationKey{}.scope) ||
        DefinitionRef{}.kind != ResourceKind::Invalid ||
        ValidationIssue{}.severity != Severity::Error ||
        ImportChoice{}.decision != ImportDecision::Reject ||
        !ValidationReport{}.ok() || truncated.ok()) {
        std::cerr << "Contract reference identity or error-summary invariant failed\n";
        return 1;
    }
    return 0;
}
