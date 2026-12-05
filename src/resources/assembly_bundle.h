// ProtoVirtuo — assembly capture (T12, checkpoint A).
//
// Turns a document selection into a self-contained assembly bundle:
//
//   * the conductive closure of the selection, computed from the shared T10
//     ConductiveGraph (declared internal buses, pin contacts, wire attachments,
//     free endpoint contacts, explicit junctions). Scoped named nets never pull
//     a foreign part in: a name can only separate objects, never add them.
//   * unselected ordinary parts stay at the boundary; the wire chain that joins
//     the selected conductors is included. A part whose internal bus is needed
//     to keep those conductors joined is a *required support* and is previewed
//     explicitly; the capture refuses to drop it silently.
//   * cross-boundary connections become ports (pin binding or wire-end
//     binding), and every cut is reported with the foreign object it used to
//     reach, so nothing disappears without a trace.
//   * the candidate bundle is validated by the same resource validator as a
//     library import (closure rows, references, placements, wires, ports and
//     named nets), so a capture that the validator would reject never leaves
//     this module as a success.
//
// Checkpoint A only captures and previews. It never edits the source document:
// the signature takes `const Document&` and every candidate lives in local
// state, so a rejection cannot leave a half-written capture behind (also see
// tests/assembly). Insertion, ID remap and undo are checkpoint B.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "doc.h"
#include "json.h"
#include "resources/resource_types.h"
#include "resources/resource_validation.h"

namespace pv {

// What to do with a part the closure needs (or that a selected object
// physically sits on).
enum class AssemblySupportPolicy {
    // Required supports are included automatically; optional physical supports
    // stay out and are reported in the preview.
    IncludeRequired,
    // A required support must be named in `acceptedSupportParts`, otherwise the
    // capture is rejected with ASSEMBLY_SUPPORT_REQUIRED.
    RequireExplicit,
    // Every listed support (required and optional) is included.
    IncludeAll,
};

// The selected object IDs. Parts and wires are the checkpoint-A selection;
// notes/annotations are optional extras so an assembly can carry its markup and
// the image/code dependencies reachable from it.
struct AssemblySelection {
    std::vector<int> parts;
    std::vector<int> wires;
    std::vector<int> notes;
    std::vector<int> annotations;
};

struct AssemblyCaptureOptions {
    // Logical identity of the captured bundle. Required; never derived from a
    // display name.
    std::string bundleId;
    std::string bundleName;
    std::string bundleVersion;  // empty = omit meta.version
    AssemblySupportPolicy supportPolicy = AssemblySupportPolicy::IncludeRequired;
    // Parts explicitly accepted by the caller (policy RequireExplicit / mixed).
    std::vector<int> acceptedSupportParts;
    // false (default): every named net in the bundle lives in a fresh local
    // scope, so two insertions cannot short through CLK/GND. true keeps global
    // scope names global (an explicit external connection decision).
    bool preserveGlobalNamedNets = false;
};

// One part the capture either included or wants to include, with the reason.
struct AssemblyCaptureSupport {
    int partId = 0;
    std::string localId;      // candidate local_id (deterministic)
    std::string label;        // source label ("BB1")
    std::string type;         // definition type ("breadboard")
    bool breadboard = false;  // def.isBreadboard
    bool board = false;       // def.isBoard
    // required = without this part the selected conductors would split. A
    // physical support is a board/breadboard a selected part merely touches.
    bool required = false;
    bool accepted = false;    // included in the candidate bundle
    std::string reason;       // "partition_join" | "physical_support"
    // Included members that touch this part, as "label/pin-id" references.
    std::vector<std::string> contacts;
};

// One connection the capture had to cut, and how it is represented now.
struct AssemblyCaptureBoundary {
    std::string kind;      // "port_pin" | "port_wire_end" | "named_net"
    std::string portId;    // local_id of the port, empty for "named_net"
    std::string name;      // port display name or the net name
    std::string anchor;    // included object the boundary anchors at
    std::string external;  // foreign object the connection used to reach
};

struct AssemblyCaptureSummary {
    int selectedParts = 0;
    int selectedWires = 0;
    int parts = 0;
    int wires = 0;
    int junctions = 0;
    int ports = 0;
    int notes = 0;
    int annotations = 0;
    int images = 0;
    int scopes = 0;
    int supportRequired = 0;
    int supportIncluded = 0;
    int supportOptional = 0;
    int boundaryPorts = 0;
    int namedNetBoundaries = 0;
    int conductors = 0;  // conductive components among the included members
    int displayGroupsOmitted = 0;  // visual only, reported explicitly
    int lockedOmitted = 0;         // visual only, reported explicitly
};

struct AssemblyCapture {
    bool ok = false;
    DefinitionRef ref;      // assembly_bundle identity, valid when ok
    Json bundle;            // validated descriptor projection (null on reject)
    std::string canonical;  // exact canonical bytes of `bundle`
    // SHA-256 of the canonical *content-stable* capture manifest: source content
    // digest, selection, bundle ref, summary and preview. The volatile session
    // identity (uid/epoch/revision) is recorded in `manifest` but not digested,
    // so reopening the same bytes reproduces the same digest.
    std::string manifestDigest;
    Json manifest;               // provenance, selection, summary, preview
    // Populated for a successful capture and, as a diagnosis preview, for a
    // rejection. A rejection never carries `bundle`/`canonical`/`ref`.
    AssemblyCaptureSummary summary;
    std::vector<AssemblyCaptureSupport> support;
    std::vector<AssemblyCaptureBoundary> boundary;
    std::map<int, std::string> partLocalIds;
    std::map<int, std::string> wireLocalIds;
    std::map<int, std::string> junctionLocalIds;
};

// Computes the conductive closure of `selection`, previews the supports it
// needs, and produces the candidate bundle. Never touches `document`. On
// failure returns false, reports stable codes through `issues`, and leaves
// `capture.bundle` empty while still filling `support`/`summary` with the
// preview (so a UI can list what would be required).
bool captureAssemblySelection(const Document& document, const AssemblySelection& selection,
                              const AssemblyCaptureOptions& options, AssemblyCapture& capture,
                              ResourceIssues& issues);

// Domain validation installed as ResourceValidationOptions::validateDomain for
// assembly bundles: reference integrity of wires, junctions, ports, named nets
// and expected_partition; placements per view. Reads the closure rows it was
// given; adds nothing to the descriptor and never re-hashes.
void validateAssemblyBundleDomain(ResourceKind kind, const Json& document, ResourceIssues& issues,
                                  const std::string& pointer);

// Validation options a caller (capture, library import, tests) must use to get
// the same answer: template closure rows are normalized, the assembly domain
// checks above run, and no legacy/bundle aliasing is allowed.
ResourceValidationOptions assemblyBundleValidationOptions();

}  // namespace pv
