// ProtoVirtuo — document model, project file format and connectivity.
#pragma once
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "anno.h"
#include "geom.h"
#include "image.h"
#include "json.h"
#include "partlib.h"
#include "document_resources.h"

constexpr const char* kFileFormat = pv::kProjectFormat;
constexpr int kFileVersion = pv::kProjectVersion;
// Validation options of the document codec (used by the importer to validate a
// resource it is about to bind into a design).
pv::ResourceValidationOptions documentResourceOptions();
// Native project extension since 1.0. The legacy .dez extension is still read and
// accepted on save; only the default changes.
constexpr const char* kFileExt = ".pvt";
constexpr const char* kLegacyFileExt = ".dez";
constexpr const char* kAppVersion = "1.4.0";

// A user-given name on one pin. Pins that carry the same name are one net even
// without a wire between them — a schematic-style net label. Names are matched
// case-insensitively and merge with the named-net parts (GND / VCC symbols), so a
// pin labelled "gnd" really joins the ground net; the symbol keeps its own spelling.
struct NetLabel {
    int part = -1, pin = -1;
    std::string name;
    pv::NetScope scope{};
};

struct PartInst {
    int id = 0;
    std::string type;
    Props props;          // only values that differ from / add to the defaults
    std::string label;    // R1, LED2, ...
    Xform place[NUM_VIEWS];
    PartDefPtr def;
    pv::ResourceSnapshot definition; // immutable exact identity and wire descriptor
    pv::NetScope netScope;
    std::string code;     // program running on a microcontroller board (Arduino sketch)
    unsigned hidden = 0;  // bit per view: hidden there (visual only — still connected, simulated, exported)
    bool locked = false;  // can't be moved, rotated or deleted
    int group = 0;        // hierarchy group (0 = none); a group's parts share one level
    bool hiddenIn(int v) const { return (hidden >> v) & 1u; }

    // Unbound classic editor parts can resolve their initial geometry from the palette.
    // Opened/explicitly bound instances never rebind to a mutable global default.
    void refresh() { if (!definition) def = getPartDef(type, props); }
    Props effectiveProps() const;
    std::string prop(const std::string& k) const;
    bool bindDefinition(const pv::DocumentDefinition& exact);
    // Bind a validated document resource directly (imported part / borrowed look).
    // The definition carries its own PartDef projection, so no generator is involved.
    bool bindSnapshot(const pv::ResourceSnapshot& snapshot, std::string* err = nullptr);
    // What is printed next to the part on the PCB silkscreen: reference + value, so
    // changing the value in the Inspector changes the ink too.
    std::string silkLabel() const {
        if (!def || def->valueProp.empty() || def->valueProp == "pins" || def->netProp == "net") return label;
        std::string v = prop(def->valueProp);
        return v.empty() ? label : label + "  " + v;
    }
    std::string pinAddress(int pin) const;
    std::string schematicLabel() const;
    bool inView(int v) const { return def && def->inView(v); }
    // The rear socket sits above the circuit. Only the tip can touch a pin
    // below it. Both ends accept explicitly attached wires.
    int scopeChannels() const { return type=="sds824xhd" ? 4 : type=="tbs1052b" ? 2 : 0; }
    bool virtualElectrical() const { return def && (def->sim == "vep_terminal" || def->sim == "vep_twoport"); }
    bool benchInstrument() const { return type == "utp1306" || scopeChannels() || type == "sdg1032x"; }
    bool raisedSocket(int v, int pin) const { return v == BB && pin == 1 && type == "test_probe"; }
    Vec2 pinPos(int pin, int view) const { return place[view].apply(def->pins[pin].pos[view]); }
    Rect worldBounds(int view) const { return place[view].applyRect(def->bounds[view]); }
};

struct WireEnd {
    int part = -1;  // part id the end is attached to (-1 = free)
    int pin = -1;   // pin index on that part
    int junction = 0;
    int attachmentOrder = 0; // per terminal, 0 for files predating attachment history
    bool attached() const { return part >= 0 && pin >= 0; }
    bool free() const { return !attached() && junction == 0; }
};

enum Layer { TOP = 0, BOTTOM = 1 };

