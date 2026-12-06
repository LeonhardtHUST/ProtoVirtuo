// designElectronics — Fritzing import: turn a parsed .fzpz into parts and looks.
//
// Two user-visible operations share the parser (src/fritzing.h) and this module:
//   * "import as a new part" - a document-only component with the community part's
//     breadboard artwork and a generated schematic box (no simulation, no PCB pads);
//   * "use a part look" - the selected part keeps its type, simulation, schematic and
//     PCB footprint and borrows the artwork's breadboard drawing and pin positions.
//     That is a derived component resource (variant.kind="derived", see
//     docs/FRITZING_IMPORT.md and docs/contracts/v1.md), so it is saved in the
//     project and can be removed again.
//
// The caller (app or CLI) owns undo/checkpoints; these functions only touch the
// document's parts and stored resources.
#pragma once
#include <map>
#include <set>
#include <string>
#include <vector>

#include "doc.h"
#include "fritzing.h"

// A borrowed breadboard look, already turned/offset into the part's own coordinates.
struct FzSkin {
    std::string id, forType, title, source, author, license;
    std::vector<Prim> gfx;
    std::map<std::string, Vec2> pins;  // pin id -> breadboard position (mils)
};

// Match the artwork's connectors to `base`'s pins and build the look. Refuses when
// fewer than 2 pins match or fewer than 75 % of the part's pins are covered.
bool makeFritzingSkin(const FzPart& fz, const PartDef& base, FzSkin& out, std::string* report);

// A standalone part definition for "import as a new part" (breadboard + schematic).
PartDef fritzingPartDef(const FzPart& fz);

// Validate the resources this module creates, against the document codec's options.
bool makeDerivedSnapshot(const pv::ResourceSnapshot& base, const FzSkin& skin, pv::ResourceSnapshot& out,
                         std::string* err);
bool makeNewPartSnapshot(const FzPart& fz, pv::ResourceSnapshot& out, std::string* err);

// Document operations. Return nullptr/false with a readable reason.
PartInst* addFritzingPart(Document& doc, const FzPart& fz, Vec2 pos, std::string* err);
// Apply the artwork to `targets` (part ids). Each target keeps its own type/props.
bool applyFritzingLook(Document& doc, const FzPart& fz, const std::set<int>& targets, std::string* report);
// Give `targets` their own look back.
bool removeFritzingLook(Document& doc, const std::set<int>& targets, std::string* report);
