// designElectronics — Fritzing parts (.fzpz / .fzp): read a community part's
// breadboard artwork and connectors.
//
// Ported from designElectronics upstream commit 0d0b690 ("Fritzing parts: import
// a .fzpz, or give a part its breadboard look"), MIT licensed, © Nesara Hippla.
// This slice is the parser only — it turns a part archive into the app's own
// vector primitives plus the connector table. The app-side part definition
// (fritzingPartDef), skin application (makeFritzingSkin), menus and i18n belong
// to the importer PR and are deliberately absent here, so the header stays free
// of app.h / UI dependencies.
//
// Everything is converted to the app's own vector primitives on import, so a
// design that uses the artwork stays self-contained (no SVG renderer needed to
// open it). Supported SVG: paths, basic shapes, groups, transforms, <use>,
// CSS classes, gradients (as their average colour) and simple text; embedded
// bitmaps, masks, clip paths and filters are skipped.
#pragma once
#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "partlib.h"

struct FzConnector {
    std::string id, name, description;
    Vec2 bb;              // breadboard position (mils, artwork coordinates)
    bool hasBB = false;
};

struct FzPart {
    std::string file;      // file name it came from
    std::string moduleId, title, author, description, url, label = "U";
    std::vector<FzConnector> conns;
    std::vector<std::vector<std::string>> buses;  // connector ids joined inside the part
    std::vector<Prim> bbGfx;
    std::vector<std::string> warnings;            // what could not be converted
};

// A .fzpz is a handful of small files; refuse anything that is not, so a hostile
// or accidentally renamed archive cannot be used as a decompression bomb.
constexpr size_t kFzMaxEntries = 512;                      // members in the zip
constexpr size_t kFzMaxEntryBytes = 8u * 1024u * 1024u;     // one member, decompressed
constexpr size_t kFzMaxTotalBytes = 32u * 1024u * 1024u;    // whole archive, decompressed

// path: a .fzpz archive, or a .fzp file next to Fritzing's svg/ folders.
bool loadFritzingPart(const std::string& path, FzPart& out, std::string* err);
// files: name -> contents (the members of a .fzpz).
bool parseFritzingPart(const std::map<std::string, std::string>& files, FzPart& out, std::string* err);

// ---- building blocks (exposed for tests) ----

// Reads the central directory of `data` and fills `files` (cleared first).
// Returns false with a readable `*err` for anything that is not a healthy zip,
// and for archives that break kFzMax* above.
bool unzipArchive(const std::string& data, std::map<std::string, std::string>& files, std::string* err);
// Inflate one raw DEFLATE stream (RFC 1951), appending to `out`. Refuses to grow
// `out` past kFzMaxEntryBytes.
bool inflateRaw(const std::string& in, std::string& out);

// Converts an SVG drawing to primitives in mils; also returns the bounds of the
// elements whose ids are in `ids` (connector positions). `warnings` (optional)
// collects what could not be converted.
std::vector<Prim> svgToPrims(const std::string& svg, const std::set<std::string>& ids, std::map<std::string, Rect>& idBounds,
                             std::vector<std::string>* warnings = nullptr);