struct Wire {
    int id = 0;
    int view = BB;
    std::vector<Vec2> pts;  // at least two points; ends are pts.front()/pts.back()
    WireEnd ends[2];
    uint32_t color = rgba(65, 140, 225);
    float width = 24;       // PCB trace width (mils); breadboard/schematic use fixed widths
    int layer = TOP;        // PCB only
    bool autorouted = false;
    bool tidy = false;      // laid out by the tidy router: re-tidied when its parts move
    bool freehand = false;  // BB/SCH only, pts stores the sampled path
};

// Default note text size in world units (the note is drawn at textSize * zoom).
// kNoteTextSize itself lives in anno.h, which notes and annotations share.

struct Junction {
    int id = 0, view = BB;
    Vec2 at;
    unsigned layers = 0; // bit per PCB layer; two bits requires explicit via
};

struct DocumentPort {
    int id = 0;
    std::string name;
    WireEnd pin;
    int wire = 0, end = 0;
};

struct AssemblyInstance {
    int id = 0;
    // Independent of display groups, in ObjectKind order.
    enum ObjectKind { Parts, Wires, Notes, Annotations, Junctions, Ports, Count };
    std::vector<int> members[Count];
    std::vector<std::string> scopeIds;
};

struct Note {
    int id = 0;
    int view = BB;
    Vec2 pos;
    Vec2 size{1500, 800};
    std::string text;
    float textSize = kNoteTextSize;
    bool hidden = false;  // hidden in the Layers panel; the design keeps the note
    // Stack slot relative to the component levels of its view: 0 = under every component,
    // k = between level k-1 and level k, levelCount() = above every component.
    int layer = 0;
};

struct DesignRules {
    float traceWidth = 24;    // mils
    float clearance = 12;     // mils
    float viaPad = 40, viaDrill = 20;
};

// A living spec: a requirement the design must keep meeting, checked against the
// simulator (see probe.h). Written by the user or by an agent, saved in the design,
// re-checked whenever the circuit changes.
struct Spec {
    std::string signal;        // "LED1", "U1.OUT" or a net name; ignored for no_damage
    std::string check;         // frequency, duty, mean, range, swing, no_damage
    double lo = 0, hi = 0;     // limits: hi <= 0 means "at least lo"
    std::string note;          // what the user asked for, in their words
    std::string author;        // "ai" when an agent wrote it
};

// Where a design is kept on GitHub (empty repo = not linked).
struct GitLink {
    std::string repo;    // "owner/name"
    std::string path;    // file path inside the repo
    std::string branch;  // empty = the repo's default branch
};

class Document {
public:
    Document();
    std::string uid;         // stable id of the design (local version history follows it)
    GitLink git;
    std::string title = "Untitled";
    std::string author;
    std::string notesText;   // free-form project notes
    // Opt in to the shared logical netlist and schematic/PCB editors per project.
    // The default keeps all stored views but uses only breadboard conductors.
    bool multiView = false;
    int nextId = 1;
    std::vector<PartInst> parts;
    std::vector<Wire> wires;
    std::vector<Note> notes;
    std::vector<Anno> annos;   // markup drawn over the design (never connected)
    // Named nets: every entry names one pin. Equal names are logically connected
    // (no wire needed) and merge with the netProp names of GND/VCC-style parts.
    std::vector<NetLabel> netLabels;
    std::vector<Junction> junctions;
    std::vector<DocumentPort> ports;
    std::vector<AssemblyInstance> assemblyInstances;
    // Living specs (see probe.h). They hold no object ids: they name signals, so
    // they survive renumbering and edits, and ride along in snapshots and saves.
    std::vector<Spec> specs;
    // Pictures used by image annotations, keyed by their content hash (imageKey).
    // Immutable in a session: importing the same picture twice stores it once.
    // Full, compact, and undo payloads carry the entries their annotations reference.
    std::map<std::string, ImageBlob> images;
    // Exact definitions that cannot be regenerated from type+props: imported artwork and
    // derived looks. Built-ins stay out. A derived row's base lives here too, so removing
    // the look still works and the base row is saved with the design.
    std::map<pv::DefinitionRef, pv::ResourceSnapshot> storedResources;
    DesignRules rules;
    int revision = 0;        // bumped on every change, used for caches
    int nextGroup = 1;       // hierarchy group ids (0 = not grouped)

    void clear();
    static constexpr int kMaxObjectId = 2147483646;
    int newId();
    int newGroupId();

