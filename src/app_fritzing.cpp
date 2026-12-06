// designElectronics — Fritzing part import: the app side of .fzpz files.
//
// File ▸ Import Part (.fzpz) adds a community part; Part ▸ Use a Part Look (.fzpz)
// lends its breadboard drawing to the selected parts while they keep their type,
// simulation, schematic and PCB footprint (a derived component resource, see
// fritzing_import.h and docs/FRITZING_IMPORT.md). Part ▸ Use Own Look undoes it.
#include "app.h"

#include <set>

#include "fritzing.h"
#include "fritzing_import.h"
#include "i18n.h"
#include "partmodels.h"

bool App::selectionCanTakeLook() const {
    if (selParts.empty()) return false;
    for (int id : selParts) {
        const PartInst* p = doc.part(id);
        if (!p || !p->def || p->def->isBoard || p->def->isBreadboard) return false;
    }
    return true;
}

bool App::selectionHasLook() const {
    for (int id : selParts) {
        const PartInst* p = doc.part(id);
        if (p && p->definition && p->definition->derived()) return true;
    }
    return false;
}

void App::removeLookFromSelection() {
    if (selParts.empty()) return;
    checkpoint();
    std::string report;
    const bool ok = removeFritzingLook(doc, selParts, &report);
    changed();
    ui.dialog(tr(ok ? "dlg.fritzing.look_removed" : "dlg.fritzing.look_failed"), {report}, {});
}

void App::importFritzing(const std::string& path) {
    const bool asLook = fritzingAsLook;
    fritzingAsLook = false;
    FzPart fz;
    std::string err;
    if (!loadFritzingPart(path, fz, &err)) {
        ui.dialog(tr("dlg.fritzing.failed"), {err}, {});
        return;
    }
    if (asLook) {
        if (selParts.empty()) {
            ui.dialog(tr("dlg.fritzing.no_selection"), {tr("dlg.fritzing.no_selection.body")}, {});
            return;
        }
        checkpoint();
        std::string report;
        const bool ok = applyFritzingLook(doc, fz, selParts, &report);
        changed();
        ui.dialog(tr(ok ? "dlg.fritzing.look_applied" : "dlg.fritzing.look_failed"), {report}, {});
        return;
    }
    // Place the new part in the middle of the current view.
    const Camera& cam = this->cam[view];
    const Vec2 center = (rCanvas.center() - cam.pan) / std::max(0.01f, cam.zoom);
    checkpoint();
    PartInst* part = addFritzingPart(doc, fz, center, &err);
    if (!part) {
        ui.dialog(tr("dlg.fritzing.failed"), {err}, {});
        changed();
        return;
    }
    selParts.clear();
    selWires.clear();
    selNotes.clear();
    selAnnos.clear();
    selParts.insert(part->id);
    changed();
    // Offer to keep it: a .dezpart model in the user library (version 3 when the
    // artwork needed MESH fills, so older builds reject it instead of dropping them).
    PartModel model;
    model.meta.id = part->def->type;
    model.meta.name = fz.title;
    model.meta.category = "Custom";
    model.meta.author = fz.author;
    model.meta.source = fz.file;
    model.meta.notes = "Imported from " + fz.file + " - breadboard drawing and connections only.";
    model.def = *part->def;
    ui.dialog(tr("dlg.fritzing.added"), {part->label + " - " + fz.title},
              {{tr("dlg.fritzing.install"), [this, model]() {
                    std::string installError;
                    std::vector<std::string> warnings;
                    if (!installPartModel(model, false, &installError, &warnings)) {
                        ui.dialog(tr("dlg.fritzing.install_failed"), {installError}, {});
                        return;
                    }
                    ui.dialog(tr("dlg.fritzing.installed"), {model.meta.name}, {});
                }, false},
               {tr("dlg.cancel"), []() {}, false}});
}
