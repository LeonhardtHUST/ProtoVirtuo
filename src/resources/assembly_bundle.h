// ProtoVirtuo — assembly capture and insertion (T12).
//
// Checkpoint A turns a document selection into a self-contained assembly bundle:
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
// Capture never edits the source document: the signature takes `const Document&`
// and every candidate lives in local state, so a rejection cannot leave a
// half-written capture behind.
//
// Checkpoint B adds the insertion side:
//
//   * a validated `AssemblyBundle` value (the exact descriptor plus its resolved
//     definition closure) that can be built from a capture or read from stored
//     bytes and re-validated;
//   * `buildAssemblyInsertion`, the pure candidate builder: it copies the base
//     document, remaps every object ID, allocates fresh local net scopes, applies
//     the per-view transforms and explicit port bindings, checks host contacts and
//     the exact conductor partition, and only then publishes the candidate;
//   * `previewAssemblyInsert`, the validation-only variant that never touches the
//     document (the GUI/MCP preview);
//   * `insertAssembly` in commands/assembly_commands.h, which stages that builder
//     through the T14A CommandService so one call is exactly one checkpoint,
//     one revision bump and one undo step, and a rejected insertion leaves the
//     live document byte-identical.
//
// See docs/contracts/v1.md (assembly insert, ports, scopes, one undo) and the T12
// card for the semantics this header implements.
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

// ---------------------------------------------------------------------------
// A validated assembly bundle value (checkpoint B)
// ---------------------------------------------------------------------------

// The exact, self-contained payload an insertion needs. `document` is the
// normalized descriptor projection (closure rows already verified against their
// `DefinitionRef`), `canonical` its exact RFC 8785 bytes. A value never keeps a
// library registry lookup: every definition the payload references is inlined.
struct AssemblyBundle {
    DefinitionRef ref;
    Json document = Json::object();
    std::string canonical;

    bool valid() const {
        return ref.kind == ResourceKind::AssemblyBundle && !ref.id.empty() && !ref.contentHash.empty() &&
               document.isObject();
    }
};

// Takes the validated result of a capture. A rejected capture carries no bundle
// and produces an empty value.
bool makeAssemblyBundle(const AssemblyCapture& capture, AssemblyBundle& out);

// Re-validates stored/external bundle bytes with the same validator a library
// import uses and rejects anything that is not an assembly bundle. `document`
// may be the descriptor projection or a `{ref, document}` wrapper; the plain
// descriptor is the canonical form.
bool readAssemblyBundle(const Json& document, AssemblyBundle& out, ResourceIssues& issues);

// ---------------------------------------------------------------------------
// Insertion (checkpoint B)
// ---------------------------------------------------------------------------

// One view's placement of the whole assembly in the host document. The member
// placement stored in the bundle is composed as
// X_world = T_view ∘ X_member with the documented order flip → quarter-turn →
// translation, so every view keeps the assembly's internal relative layout.
struct AssemblyViewTransform {
    Vec2 anchor;          // host position of the bundle's local origin
    int rotation = 0;     // degrees clockwise, exactly 0/90/180/270
    bool flip = false;    // mirror before rotating
    bool explicitAnchor = false;  // caller pinned this view's translation
};

// An explicit external port binding: the planned external access. It names a
// bundle port (`local_id`) and one host target, either an existing pin or an
// existing wire end. Port bindings, not accidental geometry, establish the
// connection; a binding to a pin also fixes that view's translation so the
// insertion lands exactly on the host's contact.
struct AssemblyPortTarget {
    std::string port;     // bundle port local_id
    int view = -1;        // target view; -1 = the port's own view / best common view
    int hostPart = 0;     // kind pin: host part id
    std::string hostPin;  // kind pin: stable pin id
    int hostWire = 0;     // kind wire_end: host wire id
    int hostEnd = 0;      // kind wire_end: 0 or 1
};

// How bundle-global named nets are treated on insert. `KeepGlobal` honours the
// capture's explicit decision (a bundle only keeps global names when the
// caller asked for it); `Isolate` re-scopes them per insertion like local names.
enum class AssemblyGlobalNamedNets { KeepGlobal, Isolate };