    PartInst* part(int id);
    const PartInst* part(int id) const;
    Wire* wire(int id);
    Note* note(int id);
    Anno* anno(int id);
    const Anno* anno(int id) const;
    int partIndex(int id) const;

    // Pictures. addImage() stores the blob under its content key (replacing an
    // identical one) and returns that key; image() is nullptr for unknown keys.
    std::string addImage(const ImageBlob& blob);
    const ImageBlob* image(const std::string& key) const;
    // Drops pictures no live annotation refers to; self-contained snapshots are unaffected.
    int pruneImages();

    // ---- hierarchy --------------------------------------------------------
    // The z-order is the order of `parts` (back to front). A group is a run of
    // neighbouring parts that move as one level; groups never nest, so a part
    // carries at most one group id.
    int levelKey(int partId) const;                 // group id, or -part id when ungrouped
    std::vector<int> groupMembers(int gid) const;
    bool groupParts(const std::vector<int>& ids);   // false: <2 parts or one is already grouped
    void ungroup(int gid);
    bool moveLevel(int partId, int dir);            // dir +1 = towards the front
    bool canMoveLevel(int partId, int dir) const;
    void normalizeGroups();                         // dissolve groups left with <2 members

    // ---- named nets (logical connections) ---------------------------------
    // The name on one pin (empty when unnamed). The stored name is trimmed and
    // limited to kNetNameMax UTF-8 bytes; "" clears the entry.
    static constexpr int kNetNameMax = 48;
    std::string netLabel(int part, int pin) const;
    void setNetLabel(int part, int pin, const std::string& name);
    // Names several pins at once (used when a net is created from a pin selection).
    void labelPins(const std::vector<NetLabel>& pins, const std::string& name);
    // Removes matching global labels. Do not change independently scoped conductors.
    void clearNetLabels(const std::string& name);

    // Notes and annotations are layers too: each one moves within its own band (notes
    // under annotations), and only among the entries of its view. dir +1 = towards the front.
    bool moveNote(int id, int dir);
    bool canMoveNote(int id, int dir) const;
    bool moveAnno(int id, int dir);
    bool canMoveAnno(int id, int dir) const;
    // Number of component levels in a view (a group is one level, boards excluded).
    int levelCount(int view) const;

    PartInst& addPart(const std::string& type, const Props& props, Vec2 posAllViews);
    // Add a part bound to a validated resource (the Fritzing importer): the type is
    // unknown to the built-in library, so the definition comes with the snapshot.
    PartInst& addBoundPart(const pv::ResourceSnapshot& snapshot, Vec2 posAllViews);
    const pv::ResourceSnapshot* storedResource(const pv::DefinitionRef& ref) const;
    // Freeze this part's current definition into a validated resource. The importer
    // needs a base snapshot for parts that were added in this session and not saved yet.
    bool freezePartResource(const PartInst& part, pv::ResourceSnapshot& out, std::string* err) const;
    void storeResource(const pv::ResourceSnapshot& snapshot);
    void removePart(int id);
    void removeWire(int id);
    void removeNote(int id);
    void removeAnno(int id);
    std::string nextLabel(const std::string& prefix) const;

    // Moves attached wire ends to follow their pins or junctions.
    void syncWireEnds();
    void touch(); // legacy cache invalidation only; not a transaction boundary
    const std::string& epoch() const { return epoch_; }
    pv::Revision liveRevision() const { return liveRevision_; }
    // Commits a candidate staged by copying this document under the live stamp.
    // For undo/redo the shared
    // owner checks the named receipt at the stack boundary before calling restore.
    bool commitEdit(Document candidate, const std::string& expectedEpoch,
                    pv::Revision expectedRevision, std::string* err);
    bool restoreSnapshot(const std::string& text, std::string* err);

    Json toJson(bool full = true, bool withImages = false) const;
    bool fromJson(const Json& j, std::string* err, pv::ValidationReport* report = nullptr);
    std::string serialize(bool pretty = true) const;
    std::string snapshot() const;
    std::string compactJson() const;
    bool deserialize(const std::string& text, std::string* err, pv::ValidationReport* report = nullptr);
    // A pure conversion: no file is touched, and `out` is unchanged on failure.
    bool exportLegacyV3(std::string& out, std::string* err) const;

private:
    Json encode(bool legacyV3, bool timestamp) const;
    std::string epoch_;
    pv::Revision liveRevision_ = 0;
    void removeMembership(AssemblyInstance::ObjectKind kind, int id);

};

// ---------------------------------------------------------------------------
// Connectivity: global nets (connections made in any view count everywhere)
// plus per-view groups used for ratsnest lines and routing status.
// ---------------------------------------------------------------------------

struct PinRef {
    int part = -1, pin = -1;
    bool operator==(const PinRef& o) const { return part == o.part && pin == o.pin; }
    bool operator<(const PinRef& o) const { return part < o.part || (part == o.part && pin < o.pin); }
};

struct RatLine {
    Vec2 a, b;
    PinRef pa, pb;
    int net = -1;
};

struct RoutingStatus {
    int nets = 0;            // nets with ≥2 pins in this view
    int routedNets = 0;
    int connectionsToRoute = 0;
};

class Connectivity {
public:
    enum class Semantics { Native, Legacy090, Legacy087, Breadboard };
    // Routing and format migration explicitly use the full logical graph via build().
    void buildForProject(const Document& doc) { build(doc, doc.multiView ? Semantics::Native : Semantics::Breadboard); }
    bool breadboardOnly() const { return breadboardOnly_; }
    void build(const Document& doc, Semantics semantics = Semantics::Native);
    // Compare canonical roots including pure-wire conductors in every view.
    bool samePartition(const Connectivity& other) const;

    int numNets() const { return numNets_; }
    int netOf(int partId, int pin) const;
    int wireNet(int wireId) const;
    int viewGroup(int view, int partId, int pin) const;
    const std::vector<PinRef>& netPins(int net) const { return netPins_[net]; }
    std::string netName(int net) const { return net >= 0 && net < (int)netNames_.size() ? netNames_[net] : "?"; }
    // User net labels (netLabels in the document) that landed on this net, sorted.
    // Several names mean the design shorts two named nets; the panel shows them joined.
    const std::vector<std::string>& netLabelsOf(int net) const {
        static const std::vector<std::string> none;
        return net >= 0 && net < (int)netLabelsOf_.size() ? netLabelsOf_[(size_t)net] : none;
    }
    bool netHasLabel(int net) const { return !netLabelsOf(net).empty(); }
    // What the UI shows: the user labels when there are any, else the symbol name
    // (GND / VCC / a custom netProp part) or the generated N<k>.
    std::string netDisplayName(int net) const;
    // The net carrying that user label, or -1. Also matches symbol names when unique.
    int netByName(const std::string& name) const;
    // The name a netProp part (GND / VCC symbol) gives this net; empty when the name
    // comes from labels. Renaming such a net must not rewrite the symbol's property:
    // the symbol is authoritative (the simulator looks for "GND" by name).
    std::string netSymbolName(int net) const {
        return net >= 0 && net < (int)netSymbolName_.size() ? netSymbolName_[(size_t)net] : std::string();
    }

    // True if the pin is touched by anything in this view (wire end, another pin).
    bool pinConnectedInView(int view, int partId, int pin) const;

    std::vector<RatLine> ratsnest(const Document& doc, int view, RoutingStatus* status = nullptr) const;

private:
    bool breadboardOnly_ = false;
    int numNets_ = 0;
    std::unordered_map<int, std::pair<int, int>> partNodes_; // part id -> (first node index, pin count)
    std::unordered_map<int, int> wireNode_;       // wire id -> node index
    std::vector<int> globalRoot_;
    std::vector<int> globalNet_;                  // node -> net id
    std::vector<int> viewRoot_[NUM_VIEWS];        // node -> group root within view
    std::vector<unsigned char> touched_[NUM_VIEWS];
    std::vector<std::vector<PinRef>> netPins_;
    std::vector<std::string> netNames_;
    std::vector<std::vector<std::string>> netLabelsOf_;  // user labels per net, sorted
    std::vector<std::string> netSymbolName_;             // netProp name per net (may be empty)
    int node(int partId, int pin) const;
};

bool wouldResizeConnectedBreadboard(const Document& doc, const PartInst& part, const Props& changes);
std::string readTextFile(const std::string& path, bool* ok = nullptr);
bool writeTextFile(const std::string& path, const std::string& data);
std::string fileBaseName(const std::string& path);