struct AssemblyInsertOptions {
    AssemblyViewTransform view[NUM_VIEWS];
    std::vector<AssemblyPortTarget> portBindings;
    AssemblyGlobalNamedNets globalNamedNets = AssemblyGlobalNamedNets::KeepGlobal;
    // Breadboard view: snap the whole-view translation to the 100 mil host
    // lattice, and refine it onto host board holes when the members land within
    // the pin-contact tolerance but not exactly on them.
    bool snapBreadboardToHostGrid = true;
    // Refuse (instead of only warning) when contacts with a host support board
    // cannot be made exact.
    bool requireExactHostGrid = true;
    // A contact with a normal host pin/wire that no explicit port binding
    // planned is refused. This is the accidents-are-conflicts rule.
    bool rejectUnintendedHostContact = true;
};

struct AssemblyInsertedObject {
    std::string kind;     // "part" | "wire" | "junction" | "note" | "annotation" | "group" | "port"
    std::string localId;  // bundle local_id (the group/port row's local id)
    int id = 0;           // fresh document object ID (or fresh document group ID)
    std::string label;    // parts only
    std::string view;     // wires/junctions/notes/annotations
};

struct AssemblyPortBindingResult {
    int portId = 0;          // inserted document port id
    std::string localId;     // bundle port local_id
    std::string name;
    std::string kind;        // "pin" | "wire_end"
    int partId = 0;
    std::string pinId;
    int wireId = 0;
    int end = 0;
    bool hostBound = false;
    std::string hostKind;    // "pin" | "wire_end"
    int hostPartId = 0;
    std::string hostPinId;
    int hostWireId = 0;
    int hostEnd = 0;
    std::string view;
    bool connected = false;
    std::string contact;     // "pin_contact" | "wire_attachment" | "wire_end_contact"
};

// One inserted-member contact with the host document (a support board hole, a
// planned port contact, or - never silently - an unintended one).
struct AssemblyHostContact {
    std::string kind;      // "support" | "pin_contact" | "wire_contact" | "wire_attachment" | "named_net"
    std::string inserted;  // "R1/1" or "w1"
    std::string host;      // "BB1/j5" or "wire#7"
    std::string view;
    Vec2 at;
    bool support = false;  // host object is a board/breadboard
    bool planned = false;  // explained by an explicit port binding
};

struct AssemblyInsertResult {
    bool ok = false;
    bool preview = false;  // true for a validation-only preview
    std::string code;      // stable failure code when !ok
    DefinitionRef bundle;
    int assemblyInstanceId = 0;
    std::vector<AssemblyInsertedObject> objects;
    std::vector<AssemblyPortBindingResult> portBindings;
    std::vector<AssemblyHostContact> hostContacts;
    std::vector<std::string> requiredSupportContacts;
    std::vector<std::string> warnings;
    int conductors = 0;
    int hostNetsMerged = 0;   // host conductors joined through the inserted assembly
    bool partitionMatched = false;
    // Filled by the command layer: one checkpoint, one revision bump.
    bool applied = false;
    bool noOp = false;
    Revision before = 0;
    Revision after = 0;
};

// Pure candidate builder: copies `base`, applies the insertion and publishes the
// result into `candidate` only on success. Never touches `base`; on failure
// `candidate` is left untouched and stable codes are reported through `issues`.
bool buildAssemblyInsertion(const Document& base, const AssemblyBundle& bundle,
                            const AssemblyInsertOptions& options, Document& candidate,
                            AssemblyInsertResult& result, ResourceIssues& issues);

// Validation-only preview: runs the same builder on a private copy and reports
// the exact IDs, port bindings and contacts a real insertion would produce. The
// document is not modified.
bool previewAssemblyInsert(const Document& document, const AssemblyBundle& bundle,
                           const AssemblyInsertOptions& options, AssemblyInsertResult& result,
                           ResourceIssues& issues);

}  // namespace pv
